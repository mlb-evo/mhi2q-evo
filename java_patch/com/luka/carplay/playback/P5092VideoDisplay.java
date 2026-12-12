package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;
import de.audi.atip.hmi.view.IDisplayManager;
import de.audi.atip.hmi.view.IDisplayListener;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;

/** P5092 main display. Calls belong to the stock Media dispatcher.
 * getCurrentContextID reports the latest request while DSI confirmation is pending;
 * successful submission here is not evidence that a decoded frame was displayed. */
public final class P5092VideoDisplay implements P5092FilePlayer.VideoOutput {
    public static final int MAIN_TERMINAL = 0;
    public static final int CARPLAY_CONTEXT = 78;
    public static final int PLAYER_ONE_CONTEXT = 25, PLAYER_TWO_CONTEXT = 26;
    public static final int HMI_DISPLAYABLE = 16, CARPLAY_DISPLAYABLE = 59;
    public static final int PLAYER_ONE_DISPLAYABLE = 43, PLAYER_TWO_DISPLAYABLE = 44;
    /** Local cleanup policy; no native ACK is inferred from elapsed time. */
    private static final long RESTORE_RETRY_MS = 500, RESTORE_ACK_TIMEOUT_MS = 2000;
    public interface Clock { long now(); }
    private final IDisplayManager display;
    private final Clock clock;
    private long restoreStarted, restoreRetry;
    private Object owner;
    private int previous = -1, requested = -1;
    private boolean restoreWarned, confirmed, restoring, restoreConfirmed;
    private Object restoreAttempt;

    public P5092VideoDisplay(IDisplayManager display) {
        this(display, new Clock() { public long now() { return System.currentTimeMillis(); } });
    }
    public P5092VideoDisplay(IDisplayManager display, Clock clock) {
        if (display == null || clock == null) throw new IllegalArgumentException("DisplayManager and clock required");
        this.display = display;
        this.clock = clock;
    }
    public static boolean validContext(int context) {
        return context == PLAYER_ONE_CONTEXT || context == PLAYER_TWO_CONTEXT;
    }
    public boolean configure(Object token, IMediaFileSessionPlayer player) {
        if (token == null || player == null || (owner != null && owner != token))
            throw new IllegalStateException("Video output owner mismatch");
        synchronized (display) { owner = token; }
        // Stock API requests extents asynchronously on a cache miss. The actor retries.
        int[] size = display.getExtends(HMI_DISPLAYABLE);
        if (size == null) return false;
        if (size.length != 2 || size[0] <= 0 || size[1] <= 0)
            throw new IllegalStateException("Invalid HMI extents");
        int width = size[0], height = size[1];
        player.setVideoScaling(0, 0, width, height);
        Log.w("PlaybackVideo", "viewport configured width=" + width + " height=" + height);
        return true;
    }
    private boolean composition(int context, int video) {
        int[] layers = display.getDisplayables(context);
        return layers != null && layers.length == 2
            && layers[0] == HMI_DISPLAYABLE && layers[1] == video;
    }
    public boolean confirmed(Object token) {
        synchronized (display) {
            return owner == token && confirmed && !restoring
                && display.getCurrentContextID(MAIN_TERMINAL) == requested;
        }
    }
    public boolean show(final Object token, final int context) {
        if (owner != token || !validContext(context)) return false;
        synchronized (display) {
            int current = display.getCurrentContextID(MAIN_TERMINAL);
            if (requested >= 0) return requested == context && current == requested;
            if (current != CARPLAY_CONTEXT || !composition(current, CARPLAY_DISPLAYABLE)
                    || !composition(context, context == PLAYER_ONE_CONTEXT
                        ? PLAYER_ONE_DISPLAYABLE : PLAYER_TWO_DISPLAYABLE)) {
                Log.w("PlaybackVideo", "context refused current=" + current + " target=" + context);
                return false;
            }
            previous = current;
            requested = context; // retain restore obligation even if switch throws after submission
            confirmed = false;
            display.switchContext(context, MAIN_TERMINAL, new IDisplayListener() {
                public void activeContext(int active, int terminal) {
                    synchronized (display) {
                        if (owner == token && requested == context && !restoring
                                && active == context && terminal == MAIN_TERMINAL) {
                            if (!confirmed) Log.w("PlaybackVideo", "context confirmed=" + context);
                            confirmed = true;
                        }
                    }
                }
            });
            boolean accepted = display.getCurrentContextID(MAIN_TERMINAL) == context;
            Log.w("PlaybackVideo", "context requested=" + context + " admitted=" + accepted);
            return accepted;
        }
    }
    public boolean release(final Object token) {
        synchronized (display) {
            if (owner != token) return true;
            try {
                int current = display.getCurrentContextID(MAIN_TERMINAL);
                long now = clock.now();
                boolean expired = restoring && (now < restoreStarted
                    || now - restoreStarted >= RESTORE_ACK_TIMEOUT_MS);
                if (requested >= 0 && (current == requested
                        || (restoring && current == previous && !restoreConfirmed
                            && !expired && now >= restoreRetry))) {
                    if (!restoring) {
                        restoring = true; restoreConfirmed = false;
                        restoreStarted = now;
                        restoreAttempt = new Object();
                    }
                    restoreRetry = now + RESTORE_RETRY_MS;
                    final Object attempt = restoreAttempt;
                    final int restoreContext = previous;
                    display.switchContext(restoreContext, MAIN_TERMINAL, new IDisplayListener() {
                        public void activeContext(int active, int terminal) {
                            synchronized (display) {
                                if (owner == token && restoreAttempt == attempt && restoring
                                        && active == restoreContext && terminal == MAIN_TERMINAL) restoreConfirmed = true;
                            }
                        }
                    });
                    current = display.getCurrentContextID(MAIN_TERMINAL);
                    if (current == requested)
                        throw new IllegalStateException("Video context restore not admitted");
                }
                if (restoring && current == previous && !restoreConfirmed) {
                    if (!expired) return false;
                    // Stock may replace the terminal's single listener, or skip a
                    // callback when this context was already confirmed. Its newer
                    // CarPlay request is preserved. Native close is independent;
                    // retire only our bookkeeping, never claim display confirmation.
                    Log.w("PlaybackVideo", "restore ACK unavailable; retained context=" + previous);
                }
                // A camera/stock context that preempted us keeps its newer request.
                if (restoring && restoreConfirmed) Log.w("PlaybackVideo", "context restored=" + previous);
                owner = null; previous = requested = -1; restoreAttempt = null;
                restoreStarted = restoreRetry = 0;
                restoreWarned = confirmed = restoring = restoreConfirmed = false;
                return true;
            } catch (RuntimeException failure) {
                if (!restoreWarned) Log.w("PlaybackVideo", "context restore pending", failure);
                restoreWarned = true;
                throw failure;
            }
        }
    }
}
