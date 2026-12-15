package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.esolutions.fw.util.commons.job.DispatcherBase;
import org.dsi.ifc.media.DSIMediaPlayer;

/** P5092-only bridge. Never replaces the stock controller's player listener.
 * Public adapter operations must run on the handle's Media dispatcher. DSI
 * ingress snapshots a request BEFORE queuing its callback on that dispatcher.
 */
public final class NativeEntrySource implements P5092FilePlayer.EntrySource {
    // Private preload extension; mirror src/hook_media/entry_protocol.h.
    public static final long FENCE_TAG = 0x4350465000000000L;
    public static final long ID_TAG = 0x4350465100000000L;
    public static final long URL_TAG = 0x4350465200000000L;
    public static final long FENCE_MASK = 0xffffffff00000000L;
    private static final long NONCE_MASK = 0xffffffffL;
    private static final int FENCE_HEX_LENGTH = 16;
    private static final int VALIDITY_VALID = 1;
    private static final int VALIDITY_INITIAL = 0x81;
    private static final int VALIDITY_INVALID = 2;
    private static final long LOOKUP_TIMEOUT_MS = 5000;
    private static final int MAX_OWNERS = 2;
    private static final Request[] owners = new Request[MAX_OWNERS];
    private static long nonce;

    /** Implemented on the pinned stock SessionPlayer by the build-time patch. */
    public interface Handle {
        Object carplayController();
        DSIMediaPlayer carplayTarget();
        DispatcherBase carplayDispatcher();
        boolean carplayActive();
        boolean carplayModeReady();
        void carplayCancelURL();
    }

    /** Implemented on the pinned physical DSI controller by the same patch. */
    public interface Content { Object carplayController(); }
    public interface Target {
        Object carplayMode();
        DSIMediaPlayer carplayTarget();
    }
    public interface MediaOwner {
        DispatcherBase carplayDispatcher();
    }

    private static final class Request {
        final IMediaFileSessionPlayer player;
        final Handle handle;
        final Object controller;
        final DSIMediaPlayer target;
        final DispatcherBase dispatcher;
        final P5092FilePlayer.EntryListener listener;
        final String url;
        final long challenge;
        boolean active = true, fenceReady, submitted, paused, modeWaiting, lookupPending, idConfirmed, bound;
        Object timeout;
        volatile boolean ingressFailed;
        // DSI callbacks arrive before the Media dispatcher processes them.
        boolean urlAcknowledged, readySeen;
        volatile boolean readySuperseded;
        long fence, entry;
        int positionMs, durationMs;
        boolean positionQueued;
        long incomingID;
        int incomingPosition, incomingDuration, incomingValidity;

        Request(IMediaFileSessionPlayer player, Handle handle, String url,
                P5092FilePlayer.EntryListener listener, long challenge) {
            this.player = player;
            this.handle = handle;
            this.controller = handle.carplayController();
            this.target = handle.carplayTarget();
            this.dispatcher = handle.carplayDispatcher();
            this.url = url;
            this.listener = listener;
            this.challenge = challenge;
        }

        String phase() {
            return bound ? "bound" : !fenceReady ? "fence"
                : !submitted ? (paused ? "paused" : modeWaiting ? "mode" : "submit")
                : !lookupPending ? "position" : !idConfirmed ? "id" : "url";
        }
        void trace(String event) {
            Log.w("PlaybackEntry", "wall_ms=" + System.currentTimeMillis() + " event=" + event + " nonce=" + (challenge & NONCE_MASK)
                + " phase=" + phase() + " entry=" + entry + " fence=" + fence);
        }
        void fail(String reason) {
            if (active) trace(reason);
            retire(true);
        }
        boolean current() {
            if (!active) return false;
            if (ingressFailed || !handle.carplayActive() || handle.carplayController() != controller
                    || handle.carplayTarget() != target) {
                fail(ingressFailed ? "dispatch_refused" : "owner_changed");
                return false;
            }
            return true;
        }

        long idQuery() { return ID_TAG | (challenge & NONCE_MASK); }
        long urlQuery() { return URL_TAG | (challenge & NONCE_MASK); }

        long counter(String value) {
            if (value == null || value.length() != FENCE_HEX_LENGTH) return -1;
            long result = 0;
            for (int i = 0; i < value.length(); i++) {
                char c = value.charAt(i);
                int digit = c >= '0' && c <= '9' ? c - '0'
                    : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                if (digit < 0) return -1;
                result = (result << 4) | digit;
            }
            return result >= 0 && result < FENCE_TAG ? result : -1;
        }

        void retire(boolean notify) {
            synchronized (owners) {
                if (!active) return;
                active = false;
                for (int i = 0; i < owners.length; i++)
                    if (owners[i] == this) owners[i] = null;
            }
            if (notify) {
                try { handle.carplayCancelURL(); }
                finally { listener.failed(); }
            }
        }

        void response(long id, String value) {
            if (!current()) return;
            try {
                if (!fenceReady) {
                    if (id != challenge) return;
                    long counter = counter(value);
                    // Fail closed at namespace exhaustion, never wrap a fence.
                    if (counter < 0 || counter >= FENCE_TAG) { fail("fence_invalid"); return; }
                    synchronized (owners) { fence = counter; fenceReady = true; }
                    trace("fence_received");
                    refresh();
                } else if (lookupPending && !idConfirmed && id == idQuery()) {
                    if (counter(value) != entry) { fail("id_mismatch"); return; }
                    idConfirmed = true;
                    trace("id_confirmed");
                    target.requestFullyQualifiedName(urlQuery());
                } else if (lookupPending && idConfirmed && id == urlQuery()) {
                    if (!url.equals(value)) { fail("url_mismatch"); return; }
                    lookupPending = false;
                    bound = true;
                    trace("bound");
                    listener.bound(url, entry, target);
                    if (active) listener.position(entry, positionMs, durationMs);
                }
            } catch (RuntimeException failure) {
                fail("response_exception");
                throw failure;
            }
        }

        void armTimeout() {
            final Object token = new Object();
            timeout = token;
            dispatcher.execute(new Runnable() {
                public void run() {
                    if (timeout == token && current() && !bound && listener.mayPlay()) fail("lookup_timeout");
                }
            }, LOOKUP_TIMEOUT_MS);
        }

        void refresh() {
            if (!current()) return;
            boolean play = listener.mayPlay();
            if (!play) {
                paused = true;
                timeout = null;
                return;
            }
            boolean resumed = paused;
            paused = false;
            if (!bound && resumed) armTimeout();
            if (fenceReady && !submitted) {
                if (!handle.carplayModeReady()) {
                    if (!modeWaiting) { modeWaiting = true; trace("mode_pending"); }
                    return;
                }
                if (modeWaiting) trace("mode_ready");
                modeWaiting = false;
                armTimeout();
                // Publish submission and the fence together to raw DSI ingress.
                synchronized (owners) { submitted = true; }
                PlaybackTrace.source(controller, url);
                trace("url_submit");
                player.play(url, false);
                trace("url_submitted");
            }
        }

        void position(long id, int position, int duration, int validity) {
            if (!current() || !submitted) return;
            if (id <= fence || id >= FENCE_TAG) return;
            if (validity != VALIDITY_VALID && validity != VALIDITY_INITIAL) {
                fail("position_invalid");
                return;
            }
            if ((bound || lookupPending) && id != entry) {
                fail("entry_changed");
                return;
            }
            positionMs = position;
            durationMs = duration;
            if (bound) {
                listener.position(id, position, duration);
            } else if (!lookupPending) {
                entry = id;
                lookupPending = true;
                trace("position_received");
                try { target.requestFullyQualifiedName(idQuery()); }
                catch (RuntimeException failure) { fail("id_query_exception"); throw failure; }
            }
        }
    }

    public void play(IMediaFileSessionPlayer player, String url,
                     P5092FilePlayer.EntryListener listener) {
        if (!(player instanceof Handle) || listener == null || url == null)
            throw new IllegalArgumentException("Missing P5092 native entry handle");
        Handle handle = (Handle) player;
        DispatcherBase dispatcher = handle.carplayDispatcher();
        if (dispatcher == null || !dispatcher.isDispatchThread())
            throw new IllegalStateException("FilePlayer requires the Media dispatcher");
        final Request request;
        synchronized (owners) {
            if (nonce == NONCE_MASK) throw new IllegalStateException("Entry nonce exhausted");
            request = new Request(player, handle, url, listener, FENCE_TAG | ++nonce);
            if (request.controller == null || request.target == null)
                throw new IllegalStateException("Native Media source unavailable");
            int free = -1;
            for (int i = 0; i < owners.length; i++) {
                if (owners[i] != null && owners[i].controller == request.controller)
                    throw new IllegalStateException("Native Media source already owned");
                if (owners[i] == null) free = i;
            }
            if (free < 0) throw new IllegalStateException("Native Media source capacity");
            owners[free] = request;
        }
        try {
            request.armTimeout();
            request.trace("fence_request");
            request.target.requestFullyQualifiedName(request.challenge);
        } catch (RuntimeException failure) {
            request.fail("fence_query_exception");
            throw failure;
        }
    }

    public boolean refresh(P5092FilePlayer.EntryListener listener) {
        Request request = null;
        synchronized (owners) {
            for (int i = 0; i < owners.length; i++)
                if (owners[i] != null && owners[i].listener == listener) request = owners[i];
        }
        if (request != null) {
            if (!request.dispatcher.isDispatchThread())
                throw new IllegalStateException("FilePlayer refresh requires the Media dispatcher");
            request.refresh();
            return request.active && request.submitted;
        }
        return false;
    }

    public void cancel(P5092FilePlayer.EntryListener listener) {
        Request ending = null;
        synchronized (owners) {
            for (int i = 0; i < owners.length; i++)
                if (owners[i] != null && owners[i].listener == listener) ending = owners[i];
        }
        if (ending != null) {
            if (!ending.dispatcher.isDispatchThread())
                throw new IllegalStateException("FilePlayer cancel requires the Media dispatcher");
            ending.trace("cancel");
            ending.retire(false);
            ending.handle.carplayCancelURL();
        }
    }

    public boolean isCurrent(P5092FilePlayer.EntryListener listener) {
        Request request = null;
        synchronized (owners) {
            for (int i = 0; i < owners.length; i++)
                if (owners[i] != null && owners[i].listener == listener) request = owners[i];
        }
        return request != null && request.dispatcher.isDispatchThread()
            && request.current() && request.bound;
    }

    private static final int UNKNOWN_MODE = -1;
    private static final class Mode {
        final DSIMediaPlayer proxy;
        final int id;
        Mode(DSIMediaPlayer proxy, int id) { this.proxy = proxy; this.id = id; }
    }

    /** Stored on this physical controller across FilePlayerContent.activate/reset. */
    public static Object observedMode(Target controller, int id, int validity) {
        DSIMediaPlayer proxy = controller.carplayTarget();
        PlaybackTrace.event(controller, "mode_validity", validity);
        if (proxy == null || id == UNKNOWN_MODE
                || (validity != VALIDITY_VALID && validity != VALIDITY_INITIAL)) return null;
        return new Mode(proxy, id);
    }

    /** Observe only this request's response window. Never retain the returned URL. */
    public static void urlResponse(Target controller, String returned) {
        Request r = snapshot(controller);
        if (r == null || controller.carplayTarget() != r.target) return;
        synchronized (owners) {
            if (!r.active || !r.submitted) return;
            r.urlAcknowledged = true;
        }
        PlaybackTrace.event(controller, "url_response_match",
            returned == null || returned.length() == 0 ? -1 : r.url.equals(returned) ? 1 : 0);
    }

    public static void playbackState(Target controller, int state, int validity) {
        Request r = snapshot(controller);
        if (r == null || controller.carplayTarget() != r.target) return;
        synchronized (owners) {
            if (!r.active || !r.submitted) return;
            if (r.urlAcknowledged && validity == VALIDITY_VALID) {
                if (state == DSIMediaPlayer.PLAYBACKSTATE_STOPPED_WITH_ERROR) {
                    if (r.readySeen) r.readySuperseded = true;
                } else {
                    r.readySuperseded = false;
                    r.readySeen = state == DSIMediaPlayer.PLAYBACKSTATE_READY_TO_PLAY;
                }
            }
        }
        PlaybackTrace.event(controller, "dsi_state", state);
        PlaybackTrace.event(controller, "dsi_state_validity", validity);
    }

    private static Request ownedJob(Object player, String url, boolean repeat) {
        if (repeat || !(player instanceof Content)) return null;
        Object controller = ((Content) player).carplayController();
        if (!(controller instanceof Target)) return null;
        Request r = snapshot(controller);
        if (r == null || r.url != url || !r.dispatcher.isDispatchThread() || !r.active
                || !r.submitted || r.ingressFailed || !r.handle.carplayActive()
                || r.handle.carplayController() != controller || r.handle.carplayTarget() != r.target
                || !r.listener.mayPlay()) return null;
        return r;
    }

    /** Leave the job waiting for the stock error callback already in the queue. */
    public static boolean staleReady(Object player, String url, boolean repeat) {
        Request r = ownedJob(player, url, repeat);
        if (r == null || !r.readySuperseded) return false;
        PlaybackTrace.event(r.controller, "url_stale_ready", 1);
        return true;
    }

    /** Only substitute a missing read inside our exact non-repeat JobPlayURL. */
    public static int jobMode(int current, Object player, String url, boolean repeat) {
        if (current != UNKNOWN_MODE) return current;
        Request r = ownedJob(player, url, repeat);
        if (r == null) return current;
        Object controller = r.controller;
        Mode mode = (Mode) ((Target) controller).carplayMode();
        if (mode == null || mode.proxy != r.target || mode.id !=
                ((de.audi.app.media.content.media.fileplayer.content.IFilePlayer)player).getState().getNormalPlayMode())
            return current;
        PlaybackTrace.event(controller, "mode_restored", mode.id);
        return mode.id;
    }

    /** Stock -1 means unknown. Do not synthesize a mode or acknowledge it. */
    public static boolean modeReady(Object value) {
        de.audi.app.media.content.media.fileplayer.content.IFilePlayerState state =
            (de.audi.app.media.content.media.fileplayer.content.IFilePlayerState) value;
        de.audi.app.media.source.ISourceSlot slot = state.getActiveSlot();
        if (slot == null) return false;
        de.audi.app.media.source.MediaCapabilities capabilities = slot.getCapabilities();
        return capabilities != null && (!capabilities.isPlaymodes()
            || state.getNormalPlayMode() != UNKNOWN_MODE);
    }

    private static Request snapshot(Object controller) {
        synchronized (owners) {
            for (int i = 0; i < owners.length; i++)
                if (owners[i] != null && owners[i].controller == controller) return owners[i];
        }
        return null;
    }

    private static void enqueue(Request request, Runnable task) {
        try { request.dispatcher.execute(task); }
        catch (RuntimeException failure) {
            // Never interrupt the stock raw DSI callback or close a session on
            // its ingress thread. The next owner operation/timeout closes it.
            request.ingressFailed = true;
        }
    }

    /** Called at raw DSI ingress, before stock delayed listener selection. */
    public static boolean response(Object controller, final long id, final String value) {
        // Consume private replies even after cancellation, before stock URL logging.
        long tag = id & FENCE_MASK;
        boolean privateReply = tag == FENCE_TAG || tag == ID_TAG || tag == URL_TAG;
        if (!privateReply) return false;
        Request found = null;
        synchronized (owners) {
            for (int i = 0; i < owners.length; i++)
                if (owners[i] != null && owners[i].controller == controller
                        && (owners[i].challenge & NONCE_MASK) == (id & NONCE_MASK)) found = owners[i];
        }
        if (found == null) return true;
        final Request request = found;
        enqueue(request, new Runnable() {
            public void run() { request.response(id, value); }
        });
        return true;
    }

    public static void position(Object controller, final long id, final int position,
                                final int duration, final int validity) {
        final Request request = snapshot(controller);
        if (request == null) return;
        synchronized (owners) {
            // Old-entry updates cannot poison this URL's coalesced mailbox.
            // fence/submitted are published under the same lock before play.
            if (!request.active || !request.submitted || id <= request.fence || id >= FENCE_TAG) return;
            boolean invalidQueued = request.positionQueued
                && (request.incomingID != id
                    || (request.incomingValidity != VALIDITY_VALID
                        && request.incomingValidity != VALIDITY_INITIAL));
            request.incomingID = id;
            request.incomingPosition = position;
            request.incomingDuration = duration;
            request.incomingValidity = invalidQueued ? VALIDITY_INVALID : validity;
            if (request.positionQueued) return;
            request.positionQueued = true;
        }
        enqueue(request, new Runnable() {
            public void run() {
                long entry;
                int time, length, state;
                synchronized (owners) {
                    request.positionQueued = false;
                    entry = request.incomingID;
                    time = request.incomingPosition;
                    length = request.incomingDuration;
                    state = request.incomingValidity;
                }
                request.position(entry, time, length, state);
            }
        });
    }
}
