package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.interapp.media.IMediaSessionPlayer;
import de.audi.atip.interapp.media.IMediaPlayerSession;
import org.dsi.ifc.media.DSIMediaPlayer;

/** FilePlayer adapter for one URL. Calls and stock callbacks share a serialized owner. */
public final class P5092FilePlayer {
    public interface Permission {
        boolean allowed();
    }

    /**
     * Native producer seam. Implementations must capture request ownership
     * at URL submission, not assign queued DSI callbacks to the latest listener.
     * play submits the stock play exactly once and reports only its native tuple.
     * All methods and callbacks run on the adapter's serialized owner.
     */
    public interface EntrySource {
        void play(IMediaFileSessionPlayer player, String url, EntryListener listener);
        void cancel(EntryListener listener);
        /** Refresh deferred submission; true only after a URL was submitted. */
        boolean refresh(EntryListener listener);
        boolean isCurrent(EntryListener listener);
    }

    public interface EntryListener {
        void bound(String url, long entryID, DSIMediaPlayer target);
        void position(long entryID, int positionMs, int durationMs);
        void unavailable();
        boolean mayPlay();
        void failed();
    }

    /** Mandatory output dependency; all calls share the adapter's Media owner. */
    public interface VideoOutput {
        boolean configure(Object owner, IMediaFileSessionPlayer player);
        boolean show(Object owner, int context);
        boolean confirmed(Object owner);
        boolean release(Object owner);
    }

    public interface AudioOwnership {
        boolean begin(Object owner, Permission permission);
        boolean current(Object owner);
        void end(Object owner);
    }
    private static final int MILLIS_PER_SECOND = 1000;
    private static final int MAX_SEEK_SECONDS = Integer.MAX_VALUE / MILLIS_PER_SECOND;

    private final IMediaFilePlayerService service;
    private final Permission permission;
    private final EntrySource entries;
    private final VideoOutput output;
    private final AudioOwnership audio;
    private Object outputOwner;
    private final int audioConnection;
    private final int sessionType;
    private String url;
    private Session session;
    private boolean wantsPlay, failed;
    private int startMs;

    public P5092FilePlayer(IMediaFilePlayerService service, Permission permission, EntrySource entries,
                    VideoOutput output, AudioOwnership audio, int audioConnection, int sessionType) {
        this.service = service;
        this.permission = permission;
        this.entries = entries;
        this.output = output;
        this.audio = audio;
        this.audioConnection = audioConnection;
        this.sessionType = sessionType;
        if (service == null || permission == null || entries == null || output == null || audio == null)
            throw new IllegalArgumentException("FilePlayer dependencies must be supplied");
    }

    public boolean prepare(String url) {
        return prepare(url, 0);
    }
    public boolean prepare(String url, int positionMs) {
        if (!isClosed() || url == null || url.length() == 0 || positionMs < 0) return false;
        failed = false;
        this.url = url;
        startMs = positionMs;
        return true;
    }
    public boolean canOpen() { return url != null && session == null && !wantsPlay; }
    public boolean starting() {
        return wantsPlay && session != null && !session.closing && !failed
            && (!isBound() || !session.seekableState());
    }
    public boolean hasFailed() { return failed; }
    public boolean requestUI() {
        Session current = session;
        if (!permission.allowed() || current == null || current.closing || !audio.current(current) || !current.seekableState()
                || current.videoContext < 0 || current.entry == null || !current.entry.valid
                || current.entry.target == null || !entries.isCurrent(current.entry)) return false;
        if (!output.show(current, current.videoContext)) return false;
        current.presentationRequested = true;
        if (!permission.allowed()) { stop(); return false; }
        return true;
    }
    public boolean isClosed() { return session == null && outputOwner == null; }
    public boolean isVideoContextConfirmed() {
        return session != null && session.presentationRequested && !session.closing && output.confirmed(session);
    }
    private void releaseOutput() {
        if (outputOwner != null) {
            if (output.release(outputOwner)) outputOwner = null;
        }
    }
    /** Actor tick: retry asynchronous extents and detect a preempting stock screen. */
    public void refresh() {
        try { refreshOwned(); }
        catch (RuntimeException failure) { stop(); throw failure; }
    }
    private void refreshOwned() {
        Session current = session;
        if (!permission.allowed() || (current != null && (current.closing || !audio.current(current)))) { stop(); return; }
        if (current == null) { releaseOutput(); return; }
        current.startIfReady();
        current.syncRoute();
        if (current.entry != null) entries.refresh(current.entry);
        if (current.started && current.entry != null && (!current.entry.valid
                || (current.entry.target != null && !entries.isCurrent(current.entry)))) {
            if (current.seekableState()) failed = true;
            stop(); return;
        }
        if (current.player != null && current.started && current.entry != null
                && current.entry.target != null && entries.isCurrent(current.entry)
                && (current.presentationRequested || current.state == IMediaPlayerSession.STATE_PLAYING)) {
            if (current.videoContext < 0) return;
            if (!output.show(current, current.videoContext)) { stop(); return; }
            current.presentationRequested = true;
            if (!permission.allowed()) stop();
        }
    }
    public boolean isBound() { return session != null && session.entry != null && session.entry.target != null; }

    /** Owner-thread snapshot of this exact native entry. No target-position prediction. */
    public static final class State {
        public boolean ready, playing, paused, positionKnown, durationKnown;
        public int positionMs, durationMs;
    }
    public State state() {
        State result = new State();
        Session current = session;
        if (!permission.allowed() || current == null || current.closing || !current.started
                || !current.seekableState() || !audio.current(current) || current.entry == null) return result;
        Entry entry = current.entry;
        if (!entry.valid || entry.target == null || !entries.isCurrent(entry)) return result;
        result.ready = true;
        result.playing = current.state == IMediaPlayerSession.STATE_PLAYING;
        result.paused = current.state == IMediaPlayerSession.STATE_PAUSED;
        result.positionKnown = entry.positionMs >= 0;
        result.positionMs = result.positionKnown ? entry.positionMs : 0;
        result.durationKnown = entry.durationMs > 0;
        result.durationMs = entry.durationMs;
        return result;
    }

    /** True means the command was admitted. The stock jobs finish asynchronously. */
    public boolean setPlaying(boolean play) {
        if (!permission.allowed() || (session != null && !audio.current(session))) {
            stop();
            return false;
        }
        if (url == null || (session != null && session.closing)) return false;
        if (wantsPlay == play) return true;
        wantsPlay = play;
        if (!play && session != null) {
            session.routePaused = false;
            session.pauseSent = false;
        }
        try {
            if (session == null) {
                Session opening = new Session();
                if (!audio.begin(opening, permission)) { wantsPlay = false; return false; }
                session = opening;
                session.trace("open_request");
                service.open(session);
            } else if (session.player != null) {
                if (!session.started) session.startIfReady();
                else if (entries.refresh(session.entry)) {
                    if (play && !session.carplayAudible()) session.routePaused = true;
                    else if (play) session.player.resume();
                    else session.player.pause();
                }
            }
        } catch (RuntimeException failure) {
            stop();
            throw failure;
        }
        return true;
    }

    public void permissionChanged() {
        if (!permission.allowed()) stop();
    }

    /** Submission only. Native completion and stream seekability are asynchronous. */
    public boolean seekToSeconds(int seconds) {
        return seekToMillis(seconds >= 0 && seconds <= MAX_SEEK_SECONDS ? seconds * MILLIS_PER_SECOND : -1);
    }
    /** SEEK can precede PLAY on the serialized control channel. Replace the
     * prepared start offset without opening a session or predicting position. */
    public boolean seekPrepared(int positionMs) {
        if (!canOpen() || !permission.allowed() || positionMs < 0) return false;
        startMs = positionMs;
        return true;
    }
    public boolean seekToMillis(int positionMs) {
        if (!permission.allowed() || (session != null && !audio.current(session))) {
            stop();
            return false;
        }
        Session current = session;
        if (positionMs < 0 || current == null
                || current.closing || !current.started || current.entry == null) return false;
        Entry entry = current.entry;
        if (!entry.valid || entry.target == null || !current.seekableState()
                || !entries.isCurrent(entry)) return false;
        if (entry.durationMs > 0 && positionMs > entry.durationMs) return false;
        try {
            entry.target.setEntry(entry.id, positionMs);
        } catch (RuntimeException failure) {
            stop();
            throw failure;
        }
        return true;
    }

    public void stop() {
        url = null;
        wantsPlay = false;
        Session ending = session;
        if (ending != null) ending.closing = true;
        RuntimeException audioFailure = null;
        try { if (ending != null) audio.end(ending); } catch (RuntimeException failure) { audioFailure = failure; }
        RuntimeException outputFailure = null;
        try { releaseOutput(); } catch (RuntimeException failure) { outputFailure = failure; }
        if (ending == null) { if (outputFailure != null) throw outputFailure; return; }
        ending.player = null;
        Entry entry = ending.entry;
        if (entry != null) entry.unavailable();
        // Stock close stops the active player and releases audio after detach.
        RuntimeException cancelFailure = null;
        try {
            if (entry != null) {
                entries.cancel(entry);
                ending.entry = null;
            }
        } catch (RuntimeException failure) {
            cancelFailure = failure;
        }
        if (!ending.closeSent) {
            ending.closeSent = true;
            try {
                ending.trace("close_request");
                service.close(ending);
                ending.trace("close_submitted");
            } catch (RuntimeException failure) {
                ending.closeSent = false;
                throw failure;
            }
        }
        if (cancelFailure != null) throw cancelFailure;
        if (outputFailure != null) throw outputFailure;
        if (audioFailure != null) throw audioFailure;
    }

    private final class Entry implements EntryListener {
        private final Session owner;
        private final String requestedUrl;
        private boolean valid = true;
        private DSIMediaPlayer target;
        private long id;
        private int durationMs, positionMs = -1;

        Entry(Session owner, String requestedUrl) {
            this.owner = owner;
            this.requestedUrl = requestedUrl;
        }

        private boolean current() {
            return valid && session == owner && !owner.closing && owner.entry == this;
        }

        public void bound(String url, long entryID, DSIMediaPlayer target) {
            if (!current()) return;
            if (!requestedUrl.equals(url) || target == null
                    || (this.target != null && (this.target != target || id != entryID))) {
                unavailable();
                return;
            }
            this.target = target;
            this.id = entryID;
            owner.startPosition();
        }

        public void position(long entryID, int positionMs, int durationMs) {
            if (!current() || target == null || id != entryID) return;
            // Unknown/invalid duration clears the old bound; never retain stale metadata.
            this.durationMs = durationMs > 0 && positionMs >= 0 ? durationMs : 0;
            this.positionMs = positionMs >= 0 && (durationMs <= 0 || positionMs <= durationMs) ? positionMs : -1;
        }

        public void unavailable() {
            valid = false;
            target = null;
            durationMs = 0;
            positionMs = -1;
        }

        public boolean mayPlay() {
            return current() && owner.carplayAudible();
        }

        public void failed() {
            if (current()) { failed = true; stop(); }
        }
    }

    private final class Session implements IMediaFilePlayerSession, P5092PlaybackAudio.Client {
        private boolean routePaused, pauseSent, routeWaiting;
        public boolean carplayAudible() {
            if (session != this || closing || !wantsPlay || !permission.allowed() || !audio.current(this)) return false;
            if (audio != P5092PlaybackAudio.INSTANCE || P5092PlaybackAudio.mediaStarted(this)) return true;
            if (started && !seekableState()) routePaused = true;
            return false;
        }
        void syncRoute() {
            if (audio != P5092PlaybackAudio.INSTANCE || player == null || !started || !wantsPlay
                    || closing || !seekableState()) return;
            if (!carplayAudible()) {
                if (!pauseSent && state == IMediaPlayerSession.STATE_PLAYING) {
                    pauseSent = true;
                    routePaused = true;
                    trace("route_pause");
                    player.pause();
                }
            } else if (state == IMediaPlayerSession.STATE_PLAYING && !pauseSent) {
                routePaused = false;
            } else if (routePaused && state == IMediaPlayerSession.STATE_PAUSED) {
                routePaused = false;
                pauseSent = false;
                trace("route_resume");
                player.resume();
            }
        }
        private IMediaFileSessionPlayer player;
        private boolean closing, closeSent, started, configured, presentationRequested;
        private int videoContext = -1;
        private void trace(String event) {
            Log.w("PlaybackNative", "wall_ms=" + System.currentTimeMillis() + " event=" + event + " state=" + state + " started=" + started
                + " closing=" + closing + " closeSent=" + closeSent + " context=" + videoContext);
        }
        private Entry entry;
        private int state = IMediaPlayerSession.STATE_NOT_READY;

        boolean seekableState() {
            return state == IMediaPlayerSession.STATE_PLAYING
                || state == IMediaPlayerSession.STATE_PAUSED
                || state == IMediaPlayerSession.STATE_SEEKING;
        }
        void startPosition() {
            if (startMs > 0 && seekableState() && entry != null && entry.target != null) {
                int position = startMs;
                startMs = 0;
                if (!seekToMillis(position)) { failed = true; stop(); }
            }
        }

        void startIfReady() {
            if (player != null && wantsPlay && !started) {
                if (!configured) {
                    outputOwner = this;
                    if (!output.configure(this, player)) return;
                    configured = true;
                }
                if (!carplayAudible()) {
                    if (!routeWaiting) trace("route_wait");
                    routeWaiting = true;
                    return;
                }
                trace("route_started");
                started = true;
                entry = new Entry(this, url);
                entries.play(player, url, entry);
            }
        }

        public int getAudioConnection() { return audioConnection; }
        public int getType() { return sessionType; }
        public String getName() { return "CarPlay Playback V2"; }

        public void onActive(IMediaSessionPlayer player) {
            if (session != this || closing) return;
            trace("active");
            if (!permission.allowed() || !audio.current(this) || !(player instanceof IMediaFileSessionPlayer)) {
                stop();
                return;
            }
            if (this.player != null && this.player != player) {
                stop();
                return;
            }
            this.player = (IMediaFileSessionPlayer) player;
            try {
                startIfReady();
            } catch (RuntimeException failure) {
                failed = true;
                stop();
                throw failure;
            }
        }

        public void onSuspend() {
            if (session == this) { trace("suspend"); stop(); }
        }

        public void onClose() {
            if (session != this) return;
            trace("closed");
            if (!closing && seekableState() && permission.allowed()) failed = true;
            Entry ending = entry;
            entry = null;
            if (ending != null) ending.unavailable();
            // An unsolicited close must retire observation without submitting another close.
            try {
                if (ending != null) entries.cancel(ending);
            } finally {
                try { audio.end(this); }
                catch (RuntimeException failure) { Log.w("PlaybackAudio", "focus reconcile dispatch failed"); }
                session = null;
                url = null;
                wantsPlay = false;
                try { releaseOutput(); } catch (RuntimeException retryOnActorTick) { }
            }
        }

        public void updateState(int state) {
            if (session != this || closing) return;
            boolean changed = this.state != state;
            this.state = state;
            if (changed) trace("state");
            if (state == IMediaPlayerSession.STATE_STOPPED_WITH_ERROR) failed = true;
            startPosition();
            if (started && !seekableState() && state != IMediaPlayerSession.STATE_READY
                    && entry != null) entry.unavailable();
        }
        // Public position callbacks have no entry ID and cannot authorize a seek.
        public void updatePlayPosition(int position, int duration) {}
        public void updateVideoContext(int context) {
            if (session != this || closing) return;
            if (!P5092VideoDisplay.validContext(context)
                    || (videoContext >= 0 && videoContext != context)) { failed = true; stop(); return; }
            videoContext = context;
            trace("video_context");
        }
    }
}
