import com.luka.carplay.playback.*;
import com.luka.carplay.bus.CarplayBus;
import de.audi.atip.interapp.media.IMediaPlayerSession;

/** Deterministic owner/clock; real endpoint, adapter and display coordinator. */
public final class PlaybackEndpointTest {
    static final class Peer implements PlaybackEndpoint.Peer {
        int errors, health, replies, status;
        boolean call;
        public boolean callActive() { return call; }
        public int generation() { return 1; }
        public boolean reply(int generation, byte[] frame) {
            if (PlaybackWire.get64(frame, PlaybackWire.SERIAL) == 0) health++;
            else { replies++; status = PlaybackWire.get32(frame, PlaybackWire.STATUS); }
            return true;
        }
        public boolean event(int generation, byte[] frame) {
            if (PlaybackWire.get32(frame, PlaybackWire.OPCODE) == PlaybackWire.EVENT_ERROR) errors++;
            return true;
        }
    }
    static final class Clock implements PlaybackEndpoint.Clock {
        long time = 1;
        public long now() { return time; }
    }
    final P5092VideoDisplayTest nativeIO = new P5092VideoDisplayTest();
    final NativeEntrySourceTest.Queue owner = new NativeEntrySourceTest.Queue();
    final Peer peer = new Peer();
    final Clock clock = new Clock();
    final PlaybackEndpoint endpoint;
    PlaybackEndpointTest() { this(false); }
    PlaybackEndpointTest(boolean stock) {
        endpoint = new PlaybackEndpoint(nativeIO, owner, nativeIO, nativeIO.output,
            stock ? (P5092FilePlayer.AudioOwnership)P5092PlaybackAudio.INSTANCE : nativeIO.audio, peer, clock);
    }
    long serial;

    void send(int opcode, String url) throws Exception {
        byte[] text = url == null ? new byte[0] : url.getBytes("US-ASCII");
        byte[] frame = new byte[PlaybackWire.REQUEST_BYTES + text.length];
        PlaybackWire.put64(frame, PlaybackWire.SCOPE, 1);
        PlaybackWire.put64(frame, PlaybackWire.SERIAL, opcode == PlaybackWire.PERMISSION ? 0 : ++serial);
        PlaybackWire.put32(frame, PlaybackWire.OPCODE, opcode);
        PlaybackWire.put32(frame, PlaybackWire.VALUE,
            opcode == PlaybackWire.OPEN || opcode == PlaybackWire.PERMISSION ? 1 : 0);
        System.arraycopy(text, 0, frame, PlaybackWire.TEXT, text.length);
        endpoint.onFrame(CarplayBus.EVT_PLAYBACK, CarplayBus.FLAG_BINARY, frame, frame.length, 1);
        owner.drain();
        if (opcode != PlaybackWire.PERMISSION) check(peer.status == PlaybackWire.OK, "command refused");
    }
    void tick(long time) throws Exception {
        clock.time = time;
        send(PlaybackWire.PERMISSION, null);
    }
    void open() throws Exception {
        send(PlaybackWire.OPEN, null);
        send(PlaybackWire.PREPARE, P5092VideoDisplayTest.URL);
        send(PlaybackWire.PLAY, null);
        nativeIO.client.updateVideoContext(25);
        nativeIO.client.onActive(nativeIO.player);
    }
    static void check(boolean value, String message) { if (!value) throw new AssertionError(message); }
    void seekFirst() throws Exception {
        send(PlaybackWire.OPEN, null);
        send(PlaybackWire.PREPARE, P5092VideoDisplayTest.URL);
        send(PlaybackWire.SEEK, null);
        check(peer.replies == 3 && nativeIO.client == null, "early seek blocked PLAY or opened player");
        send(PlaybackWire.PLAY, null);
        check(peer.replies == 4 && nativeIO.client != null, "early seek lost prepared item");
        send(PlaybackWire.STOP, null);
        nativeIO.closeNative();
    }
    void pausedLoad() throws Exception {
        open();
        send(PlaybackWire.PAUSE, null);
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PAUSED);
        nativeIO.bind();
        for (int time = 100; time <= 10000; time += 100) tick(time);
        check(peer.errors == 0 && peer.health == 0 && endpoint.allowed() && nativeIO.closes == 0,
            "paused load expired PLAY deadline");
        check(nativeIO.current == 78, "paused load took video context");
        send(PlaybackWire.PLAY, null);
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PLAYING);
        tick(10100);
        check(nativeIO.current == 25 && peer.health == 0 && peer.errors == 0, "resume failed to present actor's session");
        send(PlaybackWire.STOP, null);
        nativeIO.closeNative(); tick(10200);
        check(peer.health == 0 && peer.errors == 0, "pause/resume cleanup failed");
    }
    void resumedDeadline() throws Exception {
        open(); send(PlaybackWire.PAUSE, null);
        for (int time = 100; time <= 6000; time += 100) tick(time);
        send(PlaybackWire.PLAY, null);
        for (int time = 6100; time <= 11400; time += 100) tick(time);
        check(peer.health == 0, "resume retained old PLAY deadline");
        tick(11500);
        check(peer.health == 1 && peer.errors == 1 && nativeIO.closes == 1,
            "resume without binding/display lost fresh deadline");
    }
    void borrowedRoute() throws Exception {
        final boolean[] started = new boolean[1];
        P5092PlaybackAudio.Replay callback = new P5092PlaybackAudio.Replay() {
            public boolean playbackMediaStarted() { return started[0]; }
            public void playbackReplay() { throw new AssertionError("unexpected replay"); }
            public void playbackRequestFocus() { throw new AssertionError("unexpected request"); }
        };
        P5092PlaybackAudio.resolve(true, 0, 48, callback, owner, new Object());
        send(PlaybackWire.OPEN, null);
        send(PlaybackWire.PREPARE, P5092VideoDisplayTest.URL);
        send(PlaybackWire.PLAY, null);
        check(nativeIO.client.getAudioConnection() == 162, "wrong CarPlay audio connection");
        P5092PlaybackAudio.activating(nativeIO.client);
        nativeIO.client.updateVideoContext(25);
        nativeIO.client.onActive(nativeIO.player);
        tick(100);
        check(nativeIO.plays == 0, "started without AC162");
        started[0] = true; tick(200);
        check(nativeIO.plays == 1, "did not start on AC162");
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PLAYING);
        nativeIO.bind(); tick(300);
        started[0] = false; tick(400); tick(500);
        check(nativeIO.pauses == 1, "missing or repeated pause on route loss");
        started[0] = true; tick(550);
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PAUSED);
        tick(600); tick(700);
        check(nativeIO.resumes == 1, "missing or repeated resume");
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PLAYING);
        send(PlaybackWire.PAUSE, null);
        nativeIO.client.updateState(IMediaPlayerSession.STATE_PAUSED);
        started[0] = false; tick(800); started[0] = true; tick(900);
        check(nativeIO.resumes == 1, "route overrode user pause");
        peer.call = true; tick(1000);
        check(nativeIO.closes == 1, "call did not close player");
        nativeIO.closeNative();
    }
    void radio(boolean call) throws Exception {
        NativeEntrySourceTest.Queue tm = new NativeEntrySourceTest.Queue();
        final int[] requests = new int[1];
        Object provider = new Object();
        P5092PlaybackAudio.Replay callback = new P5092PlaybackAudio.Replay() {
            public boolean playbackMediaStarted() { return true; }
            public void playbackReplay() { throw new AssertionError("unexpected replay"); }
            public void playbackRequestFocus() { requests[0]++; }
        };
        P5092PlaybackAudio.resolve(false, 0, 1, callback, tm, provider);
        send(PlaybackWire.OPEN, null);
        send(PlaybackWire.PREPARE, P5092VideoDisplayTest.URL);
        send(PlaybackWire.PLAY, null);
        check(peer.replies == 2 && nativeIO.client == null, "PLAY acknowledged before focus");
        peer.call = call;
        tm.drain();
        if (call) {
            tick(100);
            check(requests[0] == 0 && peer.status == PlaybackWire.FORBIDDEN, "call did not cancel PLAY");
        } else {
            for (int time = 100; time <= 5600; time += 100) { tick(time); tm.drain(); }
            check(requests[0] == 1 && peer.status == PlaybackWire.UNAVAILABLE, "focus timeout/retry");
        }
        peer.call = false;
        P5092PlaybackAudio.resolve(true, 0, 48, callback, tm, provider);
        tick(5700);
        check(nativeIO.client == null && peer.replies == 3, "late focus resurrected PLAY");
    }
    public static void main(String[] args) throws Exception {
        new PlaybackEndpointTest(true).borrowedRoute();
        new PlaybackEndpointTest(true).radio(true);
        new PlaybackEndpointTest(true).radio(false);
        new PlaybackEndpointTest().seekFirst();
        new PlaybackEndpointTest().pausedLoad();
        new PlaybackEndpointTest().resumedDeadline();
        System.out.println("Playback endpoint: pause during load, resumed presentation and fresh failure deadline PASS");
    }
}
