import de.audi.app.media.audio.AudioState;
import de.audi.app.media.audio.IAudioManager;
import de.audi.app.media.content.media.PlayTime;
import de.audi.app.media.content.media.fileplayer.FilePlayerSession;
import de.audi.app.media.content.media.fileplayer.IFilePlayerController;
import de.audi.app.media.content.media.fileplayer.JobSessionClose;
import de.audi.app.media.content.media.fileplayer.content.FilePlayerAdapterImpl;
import de.audi.app.media.content.media.fileplayer.content.FilePlayerContent;
import de.audi.app.media.content.media.fileplayer.content.IFilePlayer;
import de.audi.app.media.content.media.fileplayer.content.IFilePlayerListener;
import de.audi.app.media.content.media.fileplayer.content.IFilePlayerState;
import de.audi.app.media.content.media.fileplayer.content.JobAttachSession;
import de.audi.app.media.content.media.fileplayer.content.JobDettachSession;
import de.audi.app.media.content.media.fileplayer.content.JobPause;
import de.audi.app.media.content.media.fileplayer.content.JobPlayURL;
import de.audi.app.media.content.media.fileplayer.content.JobResume;
import de.audi.app.media.content.media.fileplayer.content.JobSeek;
import de.audi.app.media.content.media.online.content.IOnlinePlayer;
import de.audi.app.media.content.media.online.content.JobSeekToTime;
import de.audi.app.media.content.media.online.content.OnlinePlayerState;
import de.audi.app.media.queue.IQueueExecutionContext;
import de.audi.app.media.source.ISourceSlot;
import de.audi.app.media.source.MediaCapabilities;
import de.audi.atip.audio.AudioConnection;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.log.LogChannel;
import org.dsi.ifc.media.DSIMediaPlayer;

import java.lang.reflect.Constructor;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

/** Runs the shipped P5092 jobs. Only their audio, hardware and queue interfaces are doubled. */
public final class P5092FilePlayerLifecycleTest implements InvocationHandler {
    private static final int AUDIO_IDLE = 0;
    private static final int AUDIO_AUDIBLE = 2;
    private static final String URL = "http://example.invalid/fixture.mp4";
    private static final LogChannel LOG = new LogChannel() {
        public void log(int level, String message, Object a, Object b, Object c, Object d,
                        long x, long y, long z, int flags, Throwable error) {}
        public void log(int level, int message, Object a, Object b, Object c, Object d,
                        long x, long y, long z, int flags, Throwable error) {}
    };

    private final StringBuffer calls = new StringBuffer();
    private final IAudioManager audio = (IAudioManager) proxy(IAudioManager.class);
    private final IFilePlayerState state = (IFilePlayerState) proxy(IFilePlayerState.class);
    private final ISourceSlot slot = (ISourceSlot) proxy(ISourceSlot.class);
    private final OnlinePlayerState online = new OnlinePlayerState();
    private boolean borrowed, mayPlay;
    private int connection = AudioConnection.UNDEFINED;
    private int audioState = AUDIO_IDLE;
    private int playback = DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY;
    private FilePlayerSession active;
    private MediaCapabilities capabilities = MediaCapabilities.EMPTY_CAPABILITIES;
    private int currentMode, normalMode, repeatMode;

    private Object proxy(Class type) {
        return Proxy.newProxyInstance(type.getClassLoader(), new Class[] {type}, this);
    }

    public Object invoke(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if ("carplayMayPlay".equals(name)) return Boolean.valueOf(mayPlay);
        if ("getState".equals(name)) return proxy instanceof IOnlinePlayer ? (Object) online : state;
        if ("getAudioManager".equals(name)) return audio;
        if ("getAudioState".equals(name)) return new AudioState(connection, audioState);
        if ("getAudioConnection".equals(name)) return new Integer(borrowed ? AudioConnection.IOS_MEDIA : AudioConnection.FILE_PLAYER_BORDBOOK);
        if ("getType".equals(name)) return new Integer(IMediaFilePlayerSession.TYPE_BOARDBOOK);
        if ("getName".equals(name)) return "P5092 bench fixture";
        if ("getPlayerID".equals(name)) return new Integer(DSIMediaPlayer.PHYSICALPLAYERID_1);
        if ("getPlaybackState".equals(name)) return new Integer(playback);
        if ("getActiveSession".equals(name)) return active;
        if ("getActiveSlot".equals(name)) return slot;
        if ("getCapabilities".equals(name)) return capabilities;
        if ("getPlaybackMode".equals(name)) return new Integer(currentMode);
        if ("getNormalPlayMode".equals(name)) return new Integer(normalMode);
        if ("getRepeatPlayMode".equals(name)) return new Integer(repeatMode);
        if ("setPlaybackMode".equals(name)) { calls.append("mode=").append(args[0]).append(' '); return null; }
        if ("getVideoScaling".equals(name)) return null;
        if ("isActiveSession".equals(name)) return Boolean.valueOf(active != null);
        if ("removeHighPrioSessionFromPendingList".equals(name)) return null;
        if ("setActiveSession".equals(name)) {
            active = (FilePlayerSession) args[0];
            calls.append(active != null ? "attached " : "cleared ");
        } else if ("requestAudio".equals(name)) {
            check(((Integer) args[0]).intValue() == AudioConnection.FILE_PLAYER_BORDBOOK,
                  "audio request used a different connection");
            calls.append("request ");
        } else if ("resumeAudio".equals(name)) {
            calls.append("resume ");
            return Boolean.TRUE;
        } else if ("updateVideoContext".equals(name)) {
            check(((Integer) args[0]).intValue() == 25, "wrong stock player context");
            calls.append("context ");
        } else if ("onActive".equals(name)) {
            check(args[0] instanceof IMediaFileSessionPlayer, "wrong player interface");
            calls.append("active ");
        } else if ("updateState".equals(name)) {
            calls.append("state=").append(args[0]).append(' ');
        } else if ("setPlaybackURL".equals(name)) {
            check(URL.equals(args[0]), "wrong playback URL");
            calls.append("setPlaybackURL ");
        } else if ("seek".equals(name)) {
            calls.append("seek=").append(args[0]).append(' ');
        } else if ("setPlayposition".equals(name)) {
            calls.append("entry=").append(args[0]).append(" position=").append(args[1]).append(' ');
        } else if ("requestVolumelock".equals(name) || "releaseAudio".equals(name)
                   || "jobFinished".equals(name) || "sessionDettached".equals(name)
                   || "stop".equals(name) || "onClose".equals(name)
                   || "pause".equals(name) || "resume".equals(name) || "releaseVolumelock".equals(name)
                   || "detachActiveSession".equals(name) || "restoreLastAudioContext".equals(name)) {
            calls.append(name).append(' ');
        } else {
            throw new AssertionError("Unexpected call: " + method);
        }
        return null;
    }

    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private void expect(String expected) {
        check(expected.equals(calls.toString()), "expected " + expected + "but saw " + calls);
        calls.setLength(0);
    }

    private void runUrl(IFilePlayer player, IQueueExecutionContext queue) {
        playback = DSIMediaPlayer.PLAYBACKSTATE_PLAYING;
        JobPlayURL load = new JobPlayURL(LOG, player, URL, false);
        load.start(queue);
        expect("stop ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_STOPPED;
        load.onPlaybackStateChanged();
        expect("setPlaybackURL ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY;
        load.onPlaybackStateChanged();
        expect("");
        load.onResponsePlaybackURL();
        expect("");
        load.onPlaybackStateChanged();
        expect("resume ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_PLAYING;
        load.onPlaybackStateChanged();
        expect(borrowed ? "state=2 jobFinished " : "state=2 releaseVolumelock jobFinished ");

        JobPause pause = new JobPause(LOG, player);
        pause.start(queue);
        expect("pause ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_PAUSED;
        pause.onPlaybackStateChanged();
        expect(borrowed ? "state=3 jobFinished " : "state=3 releaseVolumelock jobFinished ");

        JobSeek seek = new JobSeek(LOG, player, audio, true);
        seek.start(queue);
        expect("seek=true ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_SEEK_SLOWFW;
        seek.onPlaybackStateChanged();
        expect(borrowed ? "state=4 jobFinished " : "state=4 releaseVolumelock jobFinished ");

        JobResume resume = new JobResume(LOG, player);
        resume.start(queue);
        expect("resume ");
        playback = DSIMediaPlayer.PLAYBACKSTATE_PLAYING;
        resume.onPlaybackStateChanged();
        expect(borrowed ? "state=2 jobFinished " : "state=2 releaseVolumelock jobFinished ");
    }

    void run(boolean borrowed) throws Exception {
        this.borrowed = borrowed;
        IFilePlayer player = (IFilePlayer) proxy(IFilePlayer.class);
        IQueueExecutionContext queue = (IQueueExecutionContext) proxy(IQueueExecutionContext.class);
        IMediaFilePlayerSession client = (IMediaFilePlayerSession) (borrowed ?
            Proxy.newProxyInstance(getClass().getClassLoader(), new Class[] {IMediaFilePlayerSession.class,
                com.luka.carplay.playback.P5092PlaybackAudio.Client.class}, this) : proxy(IMediaFilePlayerSession.class));
        FilePlayerSession session = new FilePlayerSession(LOG, client);
        Class sessionPlayer = Class.forName(FilePlayerContent.class.getName() + "$SessionPlayer");
        Constructor sessionCtor = sessionPlayer.getDeclaredConstructor(new Class[] {
            FilePlayerContent.class, FilePlayerSession.class, IFilePlayer.class
        });
        sessionCtor.setAccessible(true);
        Object handle = sessionCtor.newInstance(new Object[] {null, session, player});
        JobAttachSession attach = (JobAttachSession) JobAttachSession.class.getConstructor(
            new Class[] {LogChannel.class, IFilePlayer.class, sessionPlayer, FilePlayerAdapterImpl.class}
        ).newInstance(new Object[] {LOG, player, handle, new FilePlayerAdapterImpl(LOG, player)});

        attach.start(queue);
        if (!borrowed) {
            expect("request resume requestVolumelock ");
            attach.onAudioStateChanged();
            expect("");
            connection = AudioConnection.FILE_PLAYER_BORDBOOK;
            attach.onAudioStateChanged();
            expect("");
            audioState = AUDIO_AUDIBLE;
            attach.onAudioStateChanged();
        }
        expect("attached context state=1 active jobFinished ");
        if (borrowed) {
            playback = DSIMediaPlayer.PLAYBACKSTATE_STOPPED;
            audioState = AUDIO_AUDIBLE;
            JobPlayURL blocked = new JobPlayURL(LOG, player, URL, false);
            blocked.start(queue); expect("setPlaybackURL ");
            blocked.onResponsePlaybackURL();
            playback = DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY;
            blocked.onPlaybackStateChanged(); expect("pause ");
            mayPlay = true;
            audioState = AUDIO_IDLE;
        }
        runUrl(player, queue);

        playback = DSIMediaPlayer.PLAYBACKSTATE_PLAYING;
        JobSessionClose close = new JobSessionClose(
            LOG, (IFilePlayerController) proxy(IFilePlayerController.class), client);
        close.start(queue);
        expect("detachActiveSession ");
        JobDettachSession detach = new JobDettachSession(
            LOG, player, (IFilePlayerListener) proxy(IFilePlayerListener.class));
        detach.start(queue);
        expect("stop ");
        detach.onPlaybackStateChanged();
        expect("");
        playback = DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR;
        detach.onPlaybackStateChanged();
        expect("");
        playback = DSIMediaPlayer.PLAYBACKSTATE_STOPPED;
        detach.onPlaybackStateChanged();
        expect(borrowed ? "cleared sessionDettached jobFinished " : "resume releaseAudio cleared sessionDettached jobFinished ");
        close.onActiveSessionDetached();
        expect(borrowed ? "onClose restoreLastAudioContext jobFinished " : "onClose releaseAudio restoreLastAudioContext jobFinished ");
        detach.start(queue);
        expect("jobFinished ");

        /* The fast path checks the route ID even when it is currently idle. */
        audioState = AUDIO_IDLE;
        attach.start(queue);
        expect("attached context state=1 active jobFinished ");
    }

    private void runAbsoluteSeek() {
        IOnlinePlayer player = (IOnlinePlayer) proxy(IOnlinePlayer.class);
        IQueueExecutionContext queue = (IQueueExecutionContext) proxy(IQueueExecutionContext.class);
        online.setCurrentEntryId(4294967303L);
        online.setCurrentPlayTime(new PlayTime(12, 150));
        online.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY);
        new JobSeekToTime(LOG, player, 90).start(queue);
        expect("jobFinished ");
        online.setPlaybackState(DSIMediaPlayer.PLAYBACKSTATE_PLAYING);
        new JobSeekToTime(LOG, player, 90).start(queue);
        expect("entry=4294967303 position=90 jobFinished ");
        new JobSeekToTime(LOG, player, -5).start(queue);
        expect("entry=4294967303 position=0 jobFinished ");
        new JobSeekToTime(LOG, player, 151).start(queue);
        expect("entry=4294967303 position=150 jobFinished ");
    }

    private void runModeAdmission() {
        de.audi.app.media.content.media.fileplayer.content.FilePlayerStateImpl initial =
            new de.audi.app.media.content.media.fileplayer.content.FilePlayerStateImpl();
        check(initial.getNormalPlayMode() == -1 && initial.getPlaybackMode() == -1,
            "stock unknown mode sentinel changed");
        capabilities = new MediaCapabilities(true, true, true, true, true, true, true, true);
        playback = DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY;
        playback = DSIMediaPlayer.PLAYBACKSTATE_STOPPED;
        normalMode = initial.getNormalPlayMode(); currentMode = 7;
        IFilePlayer player = (IFilePlayer) proxy(IFilePlayer.class);
        IQueueExecutionContext queue = (IQueueExecutionContext) proxy(IQueueExecutionContext.class);
        JobPlayURL missing = new JobPlayURL(LOG, player, URL, false);
        missing.start(queue);
        expect("mode=-1 ");
        check(calls.length() == 0, "URL submitted without mode ACK");
        // A real native rejection has no mode callback. Do not invent one.
        missing.abort(true);
        expect("");
        normalMode = 9;
        JobPlayURL valid = new JobPlayURL(LOG, player, URL, false);
        valid.start(queue); expect("mode=9 ");
        currentMode = normalMode;
        valid.onPlaybackModeChanged(); expect("setPlaybackURL ");
    }

    public static void main(String[] args) throws Exception {
        P5092FilePlayerLifecycleTest test = new P5092FilePlayerLifecycleTest();
        test.run(false);
        new P5092FilePlayerLifecycleTest().run(true);
        test.runAbsoluteSeek();
        test.runModeAdmission();
        System.out.println("P5092 stock FilePlayer attach, URL, pause/resume, seek and release PASS");
    }
}
