package com.luka.carplay.playback;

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
    public static final long FENCE_MASK = 0xffffffff00000000L;
    private static final long NONCE_MASK = 0xffffffffL;
    private static final int FENCE_HEX_LENGTH = 16;
    private static final int VALIDITY_VALID = 1;
    private static final int VALIDITY_INITIAL = 0x81;
    private static final int VALIDITY_INVALID = 2;
    private static final long LOOKUP_TIMEOUT_MS = 5000;
    private static final int MAX_OWNERS = 2;
    private static final int MAX_PENDING_LOOKUPS = 16;
    private static final Request[] owners = new Request[MAX_OWNERS];
    private static final Request[] lookups = new Request[MAX_PENDING_LOOKUPS];
    private static long nonce;

    /** Implemented on the pinned stock SessionPlayer by the build-time patch. */
    public interface Handle {
        Object carplayController();
        DSIMediaPlayer carplayTarget();
        DispatcherBase carplayDispatcher();
        boolean carplayActive();
    }

    /** Implemented on the pinned physical DSI controller by the same patch. */
    public interface Target {
        DSIMediaPlayer carplayTarget();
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
        boolean active = true, submitted, lookupPending, bound;
        volatile boolean ingressFailed;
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

        boolean current() {
            if (!active) return false;
            if (ingressFailed || !handle.carplayActive() || handle.carplayController() != controller
                    || handle.carplayTarget() != target) {
                retire(true);
                return false;
            }
            return true;
        }

        void retire(boolean notify) {
            synchronized (owners) {
                if (!active) return;
                active = false;
                for (int i = 0; i < owners.length; i++)
                    if (owners[i] == this) owners[i] = null;
            }
            if (notify) listener.failed();
        }

        void response(long id, String value) {
            if (!current()) return;
            try {
                if (!submitted) {
                    if (id != challenge) return;
                    if (value == null || value.length() != FENCE_HEX_LENGTH) {
                        retire(true);
                        return;
                    }
                    long counter = 0;
                    for (int i = 0; i < value.length(); i++) {
                        char c = value.charAt(i);
                        int digit = c >= '0' && c <= '9' ? c - '0'
                            : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                        if (digit < 0) { retire(true); return; }
                        counter = (counter << 4) | digit;
                    }
                    // Fail closed at namespace exhaustion, never wrap a fence.
                    if (counter < 0 || counter >= FENCE_TAG) { retire(true); return; }
                    fence = counter;
                    if (!listener.mayPlay()) { retire(true); return; }
                    submitted = true;
                    player.play(url, false);
                } else if (lookupPending && id == entry) {
                    if (!url.equals(value)) { retire(true); return; }
                    lookupPending = false;
                    bound = true;
                    listener.bound(url, entry, target);
                    if (active) listener.position(entry, positionMs, durationMs);
                }
            } catch (RuntimeException failure) {
                retire(true);
                throw failure;
            }
        }

        void position(long id, int position, int duration, int validity) {
            if (!current() || !submitted) return;
            if (validity != VALIDITY_VALID && validity != VALIDITY_INITIAL) {
                retire(true);
                return;
            }
            if (id <= fence || id >= FENCE_TAG) return;
            if ((bound || lookupPending) && id != entry) {
                retire(true);
                return;
            }
            positionMs = position;
            durationMs = duration;
            if (bound) {
                listener.position(id, position, duration);
            } else if (!lookupPending) {
                entry = id;
                lookupPending = true;
                boolean reserved = false;
                synchronized (owners) {
                    int slot = -1;
                    for (int i = 0; i < lookups.length; i++)
                        if (lookups[i] == null) { slot = i; break; }
                    // Retain original ownership even if canceled before the reply.
                    if (slot >= 0) { lookups[slot] = this; reserved = true; }
                }
                if (!reserved) { retire(true); return; }
                try { target.requestFullyQualifiedName(id); }
                catch (RuntimeException failure) { retire(true); throw failure; }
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
            request.dispatcher.execute(new Runnable() {
                public void run() {
                    if (request.current() && !request.bound) request.retire(true);
                }
            }, LOOKUP_TIMEOUT_MS);
            request.target.requestFullyQualifiedName(request.challenge);
        } catch (RuntimeException failure) {
            request.retire(true);
            throw failure;
        }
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
            ending.retire(false);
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
        boolean fence = (id & FENCE_MASK) == FENCE_TAG;
        Request found = null;
        synchronized (owners) {
            if (fence) {
                for (int i = 0; i < owners.length; i++)
                    if (owners[i] != null && owners[i].controller == controller
                            && owners[i].challenge == id) found = owners[i];
            } else {
                for (int i = 0; i < lookups.length; i++)
                    if (lookups[i] != null && lookups[i].controller == controller
                            && lookups[i].entry == id) {
                        found = lookups[i];
                        lookups[i] = null;
                        break;
                    }
            }
        }
        if (found == null) return fence;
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
