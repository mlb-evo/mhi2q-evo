package com.luka.carplay.playback;

import com.luka.carplay.bus.CarplayBus;
import com.luka.carplay.framework.Log;
import de.audi.atip.audio.AudioConnection;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.esolutions.fw.util.commons.job.DispatcherBase;

/** Bounded actor. All FilePlayer operations execute on its stock Media dispatcher. */
public final class PlaybackEndpoint implements CarplayBus.ScopedListener, P5092FilePlayer.Permission {
    public interface Peer {
        int generation();
        boolean callActive();
        boolean reply(int generation, byte[] payload);
        boolean event(int generation, byte[] payload);
    }
    public interface Clock { long now(); }
    private static final int QUEUE_LIMIT = 16;
    private static final int CLOSE_TIMEOUT_MS = 5500;
    private final Object lock = new Object();
    private final DispatcherBase dispatcher;
    private final Peer peer;
    private final Clock clock;
    private final P5092FilePlayer player;
    private final P5092FilePlayer.AudioOwnership audio;
    private P5092PlaybackAudio.Ticket ticket;
    private void cancelFocus() {
        if (ticket != null) { ticket.cancel(); ticket = null; }
    }
    private final Request[] queue = new Request[QUEUE_LIMIT];
    private int count, generation = -1, playerGeneration = -1;
    private long scope, playerScope, heartbeat, lastSerial, playDeadline;
    private boolean permitted, queued, closing;
    private volatile boolean closed;
    private Request pending;
    private long pendingDeadline, itemSerial;
    private int reportedState;

    private static final class Request {
        int generation, opcode, value;
        long scope, serial;
        String url;
    }

    public PlaybackEndpoint(IMediaFilePlayerService service, DispatcherBase dispatcher,
                            P5092FilePlayer.EntrySource entries, P5092FilePlayer.VideoOutput output, P5092FilePlayer.AudioOwnership audio, Peer peer, Clock clock) {
        this.audio = audio;
        this.dispatcher = dispatcher; this.peer = peer; this.clock = clock;
        player = new P5092FilePlayer(service, this, entries, output, audio,
            AudioConnection.FILE_PLAYER_BORDBOOK, IMediaFilePlayerSession.TYPE_BOARDBOOK);
    }
    public boolean isClosed() { return closed; }
    public boolean isClosing() { synchronized (lock) { return closing; } }
    public boolean allowed() {
        if (peer.callActive()) return false;
        synchronized (lock) {
            long now = clock.now();
            return !closing && permitted && scope != 0 && playerScope == scope
                && playerGeneration == generation
                && peer.generation() == generation && now >= heartbeat
                && now - heartbeat < PlaybackWire.LEASE_MS;
        }
    }
    public void close() {
        synchronized (lock) { closing = true; permitted = false; }
        pulse();
    }
    public void onFrame(int type, int flags, byte[] data, int length) {
        // A playback frame without its socket generation has no authority.
    }
    public void onFrame(int type, int flags, byte[] data, int length, int connection) {
        if (type != CarplayBus.EVT_PLAYBACK || flags != CarplayBus.FLAG_BINARY || data == null
                || length < PlaybackWire.REQUEST_BYTES || length > PlaybackWire.REQUEST_BYTES + PlaybackWire.URL_LIMIT
                || length != data.length || connection != peer.generation()) return;
        Request request = new Request();
        request.generation = connection;
        request.scope = PlaybackWire.get64(data, PlaybackWire.SCOPE);
        request.serial = PlaybackWire.get64(data, PlaybackWire.SERIAL);
        request.opcode = PlaybackWire.get32(data, PlaybackWire.OPCODE);
        request.value = PlaybackWire.get32(data, PlaybackWire.VALUE);
        if (request.scope == 0) return;
        boolean valid = request.opcode >= PlaybackWire.OPEN && request.opcode <= PlaybackWire.REQUEST_UI
            && request.value >= 0;
        if (request.opcode == PlaybackWire.PREPARE) {
            try {
                for (int i = PlaybackWire.TEXT; i < length; i++)
                    if (data[i] <= 0x20 || data[i] >= 0x7f) valid = false;
                request.url = new String(data, PlaybackWire.TEXT, length - PlaybackWire.TEXT, "US-ASCII");
                valid &= (request.url.startsWith("http://") && request.url.length() > 7)
                    || (request.url.startsWith("https://") && request.url.length() > 8);
            } catch (Exception failure) { valid = false; }
        } else valid &= length == PlaybackWire.REQUEST_BYTES;
        if (request.opcode == PlaybackWire.OPEN || request.opcode == PlaybackWire.PERMISSION)
            valid &= request.value <= 1;
        else if (request.opcode != PlaybackWire.SEEK && request.opcode != PlaybackWire.PREPARE)
            valid &= request.value == 0;
        if (!valid) { answer(request, PlaybackWire.INVALID); return; }
        if (request.serial == 0 && request.opcode != PlaybackWire.PERMISSION && request.opcode != PlaybackWire.END) return;
        synchronized (lock) {
            if (closing) return;
            if (request.opcode == PlaybackWire.OPEN) {
                // Revoke old queued commands and native callbacks before owner dispatch.
                if (scope != request.scope || generation != connection) {
                    for (int i = 0; i < count; i++) queue[i] = null;
                    count = 0;
                }
                scope = request.scope; generation = connection;
                permitted = request.value == 1; heartbeat = clock.now();
            } else if (scope != request.scope || generation != connection) return;
            if (request.opcode == PlaybackWire.PERMISSION) {
                if (request.serial != 0) { answer(request, PlaybackWire.INVALID); return; }
                permitted = request.value == 1; heartbeat = clock.now();
                pulse(); return;
            }
            if (request.serial == 0 && request.opcode != PlaybackWire.END) return;
            if (count == QUEUE_LIMIT) {
                permitted = false;
                answer(request, PlaybackWire.UNAVAILABLE);
                closing = true;
            } else queue[count++] = request;
        }
        pulse();
    }
    private void answer(Request request, int status) {
        if (request.serial != 0 && request.generation == peer.generation()) {
            byte[] frame = PlaybackWire.reply(request.scope, request.serial, status);
            if (request.opcode == PlaybackWire.INFO && status == PlaybackWire.OK) {
                P5092FilePlayer.State state = player.state();
                int flags = (state.ready ? PlaybackWire.STATE_READY : 0)
                    | (state.playing ? PlaybackWire.STATE_PLAYING : 0)
                    | (state.positionKnown ? PlaybackWire.STATE_POSITION : 0)
                    | (state.durationKnown ? PlaybackWire.STATE_DURATION : 0);
                PlaybackWire.put32(frame, PlaybackWire.STATE, flags);
                PlaybackWire.put32(frame, PlaybackWire.POSITION, state.positionMs);
                PlaybackWire.put32(frame, PlaybackWire.DURATION, state.durationMs);
            }
            peer.reply(request.generation, frame);
        }
    }
    private boolean current(Request request) {
        synchronized (lock) {
            return !closing && request.scope == scope && request.generation == generation
                && request.generation == peer.generation();
        }
    }
    public void pulse() {
        synchronized (lock) {
            if (closed || queued) return;
            queued = true;
        }
        try {
            dispatcher.execute(new Runnable() { public void run() { step(); } });
        } catch (RuntimeException failure) {
            synchronized (lock) { queued = false; permitted = false; closing = true; }
        }
    }
    private void notifyItem(int kind) {
        synchronized (lock) {
            if (itemSerial != 0 && playerScope == scope && playerGeneration == generation
                    && generation == peer.generation())
                peer.event(generation, PlaybackWire.reply(scope, itemSerial, kind));
        }
    }
    private void observeItem() {
        if (itemSerial == 0) return;
        if (allowed() && player.hasFailed()) {
            Log.w("Playback", "native item failed serial=" + itemSerial);
            notifyItem(PlaybackWire.EVENT_ERROR);
            itemSerial = 0; playDeadline = 0;
            return;
        }
        P5092FilePlayer.State state = player.state();
        int next = state.playing && player.isVideoContextConfirmed() ? PlaybackWire.EVENT_PLAYING
            : state.paused || (!state.ready && reportedState == PlaybackWire.EVENT_PLAYING)
                ? PlaybackWire.EVENT_PAUSED : 0;
        if (next != 0 && next != reportedState) { notifyItem(next); reportedState = next; }
    }
    private void failedScope(boolean report) {
        if (report) Log.w("Playback", "native/session/display scope failed item=" + itemSerial);
        if (report && allowed()) notifyItem(PlaybackWire.EVENT_ERROR);
        itemSerial = 0; reportedState = 0;
        synchronized (lock) {
            permitted = false;
            if (scope != 0) peer.reply(generation, PlaybackWire.reply(scope, 0, PlaybackWire.UNAVAILABLE));
            scope = 0;
            for (int i = 0; i < count; i++) queue[i] = null;
            count = 0;
        }
        cancelFocus(); pending = null; playDeadline = 0;
        try { player.stop(); } catch (RuntimeException retryOnOwnerTick) { }
    }
    private void step() {
        try {
            long now = clock.now();
            boolean lost;
            synchronized (lock) {
                lost = closing || (scope != 0 && (peer.generation() != generation
                    || now < heartbeat || now - heartbeat >= PlaybackWire.LEASE_MS));
            }
            if (lost) {
                failedScope(false);
                synchronized (lock) { if (closing && player.isClosed()) closed = true; }
                return;
            }
            if (!allowed()) playDeadline = 0;
            player.refresh();
            observeItem();
            if (playDeadline != 0 && (now >= playDeadline || now < playDeadline - CLOSE_TIMEOUT_MS)) {
                if (!player.isBound() || !player.isVideoContextConfirmed()) {
                    Log.w("Playback", "presentation timeout bound=" + player.isBound()
                        + " displayConfirmed=" + player.isVideoContextConfirmed());
                    failedScope(true); return;
                }
                playDeadline = 0;
            }
            if (pending != null && !current(pending)) { cancelFocus(); player.stop(); pending = null; }
            if (pending == null) {
                synchronized (lock) {
                    if (count != 0) {
                        pending = queue[0];
                        System.arraycopy(queue, 1, queue, 0, --count);
                        queue[count] = null;
                        pendingDeadline = now + CLOSE_TIMEOUT_MS;
                    }
                }
            }
            if (pending == null || !current(pending)) return;
            Request request = pending;
            if (request.opcode == PlaybackWire.OPEN
                    && (request.scope != playerScope || request.generation != playerGeneration))
                lastSerial = 0;
            if (request.serial != 0 && lastSerial != 0
                    && (request.serial ^ Long.MIN_VALUE) <= (lastSerial ^ Long.MIN_VALUE)) {
                answer(request, PlaybackWire.INVALID); pending = null; return;
            }
            int status = PlaybackWire.OK;
            if (request.opcode == PlaybackWire.OPEN || request.opcode == PlaybackWire.PREPARE
                    || request.opcode == PlaybackWire.STOP || request.opcode == PlaybackWire.END) {
                itemSerial = 0; reportedState = 0;
                player.stop();
                playDeadline = 0;
                if (!player.isClosed()) {
                    if (now >= pendingDeadline) {
                        Log.w("Playback", "close timeout opcode=" + request.opcode + " serial=" + request.serial);
                        answer(request, PlaybackWire.UNAVAILABLE); failedScope(true);
                    }
                    return;
                }
                synchronized (lock) { playerScope = request.scope; playerGeneration = request.generation; }
                if (request.opcode == PlaybackWire.PREPARE && !player.prepare(request.url, request.value))
                    status = PlaybackWire.UNAVAILABLE;
                if (request.opcode == PlaybackWire.END) {
                    synchronized (lock) { permitted = false; scope = 0; }
                }
            } else if (request.opcode == PlaybackWire.PLAY || request.opcode == PlaybackWire.PAUSE) {
                boolean play = request.opcode == PlaybackWire.PLAY;
                if (play && ticket == null && audio == P5092PlaybackAudio.INSTANCE && player.canOpen()) {
                    final long deadline = pendingDeadline;
                    final Request command = request;
                    ticket = P5092PlaybackAudio.INSTANCE.requestFromRadio(new P5092FilePlayer.Permission() {
                        public boolean allowed() {
                            return clock.now() < deadline && current(command) && PlaybackEndpoint.this.allowed();
                        }
                    });
                }
                if (ticket != null) {
                    if (allowed() && now < pendingDeadline && ticket.waiting()) return;
                    boolean granted = now < pendingDeadline && allowed() && ticket.granted();
                    cancelFocus();
                    Log.w("PlaybackAudio", "focus_complete granted=" + granted + " timeout=" + (now >= pendingDeadline));
                    if (!granted) status = PlaybackWire.UNAVAILABLE;
                }
                if (status != PlaybackWire.OK || !player.setPlaying(play))
                    status = allowed() ? PlaybackWire.UNAVAILABLE : PlaybackWire.FORBIDDEN;
                else playDeadline = play ? now + CLOSE_TIMEOUT_MS : 0;
            } else if (request.opcode == PlaybackWire.REQUEST_UI) {
                if (!player.requestUI()) status = allowed() ? PlaybackWire.UNAVAILABLE : PlaybackWire.FORBIDDEN;
                else if (!player.isVideoContextConfirmed()) playDeadline = now + CLOSE_TIMEOUT_MS;
            } else if (request.opcode == PlaybackWire.SEEK) {
                // iOS sends SEEK directly after PLAY. Keep its RPC pending until the exact
                // native entry is seekable. Never acknowledge a predicted position.
                if (allowed() && player.starting() && now < pendingDeadline) return;
                if (itemSerial != 0 && player.seekPrepared(request.value)) {
                    Log.w("Playback", "seek_prepared item=" + itemSerial);
                } else if (!player.seekToMillis(request.value))
                    status = allowed() ? PlaybackWire.UNAVAILABLE : PlaybackWire.FORBIDDEN;
            }
            lastSerial = request.serial;
            answer(request, status);
            if (request.opcode == PlaybackWire.PREPARE && status == PlaybackWire.OK) {
                itemSerial = request.serial; reportedState = 0;
            }
            pending = null;
        } catch (RuntimeException failure) {
            Log.w("Playback", "owner exception class=" + failure.getClass().getName()
                + " opcode=" + (pending == null ? 0 : pending.opcode));
            if (pending != null) answer(pending, PlaybackWire.UNAVAILABLE);
            failedScope(true);
        } finally {
            synchronized (lock) { queued = false; }
        }
    }
}
