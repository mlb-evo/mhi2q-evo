import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.interapp.media.IMediaSessionPlayer;

/** Offline prototype for one URL. Calls and stock callbacks share a serialized owner. */
final class P5092FilePlayer {
    interface Permission {
        boolean allowed();
    }

    private final IMediaFilePlayerService service;
    private final Permission permission;
    private final int audioConnection;
    private final int sessionType;
    private String url;
    private Session session;
    private boolean wantsPlay;

    P5092FilePlayer(IMediaFilePlayerService service, Permission permission,
                    int audioConnection, int sessionType) {
        this.service = service;
        this.permission = permission;
        this.audioConnection = audioConnection;
        this.sessionType = sessionType;
    }

    boolean prepare(String url) {
        if (session != null || url == null || url.length() == 0) return false;
        this.url = url;
        return true;
    }

    /** True means the command was admitted. The stock jobs finish asynchronously. */
    boolean setPlaying(boolean play) {
        if (!permission.allowed()) {
            stop();
            return false;
        }
        if (url == null || (session != null && session.closing)) return false;
        if (wantsPlay == play) return true;
        wantsPlay = play;
        try {
            if (session == null) {
                session = new Session();
                service.open(session);
            } else if (session.player != null) {
                if (!session.started) session.startIfReady();
                else if (play) session.player.resume();
                else session.player.pause();
            }
        } catch (RuntimeException failure) {
            stop();
            throw failure;
        }
        return true;
    }

    void permissionChanged() {
        if (!permission.allowed()) stop();
    }

    void stop() {
        url = null;
        wantsPlay = false;
        Session ending = session;
        if (ending == null || ending.closeSent) return;
        ending.closing = true;
        ending.closeSent = true;
        ending.player = null;
        // Stock close stops the active player and releases audio after detach.
        try {
            service.close(ending);
        } catch (RuntimeException failure) {
            ending.closeSent = false;
            throw failure;
        }
    }

    private final class Session implements IMediaFilePlayerSession {
        private IMediaFileSessionPlayer player;
        private boolean closing, closeSent, started;

        void startIfReady() {
            if (player != null && wantsPlay && !started) {
                started = true;
                player.play(url, false);
            }
        }

        public int getAudioConnection() { return audioConnection; }
        public int getType() { return sessionType; }
        public String getName() { return "CarPlay Playback V2"; }

        public void onActive(IMediaSessionPlayer player) {
            if (session != this || closing) return;
            if (!permission.allowed() || !(player instanceof IMediaFileSessionPlayer)) {
                stop();
                return;
            }
            this.player = (IMediaFileSessionPlayer) player;
            try {
                startIfReady();
            } catch (RuntimeException failure) {
                stop();
                throw failure;
            }
        }

        public void onSuspend() {
            if (session == this) stop();
        }

        public void onClose() {
            if (session != this) return;
            session = null;
            stop();
        }

        public void updateState(int state) {}
        public void updatePlayPosition(int position, int duration) {}
        public void updateVideoContext(int context) {}
    }
}
