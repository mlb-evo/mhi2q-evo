package com.luka.carplay.playback;

import com.luka.carplay.framework.Log;
import de.esolutions.fw.util.commons.job.DispatcherBase;

/** Logical CarPlay ownership while its exact native FilePlayer client uses AC201.
 * HMIAudioService routing and physical Media focus are left intact.
 */
public final class P5092PlaybackAudio implements P5092FilePlayer.AudioOwnership {
    public static final P5092PlaybackAudio INSTANCE = new P5092PlaybackAudio();
    // Pinned P5092 AudioFocusClient.run: terminal 0, TM apps 43/48; Media app 2.
    private static final int MAIN_TERMINAL = 0, MEDIA_APP = 2;
    private static final Object LOCK = new Object();
    public interface Replay {
        void playbackReplay();
        void playbackRequestFocus();
    }
    private static final int RADIO_APP = 1;
    /** One outstanding PLAY, polled on Media. Only the stock TM dispatcher can request focus. */
    public static final class Ticket implements Runnable {
        private final Focus source;
        private final P5092FilePlayer.Permission permission;
        private volatile boolean cancelled;
        private Ticket(Focus source, P5092FilePlayer.Permission permission) {
            this.source = source; this.permission = permission;
        }
        public void cancel() { cancelled = true; }
        public boolean waiting() {
            synchronized (LOCK) { return !cancelled && focus == source && lease == null; }
        }
        public boolean granted() {
            synchronized (LOCK) {
                return !cancelled && lease == null && focus != null && focus.client == source.client
                    && focus.physical;
            }
        }
        public void run() {
            try {
                if (!permission.allowed()) { cancel(); return; }
                if (!waiting()) return;
                Log.w("PlaybackAudio", "focus_request source=Radio");
                source.callback.playbackRequestFocus();
            } catch (RuntimeException unavailable) {
                cancel();
                Log.w("PlaybackAudio", "focus_request failed");
            }
        }
    }
    public Ticket requestFromRadio(P5092FilePlayer.Permission permission) {
        if (!permission.allowed()) return null;
        final Ticket ticket;
        synchronized (LOCK) {
            if (lease != null || focus == null || focus.physical || focus.app != RADIO_APP
                    || focus.client == null || focus.dispatcher == null || focus.callback == null) return null;
            ticket = new Ticket(focus, permission);
        }
        try { ticket.source.dispatcher.execute(ticket); }
        catch (RuntimeException unavailable) { ticket.cancel(); }
        return ticket;
    }
    private static final class Focus {
        Object client;
        Replay callback;
        DispatcherBase dispatcher;
        int app;
        boolean physical, logical;
    }
    private static final class Lease {
        Object owner, client;
        P5092FilePlayer.Permission permission;
        boolean activated, revoked, routePending;
    }
    private static Focus focus;
    private static Lease lease;
    private P5092PlaybackAudio() {}

    public boolean begin(Object owner, P5092FilePlayer.Permission permission) {
        if (owner == null || permission == null || !permission.allowed()) return false;
        synchronized (LOCK) {
            // Never acquire another source's focus just by calling this player.
            if (lease != null || focus == null || !focus.physical
                    || focus.callback == null || focus.dispatcher == null || focus.client == null) return false;
            Lease value = new Lease();
            value.owner = owner; value.permission = permission; value.client = focus.client;
            lease = value;
        }
        Log.w("PlaybackAudio", "lease acquired physical=CarPlay route=201");
        return true;
    }
    public boolean current(Object owner) {
        Lease value;
        synchronized (LOCK) { value = lease; }
        if (value == null || value.owner != owner || value.revoked || !value.permission.allowed()) return false;
        synchronized (LOCK) { return lease == value && !value.revoked; }
    }
    /** Injected immediately before this exact JobSessionOpen begins activation. */
    public static void activating(Object owner) {
        Lease value;
        synchronized (LOCK) { value = lease; }
        if (value == null || value.owner != owner) return;
        try { if (!value.permission.allowed()) return; }
        catch (RuntimeException unavailable) { return; }
        synchronized (LOCK) {
            if (lease != value || value.revoked) return;
            value.activated = true;
        }
        Log.w("PlaybackAudio", "native activation authorized route=201");
    }
    /** JobAttachSession calls this only when it actually requests a different route. */
    public static void requestingRoute(Object owner, int connection) {
        if (connection != de.audi.atip.audio.AudioConnection.FILE_PLAYER_BORDBOOK) return;
        synchronized (LOCK) {
            if (lease == null || lease.owner != owner || !lease.activated || lease.revoked) return;
            lease.routePending = true;
        }
        PlaybackTrace.event(owner, "route_request", connection);
    }

    public static void routeReady(Object owner) {
        synchronized (LOCK) {
            if (lease != null && lease.owner == owner) lease.routePending = false;
        }
    }

    /** Only the first automatic TM media pause during our own AC201 handoff.
     * Physical focus, mute, calls and manual pause commands retain stock handling. */
    public static boolean internalPause(DispatcherBase dispatcher) {
        Lease candidate;
        synchronized (LOCK) {
            candidate = lease;
            if (candidate == null || !candidate.routePending || candidate.revoked
                    || focus == null || dispatcher != focus.dispatcher || !focus.logical
                    || candidate.client != focus.client) return false;
        }
        boolean permitted;
        try { permitted = candidate.permission.allowed(); }
        catch (RuntimeException unavailable) { permitted = false; }
        synchronized (LOCK) {
            if (lease != candidate || !candidate.routePending || candidate.revoked
                    || focus == null || dispatcher != focus.dispatcher || !focus.logical
                    || candidate.client != focus.client) return false;
            candidate.routePending = false;
        }
        PlaybackTrace.event(candidate.owner, "route_pause_ignored", permitted ? 1 : 0);
        return permitted;
    }

    /** A different client actually won stock session arbitration, even if
     * the physical app stayed Media and no new raw focus event is generated. */
    public static void attaching(Object owner) {
        final Focus previous;
        synchronized (LOCK) {
            if (lease == null || lease.owner == owner) return;
            lease.revoked = true;
            previous = focus;
        }
        Log.w("PlaybackAudio", "native client preemption");
        try { reconcile(previous); }
        catch (RuntimeException unavailable) { Log.w("PlaybackAudio", "preemption replay dispatch failed"); }
    }
    /** Pinned callback seam; called on the stock terminal-mode dispatcher. */
    public static boolean resolve(boolean physical, int terminal, int app, Replay callback,
                                  DispatcherBase dispatcher, Object client) {
        PlaybackTrace.event(client, "focus_app", app);
        PlaybackTrace.event(client, "focus_terminal", terminal);
        if (terminal != MAIN_TERMINAL) return physical;
        Lease value;
        synchronized (LOCK) { value = lease; }
        // Do not call another component while holding the focus lock.
        boolean permitted = false;
        try { permitted = value != null && value.permission.allowed(); }
        catch (RuntimeException unavailable) { /* Preserve the original native focus callback. */ }
        if (value != null) Log.w("PlaybackAudio", "wall_ms=" + System.currentTimeMillis() + " raw focus app=" + app + " physical=" + physical
            + " activated=" + value.activated + " revoked=" + value.revoked
            + " sameClient=" + (value.client == client) + " permitted=" + permitted);
        boolean shared;
        synchronized (LOCK) {
            shared = lease == value && value != null && !value.revoked && value.activated
                && value.client == client && permitted && app == MEDIA_APP;
            if (lease != null && (!physical && !shared || lease.client != client)) lease.revoked = true;
            Focus next = new Focus();
            next.client = client; next.callback = callback; next.dispatcher = dispatcher;
            next.app = app; next.physical = physical; next.logical = physical || shared;
            focus = next;
        }
        if (shared) Log.w("PlaybackAudio", "focus shared physical=Media logical=CarPlay route=201");
        return physical || shared;
    }
    public void end(Object owner) {
        final Focus previous;
        synchronized (LOCK) {
            if (lease == null || lease.owner != owner) return;
            lease = null;
            previous = focus;
        }
        Log.w("PlaybackAudio", "lease released; reconcile physical focus");
        reconcile(previous);
    }
    private static void reconcile(final Focus previous) {
        if (previous == null || previous.physical || !previous.logical) return;
        // Replay synchronously INSIDE this one dispatcher task. Calling the raw
        // client's asynchronous update method could put an old Media event
        // behind a newer radio/camera/user selection.
        previous.dispatcher.execute(new Runnable() {
            public void run() {
                synchronized (LOCK) { if ((lease != null && !lease.revoked) || focus != previous) return; }
                try { previous.callback.playbackReplay(); }
                catch (RuntimeException unavailable) { Log.w("PlaybackAudio", "focus replay failed"); }
            }
        });
    }
}
