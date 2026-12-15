import com.luka.carplay.playback.NativeEntrySource;
import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.app.media.dsi.media.*;
import de.audi.app.media.osgi.IServiceManager;
import de.audi.app.media.source.ISourceResolver;
import de.audi.app.media.IMediaTerminal;
import de.audi.app.media.content.IContentContext;
import de.audi.app.media.content.media.fileplayer.FilePlayerSession;
import de.audi.app.media.content.media.fileplayer.content.*;
import de.audi.app.media.logger.IMediaLogger;
import de.audi.atip.base.IFrameworkAccess;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.log.LogChannel;
import org.dsi.ifc.media.DSIMediaPlayer;
import java.lang.reflect.*;

/** Execute the patched stock controller/listener, not a model of their bytecode. */
public final class P5092EntrySeamTest implements InvocationHandler, P5092FilePlayer.EntryListener {
    final NativeEntrySourceTest.Queue queue = new NativeEntrySourceTest.Queue();
    final NativeEntrySource source = new NativeEntrySource();
    MediaDSIPlayerControllerImpl controller;
    FilePlayerStateImpl modeState;
    int modeRequests, urlRequests, resumes;
    boolean mayPlay;
    MediaDSIPlayerListener failDuringScaling;
    de.audi.app.media.source.MediaCapabilities modeCapabilities = de.audi.app.media.source.MediaCapabilities.EMPTY_CAPABILITIES;
    final DSIMediaPlayer target = (DSIMediaPlayer) proxy(new Class[] {DSIMediaPlayer.class});
    long query;
    int play, bound, stockPosition, stockName;
    final LogChannel log = new LogChannel() {
        public void log(int level, String message, Object a, Object b, Object c, Object d,
                        long x, long y, long z, int flags, Throwable error) {
            if (NativeEntrySourceTest.URL.equals(a) || NativeEntrySourceTest.URL.equals(b)
                    || NativeEntrySourceTest.URL.equals(c) || NativeEntrySourceTest.URL.equals(d))
                throw new AssertionError("Bridge URL reached stock diagnostics");
        }
        public void log(int level, int message, Object a, Object b, Object c, Object d,
                        long x, long y, long z, int flags, Throwable error) {}
    };
    Object proxy(Class[] types) { return Proxy.newProxyInstance(getClass().getClassLoader(), types, this); }
    public Object invoke(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if ("carplayMayPlay".equals(name)) return Boolean.valueOf(mayPlay);
        if ("resumeAudio".equals(name)) throw new AssertionError("borrowed resume touched Media audio");
        if ("setVideoScaling".equals(name) && failDuringScaling != null) {
            failDuringScaling.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR, 1);
            failDuringScaling = null;
        }
        if ("resume".equals(name)) resumes++;
        if ("getState".equals(name)) return modeState;
        if ("setPlaybackURL".equals(name)) urlRequests++;
        if ("setPlaybackMode".equals(name)) modeRequests++;
        if ("getCapabilities".equals(name)) return modeCapabilities;
        if ("getLogChannel".equals(name)) return log;
        if ("getFramework".equals(name) || "getHMIService".equals(name))
            return proxy(new Class[] {method.getReturnType()});
        if ("getLogger".equals(name)) return proxy(new Class[] {IMediaLogger.class});
        if ("main".equals(name)) return log;
        if ("getDispatcher".equals(name)) return queue;
        if ("carplayModeReady".equals(name)) return Boolean.TRUE;
        if ("carplayCancelURL".equals(name)) return null;
        if ("carplayController".equals(name)) return controller;
        if ("carplayTarget".equals(name)) return ((NativeEntrySource.Target) controller).carplayTarget();
        if ("carplayDispatcher".equals(name)) return queue;
        if ("carplayActive".equals(name)) return Boolean.TRUE;
        if ("requestFullyQualifiedName".equals(name)) query = ((Long) args[0]).longValue();
        if ("play".equals(name)) play++;
        if ("updatePlayPosition".equals(name)) {
            check(((Long) args[0]).longValue() == 8 && ((Integer) args[1]).intValue() == 12
                && ((Integer) args[2]).intValue() == 150, "stock ID/seconds forwarding changed");
            stockPosition++;
        }
        if ("responseFullyQualifiedName".equals(name)) stockName++;
        if ("toString".equals(name)) return "seam-fixture";
        if (method.getReturnType() == Boolean.TYPE) return Boolean.FALSE;
        if (method.getReturnType() == Integer.TYPE) return new Integer(0);
        if (method.getReturnType() == Long.TYPE) return new Long(0);
        if (method.getReturnType() == Byte.TYPE) return new Byte((byte) 0);
        if (method.getReturnType().isInterface()) return proxy(new Class[] {method.getReturnType()});
        return null;
    }
    static void check(boolean ok, String why) { NativeEntrySourceTest.check(ok, why); }
    public void bound(String url, long id, DSIMediaPlayer physical) {
        check(NativeEntrySourceTest.URL.equals(url) && id == 8 && physical == target, "wrong native tuple");
        bound++;
    }
    public void position(long id, int pos, int duration) {
        check(id == 8 && pos == 12003 && duration == 150001, "bridge lost raw milliseconds");
    }
    public void unavailable() { throw new AssertionError("unexpected unavailable"); }
    public boolean mayPlay() { return true; }
    public void failed() { throw new AssertionError("unexpected bridge failure"); }

    void run() throws Exception {
        controller = new MediaDSIPlayerControllerImpl(0,
            (IServiceManager) proxy(new Class[] {IServiceManager.class}),
            (IFrameworkAccess) proxy(new Class[] {IFrameworkAccess.class}), queue,
            (ISourceResolver) proxy(new Class[] {ISourceResolver.class}), log);
        Field physical = controller.getClass().getDeclaredField("dsiMediaPlayer");
        physical.setAccessible(true);
        physical.set(controller, target);
        check(((NativeEntrySource.Target) controller).carplayTarget() == target, "physical getter failed");
        FilePlayerContent content = new FilePlayerContent(
            (IContentContext) proxy(new Class[] {IContentContext.class}),
            (IMediaTerminal) proxy(new Class[] {IMediaTerminal.class}), controller);
        FilePlayerSession session = new FilePlayerSession(log,
            (IMediaFilePlayerSession) proxy(new Class[] {IMediaFilePlayerSession.class}));
        Class sessionClass = Class.forName(FilePlayerContent.class.getName() + "$SessionPlayer");
        Constructor constructor = sessionClass.getDeclaredConstructor(new Class[] {
            FilePlayerContent.class, FilePlayerSession.class, IFilePlayer.class});
        constructor.setAccessible(true);
        NativeEntrySource.Handle physicalHandle = (NativeEntrySource.Handle) constructor.newInstance(
            new Object[] {content, session, content});
        FilePlayerStateImpl state = (FilePlayerStateImpl) content.getState();
        check(!physicalHandle.carplayActive(), "inactive stock session reported active");
        check(!physicalHandle.carplayModeReady(), "absent slot treated as mode ready");
        state.setActiveSlot((de.audi.app.media.source.ISourceSlot) proxy(
            new Class[] {de.audi.app.media.source.ISourceSlot.class}));
        check(physicalHandle.carplayModeReady(), "source without playmodes was blocked");
        modeCapabilities = new de.audi.app.media.source.MediaCapabilities(true, true, true, true, true, true, true, true);
        state.setPlaybackMode(7);
        check(!physicalHandle.carplayModeReady(), "unknown normal mode admitted stock invalid request");
        state.setPlaymodes(9, 10);
        check(physicalHandle.carplayModeReady(), "known normal mode refused");
        state.setPlaymodes(Integer.MIN_VALUE, 10);
        check(physicalHandle.carplayModeReady(), "valid signed mode ID confused with unknown -1");
        state.setPlaymodes(9, 10);
        state.setActiveSession(session);
        check(physicalHandle.carplayController() == controller
            && physicalHandle.carplayTarget() == target && physicalHandle.carplayDispatcher() == queue
            && physicalHandle.carplayActive(), "stock SessionPlayer handle getters failed");
        state.setActiveSession(null);
        check(!physicalHandle.carplayActive(), "stock active session replacement hidden");
        // Real stock queue: a waiting URL job must not hold detach behind it.
        Field pendingField = content.getClass().getDeclaredField("filePlayerContentQueue");
        pendingField.setAccessible(true);
        de.audi.app.media.queue.Queue pending = (de.audi.app.media.queue.Queue) pendingField.get(content);
        Field running = pending.getClass().getDeclaredField("currentRunningJob");
        running.setAccessible(true);
        de.audi.app.media.content.media.fileplayer.content.JobPlayURL loading =
            new de.audi.app.media.content.media.fileplayer.content.JobPlayURL(log, content, NativeEntrySourceTest.URL, false);
        running.set(pending, loading);
        physicalHandle.carplayCancelURL();
        check(pending.getRunningJob() == loading, "inactive client aborted another session's URL");
        state.setActiveSession(session);
        physicalHandle.carplayCancelURL();
        check(pending.getRunningJob() == null, "owned waiting URL still blocks detach");
        de.audi.app.media.queue.IQueueJob other = (de.audi.app.media.queue.IQueueJob) proxy(
            new Class[] {de.audi.app.media.queue.IQueueJob.class});
        running.set(pending, other);
        physicalHandle.carplayCancelURL();
        check(pending.getRunningJob() == other, "cancel aborted a non-URL stock job");
        running.set(pending, null);
        FilePlayerSession owned = new FilePlayerSession(log, (IMediaFilePlayerSession) proxy(
            new Class[] {IMediaFilePlayerSession.class, com.luka.carplay.playback.P5092PlaybackAudio.Client.class}));
        IMediaFileSessionPlayer resumeHandle = (IMediaFileSessionPlayer)constructor.newInstance(
            new Object[] {content, owned, content});
        state.setActiveSession(owned);
        state.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_PAUSED);
        resumeHandle.resume(); queue.drain();
        check(resumes == 0 && pending.getRunningJob() == null, "disallowed player resumed");
        mayPlay = true;
        resumeHandle.resume(); queue.drain();
        check(resumes == 1 && pending.getRunningJob() instanceof JobResume, "owned resume did not enqueue JobResume");
        pending.abort(new Class[] {JobResume.class});
        state.setActiveSession(null);
        IMediaPlayerListener stock = (IMediaPlayerListener) proxy(new Class[] {IMediaPlayerListener.class});
        controller.setPlayerListener(stock);
        Field ingress = controller.getClass().getDeclaredField("dsiListener");
        ingress.setAccessible(true);
        MediaDSIPlayerListener listener = (MediaDSIPlayerListener) ingress.get(controller);
        IMediaFileSessionPlayer handle = (IMediaFileSessionPlayer) proxy(
            new Class[] {IMediaFileSessionPlayer.class, NativeEntrySource.Handle.class});
        listener.updatePlaybackMode(0, 129);
        queue.drain();
        modeState = state;
        state.reset();
        state.setActiveSlot((de.audi.app.media.source.ISourceSlot) proxy(
            new Class[] {de.audi.app.media.source.ISourceSlot.class}));
        state.setPlaymodes(0, 1);
        state.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED);
        source.play(handle, NativeEntrySourceTest.URL, this);
        listener.responseFullyQualifiedName(query, "0000000000000007");
        queue.drain();
        check(play == 1 && stockName == 0, "private fence leaked to stock listener");
        IFilePlayer jobPlayer = (IFilePlayer) proxy(new Class[] {IFilePlayer.class, NativeEntrySource.Content.class});
        de.audi.app.media.queue.IQueueExecutionContext execution = (de.audi.app.media.queue.IQueueExecutionContext)
            proxy(new Class[] {de.audi.app.media.queue.IQueueExecutionContext.class});
        String uri = NativeEntrySourceTest.URL;
        check(NativeEntrySource.jobMode(-1, content, new String(uri), false) == -1, "foreign job");
        check(NativeEntrySource.jobMode(-1, content, uri, true) == -1, "repeat changed");
        check(NativeEntrySource.jobMode(7, content, uri, false) == 7, "known mode changed");
        JobPlayURL job = new JobPlayURL(log, jobPlayer, uri, false);
        job.start(execution);
        listener.responseSetPlaybackURL(uri);
        job.onResponsePlaybackURL();
        listener.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY, 1);
        listener.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR, 2);
        check(!NativeEntrySource.staleReady(jobPlayer, uri, false), "invalid state canceled READY");
        listener.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR, 1);
        check(NativeEntrySource.staleReady(jobPlayer, uri, false), "queued error missed");
        check(!NativeEntrySource.staleReady(jobPlayer, new String(uri), false), "foreign URL guarded");
        check(!NativeEntrySource.staleReady(jobPlayer, uri, true), "repeat guarded");
        state.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY);
        Field phase = JobPlayURL.class.getDeclaredField("state");
        phase.setAccessible(true);
        int beforeResume = resumes;
        job.onPlaybackStateChanged();
        check(resumes == beforeResume && phase.getInt(job) == 7, "stale READY advanced the job");
        listener.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY, 1);
        state.setVideoScaling(new VideoScaling(0, 0, 1024, 480));
        failDuringScaling = listener;
        job.onPlaybackStateChanged();
        check(failDuringScaling == null && resumes == beforeResume && phase.getInt(job) == 7,
            "error during scaling advanced the job");
        state.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR);
        job.onPlaybackStateChanged();
        check(phase.getInt(job) == 11, "stock terminal callback did not finish job");
        listener.updatePlaybackState(DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY, 1);
        check(!NativeEntrySource.staleReady(jobPlayer, uri, false), "new READY blocked");
        state.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_STOPPED);
        check(urlRequests == 1 && modeRequests == 0 && state.getPlaybackMode() == -1,
            "confirmed initial mode failed to advance the stock URL job after reset");
        listener.updatePlaybackMode(1, 1); queue.drain();
        new JobPlayURL(log, jobPlayer, uri, false).start(execution);
        check(modeRequests == 1 && urlRequests == 1, "different mode skipped negotiation");
        listener.updatePlaybackMode(0, 2); queue.drain();
        check(NativeEntrySource.jobMode(-1, content, uri, false) == -1, "invalid mode reused");
        listener.updatePlaybackMode(0, 1); queue.drain();
        check(NativeEntrySource.jobMode(-1, content, uri, false) == 0, "valid mode unavailable");
        physical.set(controller, proxy(new Class[] {DSIMediaPlayer.class}));
        check(NativeEntrySource.jobMode(-1, content, uri, false) == -1, "changed proxy reused mode");
        physical.set(controller, target);
        controller.setPlaybackMode(1);
        check(NativeEntrySource.jobMode(-1, content, uri, false) == -1, "pending mode reused");
        listener.updatePlayPosition(8, 12003, 150001, 1);
        queue.drain();
        check((query & NativeEntrySource.FENCE_MASK) == NativeEntrySource.ID_TAG
            && stockPosition == 1, "raw position seam or stock callback failed");
        listener.responseFullyQualifiedName(query, "0000000000000008");
        queue.drain();
        check((query & NativeEntrySource.FENCE_MASK) == NativeEntrySource.URL_TAG, "URL ticket not requested");
        listener.responseFullyQualifiedName(query, NativeEntrySourceTest.URL);
        queue.drain();
        check(bound == 1 && stockName == 0 && source.isCurrent(this), "native FQN seam failed");
        listener.responseFullyQualifiedName(123, "stock-fixture");
        queue.drain();
        check(stockName == 1, "unrelated stock response forwarding changed");
        source.cancel(this);
        physical.set(controller, null);
        check(((NativeEntrySource.Target) controller).carplayTarget() == null, "proxy loss hidden");
    }
    public static void main(String[] args) throws Exception {
        new P5092EntrySeamTest().run();
        System.out.println("P5092 patched stock DSI ingress: native binding, raw milliseconds, private reply isolation and stock forwarding PASS");
    }
}
