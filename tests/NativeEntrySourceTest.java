import com.luka.carplay.playback.NativeEntrySource;
import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaPlayerSession;
import de.audi.atip.audio.AudioConnection;
import de.esolutions.fw.util.commons.job.DispatcherBase;
import de.esolutions.fw.util.commons.job.Job;
import org.dsi.ifc.media.DSIMediaPlayer;
import java.lang.reflect.*;
import java.util.ArrayList;

/** Execute real bridge code; only the Media dispatcher and DSI endpoint are doubled. */
public final class NativeEntrySourceTest implements InvocationHandler, P5092FilePlayer.EntryListener {
    static final String URL = "https://example.invalid/video.mp4?private-fixture";
    static final class Queue extends DispatcherBase {
        final ArrayList ready = new ArrayList(), delayed = new ArrayList();
        boolean owner = true, refuse;
        Queue() { super("entry-test", null, null, null); }
        public boolean isDispatchThread() { return owner; }
        public Job execute(Object task) {
            if (refuse) throw new IllegalStateException("fixture queue stopped");
            ready.add(task); return null;
        }
        public Job execute(Object task, long delay) { delayed.add(task); return null; }
        void drain() {
            while (!ready.isEmpty()) ((Runnable) ready.remove(0)).run();
        }
        void expire() {
            while (!delayed.isEmpty()) ((Runnable) delayed.remove(0)).run();
        }
    }
    final Queue queue = new Queue();
    final Object controller = new Object();
    final NativeEntrySource source = new NativeEntrySource();
    final DSIMediaPlayer nativePlayer = (DSIMediaPlayer) proxy(new Class[] {DSIMediaPlayer.class});
    DSIMediaPlayer currentTarget = nativePlayer;
    final IMediaFileSessionPlayer player = (IMediaFileSessionPlayer) proxy(
        new Class[] {IMediaFileSessionPlayer.class, NativeEntrySource.Handle.class});
    long lastQuery, boundID;
    int queries, plays, bindings, positions, failures, lastPosition, lastDuration;
    boolean mayPlay = true, active = true, modeReady = true;
    IMediaFilePlayerSession opened;
    int closes, seeks;
    long seekID;
    int seekMs;

    Object proxy(Class[] types) {
        return Proxy.newProxyInstance(getClass().getClassLoader(), types, this);
    }
    public Object invoke(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if ("carplayModeReady".equals(name)) return Boolean.valueOf(modeReady);
        if ("carplayCancelURL".equals(name)) return null;
        if ("carplayController".equals(name)) return controller;
        if ("carplayTarget".equals(name)) return currentTarget;
        if ("carplayDispatcher".equals(name)) return queue;
        if ("carplayActive".equals(name)) return active ? Boolean.TRUE : Boolean.FALSE;
        if ("requestFullyQualifiedName".equals(name)) {
            lastQuery = ((Long) args[0]).longValue(); queries++; return null;
        }
        if ("play".equals(name)) {
            check(URL.equals(args[0]) && !((Boolean) args[1]).booleanValue(), "stock play arguments");
            plays++; return null;
        }
        if ("pause".equals(name) || "resume".equals(name)) return null;
        if ("open".equals(name)) { opened = (IMediaFilePlayerSession) args[0]; return null; }
        if ("close".equals(name)) { closes++; return null; }
        if ("setEntry".equals(name)) {
            seekID = ((Long) args[0]).longValue(); seekMs = ((Integer) args[1]).intValue();
            seeks++; return null;
        }
        throw new AssertionError("Unexpected operation " + name);
    }

    void runAdapter() {
        P5092FilePlayer adapter = new P5092FilePlayer(
            (IMediaFilePlayerService) proxy(new Class[] {IMediaFilePlayerService.class}),
            new P5092FilePlayer.Permission() { public boolean allowed() { return mayPlay; } },
            source, new TestVideoOutput(), new TestVideoOutput(), AudioConnection.FILE_PLAYER_BORDBOOK, IMediaFilePlayerSession.TYPE_BOARDBOOK);
        check(adapter.prepare(URL) && adapter.setPlaying(true), "adapter open failed");
        opened.onActive(player);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        fence("0000000100000007");
        position(0x100000008L, 12003, 150001, 1);
        tuple(0x100000008L, URL);
        check(adapter.seekToSeconds(90) && seekID == 0x100000008L && seekMs == 90000,
            "native tuple did not reach actual adapter setEntry in milliseconds");
        mayPlay = false;
        check(!adapter.seekToSeconds(1) && closes == 1 && seeks == 1, "permission loss did not revoke/close");
        opened.onClose(); mayPlay = true;

        int before = plays;
        check(adapter.prepare(URL) && adapter.setPlaying(true), "adapter reopen failed");
        opened.onActive(player);
        adapter.setPlaying(false);
        fence("0000000100000008");
        queue.expire();
        adapter.refresh();
        check(closes == 1 && plays == before && !adapter.hasFailed(), "pause during fence closed or started URL");
        check(adapter.setPlaying(true) && plays == before + 1, "resume did not submit deferred URL exactly once");
        adapter.refresh();
        check(plays == before + 1, "refresh duplicated resumed URL");
        mayPlay = false; adapter.refresh();
        check(closes == 2, "permission loss retained paused/resumed session");
        opened.onClose(); mayPlay = true;

        check(adapter.prepare(URL) && adapter.setPlaying(true), "adapter timeout open failed");
        opened.onActive(player);
        queue.expire();
        check(closes == 3 && !adapter.seekToSeconds(1), "missing hook retained stock session");
        opened.onClose();
    }
    public void bound(String url, long entry, DSIMediaPlayer target) {
        check(URL.equals(url) && target == nativePlayer, "binding tuple changed");
        boundID = entry; bindings++;
    }
    public void position(long id, int position, int duration) {
        check(id == boundID, "position belongs to another entry");
        positions++; lastPosition = position; lastDuration = duration;
    }
    public void unavailable() { throw new AssertionError("source must fail the session explicitly"); }
    public boolean mayPlay() { return mayPlay; }
    public void failed() { failures++; }
    static void check(boolean ok, String why) { if (!ok) throw new AssertionError(why); }
    void start() { source.play(player, URL, this); }
    void reply(long id, String value) {
        check(NativeEntrySource.response(controller, id, value), "owned reply escaped to stock logger");
        queue.drain();
    }
    static String hex(long value) {
        String s = Long.toHexString(value);
        while (s.length() < 16) s = "0" + s;
        return s;
    }
    void tuple(long id, String url) {
        check((lastQuery & NativeEntrySource.FENCE_MASK) == NativeEntrySource.ID_TAG, "missing ID ticket query");
        reply(lastQuery, hex(id));
        check((lastQuery & NativeEntrySource.FENCE_MASK) == NativeEntrySource.URL_TAG, "missing URL ticket redemption");
        reply(lastQuery, url);
    }
    void position(long id, int pos, int duration, int validity) {
        NativeEntrySource.position(controller, id, pos, duration, validity);
        queue.drain();
    }
    void fence(String value) { reply(lastQuery, value); }

    void run() {
        start();
        long first = lastQuery;
        check(first == 0x4350465000000001L && plays == 0, "play preceded native fence");
        NativeEntrySource.response(controller, first, "0000000000000007");
        source.cancel(this);
        start();
        check(lastQuery != first, "challenge reused on same URL");
        queue.drain();
        check(plays == 0, "queued old fence started replacement session");
        fence("0000000000000007");
        check(plays == 1, "fence did not submit exactly one stock play");
        fence("0000000000000007");
        check(plays == 1, "duplicate fence submitted play twice");
        int before = queries;
        position(7, 12000, 150000, 1);
        check(queries == before && bindings == 0, "old same-URL entry admitted");
        position(8, 12001, 150001, 0x81);
        check((lastQuery & NativeEntrySource.FENCE_MASK) == NativeEntrySource.ID_TAG
            && !source.isCurrent(this), "unconfirmed entry bound");
        reply(lastQuery, hex(8));
        NativeEntrySource.response(controller, lastQuery, URL);
        source.cancel(this);
        start();
        queue.drain();
        check(bindings == 0, "queued old lookup bound replacement session");
        fence("0000000000000008");
        position(8, 0, 1000000, 1);
        check(bindings == 0, "old native entry survived newer fence");
        position(9, 17003, 150001, 1);
        tuple(9, URL);
        check(bindings == 1 && boundID == 9 && lastPosition == 17003
            && lastDuration == 150001 && source.isCurrent(this), "entry ID or milliseconds lost");
        position(9, 18123, -1, 1);
        check(lastPosition == 18123 && lastDuration == -1, "position units or unknown duration changed");
        currentTarget = (DSIMediaPlayer) proxy(new Class[] {DSIMediaPlayer.class});
        check(!source.isCurrent(this) && failures == 1, "physical proxy replacement kept seek authority");
        currentTarget = nativePlayer;

        start(); fence("0000000000000009");
        position(10, 0, 1000, 1);
        long oldIDQuery = lastQuery;
        source.cancel(this);
        start();
        reply(oldIDQuery, hex(10)); // late ingress cannot select the replacement owner
        check(bindings == 1, "late reply selected latest Java listener");
        fence("000000000000000a");
        position(11, 0, 1000, 1);
        tuple(11, URL + "-wrong");
        check(failures == 2 && !source.isCurrent(this), "wrong URL accepted");

        start(); fence("invalid");
        check(failures == 3, "malformed fence accepted");
        start(); fence("4350465000000000");
        check(failures == 4, "reserved namespace counter accepted");
        start(); fence("8000000000000001");
        check(failures == 5, "unsigned counter wrapped into fence namespace");
        start(); mayPlay = false; fence("000000000000000b");
        int pausedPlays = plays;
        queue.expire();
        check(failures == 5 && plays == pausedPlays, "paused fence failed or submitted URL");
        source.cancel(this); mayPlay = true;
        start(); fence("invalid");
        check(failures == 6, "invalid fence after paused cancellation accepted");
        start(); queue.expire();
        check(failures == 7, "missing preload response did not time out");
        start(); active = false; fence("000000000000000c"); active = true;
        check(failures == 8, "stock session ownership loss admitted play");
        start(); fence("000000000000000c");
        for (int i = 0; i < 1000; i++) NativeEntrySource.position(controller, 13, i, 150001, 1);
        check(queue.ready.size() == 1, "raw position burst queued unbounded work");
        queue.drain(); tuple(13, URL);
        check(boundID == 13 && lastPosition == 999, "coalescing lost latest raw position");
        NativeEntrySource.position(controller, 13, 0, 0, 2);
        NativeEntrySource.position(controller, 13, 1000, 150000, 1);
        queue.drain();
        check(failures == 9 && !source.isCurrent(this), "later valid update hid queued invalidity");
        start(); fence("000000000000000d");
        queue.refuse = true;
        NativeEntrySource.position(controller, 14, 0, 1000, 1);
        queue.refuse = false;
        check(!source.isCurrent(this) && failures == 10, "queue refusal retained authority or escaped ingress");
        check(!NativeEntrySource.response(controller, 123, "unrelated"), "unrelated stock lookup consumed");
        check(NativeEntrySource.response(controller, first, "late"), "canceled private reply reached stock logger");
        // The real FilePlayer Initial state resets its native entry counter.
        start(); fence("0000000000000000");
        position(1, 0, 1000, 1); reply(lastQuery, hex(1));
        long oldURLQuery = lastQuery;
        source.cancel(this);
        start(); fence("0000000000000000");
        position(1, 0, 1000, 1);
        long newIDQuery = lastQuery;
        int beforeBinding = bindings;
        reply(oldURLQuery, URL);
        check(bindings == beforeBinding && !source.isCurrent(this), "reused native ID admitted old URL reply");
        reply(newIDQuery, hex(1));
        reply(oldIDQuery, hex(1));
        check(bindings == beforeBinding, "old ID ticket selected new same-URL owner");
        reply(lastQuery, URL);
        check(bindings == beforeBinding + 1 && boundID == 1, "fresh ticket after native reset failed");
        source.cancel(this);
        queue.owner = false;
        try { start(); throw new AssertionError("foreign thread admitted"); }
        catch (IllegalStateException expected) { }
        queue.owner = true;
        source.cancel(this);
    }

    void runFencedBursts() {
        for (int order = 0; order < 3; order++) {
            start(); fence("0000000000000007");
            if (order != 1) NativeEntrySource.position(controller, 7, 1000, 10000, order == 2 ? 2 : 1);
            NativeEntrySource.position(controller, 8, 0, 10000, 1);
            if (order == 1) NativeEntrySource.position(controller, 7, 1000, 10000, 1);
            check(queue.ready.size() == 1, "old entry added work to current mailbox");
            queue.drain(); tuple(8, URL);
            check(failures == 0 && boundID == 8 && lastPosition == 0 && source.isCurrent(this),
                "fenced old entry poisoned new valid entry");
            source.cancel(this);
        }
        start(); fence("0000000000000007");
        NativeEntrySource.position(controller, 8, 0, 10000, 1);
        NativeEntrySource.position(controller, 9, 0, 10000, 1);
        queue.drain();
        check(failures == 1 && !source.isCurrent(this), "two post-fence IDs lost ownership conflict");
    }

    void runModeWait() {
        modeReady = false;
        start(); fence("0000000000000007");
        for (int i = 0; i < 1000; i++) source.refresh(this);
        check(plays == 0 && queue.delayed.size() == 1, "unknown mode submitted URL or renewed deadline");
        modeReady = true;
        source.refresh(this); source.refresh(this);
        check(plays == 1 && failures == 0, "known mode did not submit exactly one URL");
        source.cancel(this); queue.expire();
        modeReady = false; start(); fence("0000000000000007"); queue.expire();
        check(failures == 1 && plays == 1, "missing mode list did not time out");
    }

    public static void main(String[] args) {
        NativeEntrySourceTest fixture = new NativeEntrySourceTest();
        fixture.run();
        fixture.runAdapter();
        new NativeEntrySourceTest().runFencedBursts();
        new NativeEntrySourceTest().runModeWait();
        // Missing callbacks must revoke authority at each native handshake phase.
        for (int phase = 0; phase < 4; phase++) {
            NativeEntrySourceTest f = new NativeEntrySourceTest();
            f.start();
            if (phase >= 1) f.fence("0000000000000000");
            if (phase >= 2) f.position(1, 0, 1000, 1);
            if (phase >= 3) f.reply(f.lastQuery, hex(1));
            f.mayPlay = false; f.source.refresh(f); f.queue.expire();
            check(f.failures == 0, "paused lookup expired in phase " + phase);
            f.mayPlay = true; f.source.refresh(f); f.queue.expire();
            check(f.failures == 1 && !f.source.isCurrent(f), "resume lost timeout in native phase " + phase);
        }
        System.out.println("P5092 native entry source: fence, same-URL reopen, queued/late ownership, milliseconds, proxy loss and timeout PASS");
        System.out.println("P5092 source -> FilePlayer adapter -> DSI setEntry: native ID, milliseconds, Park revocation, paused fence/resume and timeout close PASS");
    }
}
