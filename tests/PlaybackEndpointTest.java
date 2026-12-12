import com.luka.carplay.playback.*;
import com.luka.carplay.bus.CarplayBus;
import de.audi.atip.interapp.media.IMediaPlayerSession;

/** Deterministic owner/clock; real endpoint, adapter and display coordinator. */
public final class PlaybackEndpointTest {
    static final class Peer implements PlaybackEndpoint.Peer {
        int errors, health, replies, status;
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
    final PlaybackEndpoint endpoint = new PlaybackEndpoint(nativeIO, owner, nativeIO,
        nativeIO.output, nativeIO.audio, peer, clock);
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
    public static void main(String[] args) throws Exception {
        new PlaybackEndpointTest().pausedLoad();
        new PlaybackEndpointTest().resumedDeadline();
        System.out.println("Playback endpoint: pause during load, resumed presentation and fresh failure deadline PASS");
    }
}
