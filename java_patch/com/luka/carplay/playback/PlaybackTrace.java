package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;
import de.audi.app.media.content.media.fileplayer.content.IFilePlayer;
import de.audi.app.media.content.media.fileplayer.content.IFilePlayerState;

/** Fixed-label diagnostics only. Never stringify a stock job or its URL. */
public final class PlaybackTrace {
    private static long sequence;
    private static final int URL_PLAYER_STOPPED = 3;
    private PlaybackTrace() {}
    /** Format hints only. Do not copy the path, query, credentials or host into logs. */
    public static void source(Object owner, String url) {
        int end = url.length();
        int query = url.indexOf('?'), fragment = url.indexOf('#');
        if (query >= 0) end = query;
        if (fragment >= 0 && fragment < end) end = fragment;
        event(owner, "url_https", url.startsWith("https://") ? 1 : 0);
        event(owner, "url_ipv6_literal", url.startsWith("http://[") || url.startsWith("https://[") ? 1 : 0);
        event(owner, "url_hls_suffix", url.regionMatches(true, end - 5, ".m3u8", 0, 5) ? 1 : 0);
    }
    public static void urlPhase(Object job, IFilePlayer player, int phase) {
        event(job, "url_phase", phase);
        if (phase == URL_PLAYER_STOPPED) {
            IFilePlayerState state = player.getState();
            event(job, "mode_current", state.getPlaybackMode());
            event(job, "mode_normal", state.getNormalPlayMode());
            event(job, "mode_repeat", state.getRepeatPlayMode());
        }
    }
    public static void event(Object owner, String event, int value) {
        long serial;
        synchronized (PlaybackTrace.class) { serial = ++sequence; }
        Log.w("PlaybackTrace", "seq=" + serial + " wall_ms=" + System.currentTimeMillis()
            + " event=" + event + " object=" + System.identityHashCode(owner) + " value=" + value);
    }
}
