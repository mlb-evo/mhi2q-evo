package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;

/** Fixed-label diagnostics only. Never stringify a stock job or its URL. */
public final class PlaybackTrace {
    private static long sequence;
    private PlaybackTrace() {}
    public static void event(Object owner, String event, int value) {
        long serial;
        synchronized (PlaybackTrace.class) { serial = ++sequence; }
        Log.w("PlaybackTrace", "seq=" + serial + " wall_ms=" + System.currentTimeMillis()
            + " event=" + event + " object=" + System.identityHashCode(owner) + " value=" + value);
    }
}
