import com.luka.carplay.playback.P5092FilePlayer;
import com.luka.carplay.playback.P5092VideoDisplay;
import de.audi.atip.hmi.view.IDisplayManager;
import de.audi.atip.hmi.view.IDisplayListener;
import de.audi.atip.interapp.media.*;
import org.dsi.ifc.media.DSIMediaPlayer;
import java.lang.reflect.*;

/** Real adapter/output; doubles only stock service, native entry and DisplayManager IO. */
public final class P5092VideoDisplayTest implements InvocationHandler,
        IMediaFilePlayerService, P5092FilePlayer.Permission, P5092FilePlayer.EntrySource, P5092VideoDisplay.Clock {
    static final String URL = "https://example.invalid/video.mp4";
    final IMediaFileSessionPlayer player = (IMediaFileSessionPlayer) proxy(IMediaFileSessionPlayer.class);
    final DSIMediaPlayer nativePlayer = (DSIMediaPlayer) proxy(DSIMediaPlayer.class);
    final P5092VideoDisplay output = new P5092VideoDisplay((IDisplayManager) proxy(IDisplayManager.class), this);
    final TestVideoOutput audio = new TestVideoOutput();
    final P5092FilePlayer adapter = new P5092FilePlayer(this, this, this, output, audio, 201, 0);
    IMediaFilePlayerSession client;
    P5092FilePlayer.EntryListener entry;
    long now;
    public long now() { return now; }
    int pauses, resumes;
    int current = 78, switches, plays, scales, closes;
    int[] extents = new int[] {1024, 480};
    IDisplayListener pendingDisplay;
    boolean autoConfirm = true;
    boolean permitted = true, nativeCurrent = true, failRestore, throwAfterTake, revokeOnTake;

    Object proxy(Class type) {
        return Proxy.newProxyInstance(getClass().getClassLoader(), new Class[] {type}, this);
    }
    static void check(boolean value, String message) { if (!value) throw new AssertionError(message); }
    public boolean allowed() { return permitted; }
    public boolean isCurrent(P5092FilePlayer.EntryListener listener) { return entry == listener && nativeCurrent; }
    public boolean refresh(P5092FilePlayer.EntryListener listener) { return true; }

    public void cancel(P5092FilePlayer.EntryListener listener) { check(entry == listener, "wrong entry canceled"); }
    public void open(IMediaFilePlayerSession session) { client = session; }
    public void close(IMediaFilePlayerSession session) { check(client == session, "wrong native close"); closes++; }
    public void play(IMediaFileSessionPlayer p, String url, P5092FilePlayer.EntryListener listener) {
        entry = listener;
        p.play(url, false);
    }
    public Object invoke(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if ("getExtends".equals(name)) {
            check(((Integer) args[0]).intValue() == 16, "wrong extent source"); return extents;
        }
        if ("getDisplayables".equals(name)) {
            int context = ((Integer) args[0]).intValue();
            if (context == 78) return new int[] {16, 59};
            if (context == 25) return new int[] {16, 43};
            if (context == 26) return new int[] {16, 44};
            return null;
        }
        if ("getCurrentContextID".equals(name)) {
            check(((Integer) args[0]).intValue() == 0, "touched cluster terminal"); return new Integer(current);
        }
        if ("switchContext".equals(name)) {
            check(((Integer) args[1]).intValue() == 0, "swapped context and terminal arguments");
            int context = ((Integer) args[0]).intValue();
            check(context == 25 || context == 26 || context == 78, "unexpected context");
            if (context == 78 && failRestore) throw new IllegalStateException("restore fixture");
            current = context; switches++;
            pendingDisplay = (IDisplayListener) args[2];
            if (pendingDisplay != null && autoConfirm) pendingDisplay.activeContext(context, 0);
            if (context != 78 && revokeOnTake) permitted = false;
            if (context != 78 && throwAfterTake) {
                throwAfterTake = false; throw new IllegalStateException("submitted then failed");
            }
            return null;
        }
        if ("setVideoScaling".equals(name)) {
            check(((Integer) args[0]).intValue() == 0 && ((Integer) args[1]).intValue() == 0
                && ((Integer) args[2]).intValue() == 1024 && ((Integer) args[3]).intValue() == 480,
                "wrong native viewport");
            scales++; return null;
        }
        if ("play".equals(name)) { check(scales == plays + 1, "URL started before viewport"); plays++; return null; }
        if ("pause".equals(name)) { pauses++; return null; }
        if ("resume".equals(name)) { resumes++; return null; }
        throw new AssertionError("Unexpected operation: " + name);
    }
    void start(int context) {
        check(adapter.prepare(URL) && adapter.setPlaying(true), "open failed");
        // This is the order of the shipped JobAttachSession.finishJob.
        client.updateVideoContext(context);
        client.onActive(player);
        client.updateState(IMediaPlayerSession.STATE_PLAYING);
    }
    void bind() { entry.bound(URL, 0x100000008L, nativePlayer); }
    void shown(int context) {
        start(context); bind(); adapter.refresh();
        check(current == context && adapter.isVideoContextConfirmed(), "video context not requested");
    }
    void closeNative() { client.onClose(); }
    static void run() {
        P5092VideoDisplayTest f = new P5092VideoDisplayTest();
        f.extents = null;
        f.start(25);
        check(f.plays == 0 && f.current == 78, "ignored async extent cache miss");
        f.adapter.refresh(); check(f.plays == 0, "played while extents pending");
        f.extents = new int[] {1024, 480};
        f.adapter.refresh(); check(f.plays == 1 && f.current == 78, "showed before native binding");
        f.bind(); f.adapter.refresh(); check(f.current == 25, "player one routing");
        f.client.updateState(IMediaPlayerSession.STATE_PAUSED); f.adapter.refresh();
        check(f.current == 25 && f.switches == 1, "pause stole or bounced screen");
        check(f.adapter.requestUI() && f.switches == 1, "paused UI reopened or bounced native session");
        f.adapter.stop(); check(f.current == 78 && f.closes == 1 && !f.adapter.isClosed(), "stop/release order");
        f.client.updateVideoContext(26); f.closeNative();
        check(f.adapter.isClosed() && f.current == 78, "late closing callback took display");
        IMediaFilePlayerSession first = f.client;
        f.start(26);
        first.updateVideoContext(25); first.onActive(f.player); first.onClose();
        f.bind(); f.adapter.refresh();
        check(f.current == 26 && f.plays == 2, "same-URL reopen inherited old display callback");
        first.updateState(IMediaPlayerSession.STATE_STOPPED_WITH_ERROR);
        f.adapter.refresh(); check(f.current == 26, "old failure released new output owner");
        f.adapter.stop(); f.closeNative();

        f = new P5092VideoDisplayTest(); f.autoConfirm = false;
        f.start(25); f.bind(); f.adapter.refresh();
        check(f.current == 25 && !f.adapter.isVideoContextConfirmed(), "requested context treated as confirmed");
        IDisplayListener oldTake = f.pendingDisplay;
        oldTake.activeContext(25, 1);
        check(!f.adapter.isVideoContextConfirmed(), "foreign terminal confirmed main output");
        oldTake.activeContext(25, 0);
        check(f.adapter.isVideoContextConfirmed(), "native context ACK ignored");
        f.adapter.stop(); f.closeNative();
        check(f.current == 78 && !f.adapter.isClosed(), "unconfirmed restore released ownership");
        oldTake.activeContext(25, 0);
        f.pendingDisplay.activeContext(78, 0); f.adapter.refresh();
        check(f.adapter.isClosed(), "confirmed restore did not finish cleanup");

        f = new P5092VideoDisplayTest(); f.shown(25); f.autoConfirm = false;
        f.adapter.stop(); f.closeNative();
        IDisplayListener lostRestore = f.pendingDisplay;
        // Another stock switchContext(78, 0, listener) replaces our listener.
        f.pendingDisplay = null;
        f.now = 499; f.adapter.refresh();
        check(f.switches == 2 && !f.adapter.isClosed(), "retried before pacing or inferred restore ACK");
        f.now = 500; f.adapter.refresh();
        check(f.switches == 3 && !f.adapter.isClosed(), "did not reacquire missing restore listener");
        f.now = 2000; f.adapter.refresh();
        check(f.adapter.isClosed() && !f.adapter.isVideoContextConfirmed() && f.current == 78,
            "lost restore ACK blocked cleanup or fabricated confirmation");
        f.autoConfirm = true; f.shown(26);
        lostRestore.activeContext(78, 0);
        check(f.adapter.isVideoContextConfirmed() && f.current == 26, "old restore callback affected new owner");
        f.adapter.stop(); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25); f.autoConfirm = false;
        f.adapter.stop(); f.closeNative();
        f.now = 500; f.current = 5; f.adapter.refresh();
        check(f.adapter.isClosed() && f.current == 5 && f.switches == 2, "restore retry stole newer camera context");

        f = new P5092VideoDisplayTest(); f.shown(26);
        f.client.updateState(IMediaPlayerSession.STATE_STOPPED_END_OF_FILE_REACHED);
        f.adapter.refresh(); check(f.current == 78 && f.closes == 1, "EOF did not release display");
        f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25);
        f.client.onSuspend(); check(f.current == 78 && f.closes == 1, "suspend kept video"); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25);
        IMediaFilePlayerSession old = f.client;
        f.current = 5; // a newer stock camera request wins
        check(!f.adapter.requestUI() && f.current == 5, "requestUI stole camera");
        f.adapter.refresh(); check(f.current == 5 && f.switches == 1 && f.closes == 1, "preemption overwritten");
        old.updateVideoContext(25); old.updateState(IMediaPlayerSession.STATE_PLAYING); f.closeNative();
        check(f.current == 5, "late state reclaimed camera");

        f = new P5092VideoDisplayTest(); f.current = 5; f.start(25); f.bind(); f.adapter.refresh();
        check(f.current == 5 && f.switches == 0 && f.closes == 1, "initial take stole stock screen"); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25); f.failRestore = true;
        try { f.adapter.stop(); throw new AssertionError("expected restore failure"); }
        catch (IllegalStateException expected) { }
        check(f.closes == 1 && f.current == 25, "restore exception prevented native close");
        f.closeNative(); check(!f.adapter.isClosed() && !f.adapter.prepare(URL), "lost restore obligation");
        f.failRestore = false; f.adapter.refresh();
        check(f.adapter.isClosed() && f.current == 78 && f.closes == 1, "restore retry duplicated close");

        f = new P5092VideoDisplayTest(); f.throwAfterTake = true; f.start(25); f.bind();
        try { f.adapter.refresh(); throw new AssertionError("expected submitted switch failure"); }
        catch (IllegalStateException expected) { }
        check(f.current == 78 && f.closes == 1, "partial acquisition not rolled back"); f.closeNative();

        f = new P5092VideoDisplayTest(); f.revokeOnTake = true; f.start(25); f.bind(); f.adapter.refresh();
        check(f.current == 78 && f.closes == 1 && !f.adapter.isVideoContextConfirmed(), "Park loss during switch ignored"); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25);
        f.permitted = false;
        check(!f.adapter.requestUI(), "requestUI ignored Park");
        f.adapter.refresh(); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25); f.nativeCurrent = false; f.adapter.refresh();
        check(f.current == 78 && f.closes == 1, "native proxy loss kept video"); f.closeNative();

        f = new P5092VideoDisplayTest();
        check(f.adapter.prepare(URL) && f.adapter.setPlaying(true), "invalid context fixture open");
        f.client.updateVideoContext(78); f.client.onActive(f.player);
        check(f.closes == 1 && f.plays == 0 && f.current == 78, "invalid/late context not rejected"); f.closeNative();

        f = new P5092VideoDisplayTest(); f.shown(25); f.audio.failAudioEnd = true;
        try { f.adapter.stop(); throw new AssertionError("expected focus reconcile failure"); }
        catch (IllegalStateException expected) { }
        check(f.current == 78 && f.closes == 1, "audio failure prevented native/display cleanup");
        f.closeNative(); check(f.adapter.isClosed(), "audio failure retained native session");

        f = new P5092VideoDisplayTest(); f.extents = new int[] {0, 480};
        try { f.start(25); throw new AssertionError("expected invalid extents"); }
        catch (IllegalStateException expected) { }
        check(f.closes == 1 && f.plays == 0, "invalid geometry played URL"); f.closeNative();
    }
    public static void main(String[] args) {
        run();
        System.out.println("P5092 video display: native contexts, async geometry, pause/EOF, preemption, Park/proxy loss and restore retry PASS");
    }
}
