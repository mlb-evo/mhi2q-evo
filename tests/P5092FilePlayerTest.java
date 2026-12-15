import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.atip.audio.AudioConnection;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;
import de.audi.atip.interapp.media.IMediaPlayerSession;
import org.dsi.ifc.media.DSIMediaPlayer;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

public final class P5092FilePlayerTest
        implements IMediaFilePlayerService, P5092FilePlayer.Permission,
                   P5092FilePlayer.EntrySource, InvocationHandler {
    private static final String URL = "http://example.invalid/fixture.mp4";
    private final StringBuffer calls = new StringBuffer();
    private final P5092FilePlayer adapter = new P5092FilePlayer(
        this, this, this, new TestVideoOutput(), new TestVideoOutput(), AudioConnection.FILE_PLAYER_BORDBOOK, IMediaFilePlayerSession.TYPE_BOARDBOOK);
    private final IMediaFileSessionPlayer player = (IMediaFileSessionPlayer) Proxy.newProxyInstance(
        IMediaFileSessionPlayer.class.getClassLoader(), new Class[] {IMediaFileSessionPlayer.class},
        this);
    private IMediaFilePlayerSession opened;
    private P5092FilePlayer.EntryListener entry;
    private final DSIMediaPlayer nativePlayer = (DSIMediaPlayer) Proxy.newProxyInstance(
        DSIMediaPlayer.class.getClassLoader(), new Class[] {DSIMediaPlayer.class}, this);
    private String expectedUrl = URL;
    private int cancellations;
    private boolean permitted = true;
    private boolean closeFails, playFails, cancelFails, seekFails;

    public boolean allowed() { return permitted; }

    public void play(IMediaFileSessionPlayer player, String url, P5092FilePlayer.EntryListener listener) {
        entry = listener;
        player.play(url, false);
    }

    public boolean refresh(P5092FilePlayer.EntryListener listener) { return true; }

    public void cancel(P5092FilePlayer.EntryListener listener) {
        check(listener == entry, "cancelled another entry observation");
        cancellations++;
        if (cancelFails) throw new IllegalStateException("fixture rejected cancellation");
    }

    public boolean isCurrent(P5092FilePlayer.EntryListener listener) {
        return listener == entry;
    }

    public void open(IMediaFilePlayerSession session) {
        check(session.getAudioConnection() == AudioConnection.FILE_PLAYER_BORDBOOK,
              "requested the wrong fixture audio connection");
        opened = session;
        calls.append("open ");
    }

    public void close(IMediaFilePlayerSession session) {
        check(session == opened, "closed a different session");
        calls.append("close ");
        if (closeFails) throw new IllegalStateException("fixture rejected close submission");
    }

    public Object invoke(Object proxy, Method method, Object[] args) {
        if ("play".equals(method.getName())) {
            check(expectedUrl.equals(args[0]) && Boolean.FALSE.equals(args[1]), "unexpected play arguments");
        }
        if ("setEntry".equals(method.getName())) {
            calls.append("entry=").append(args[0]).append(" ms=").append(args[1]).append(' ');
            if (seekFails) throw new IllegalStateException("fixture rejected seek submission");
            return null;
        }
        calls.append(method.getName()).append(' ');
        if (playFails && "play".equals(method.getName())) {
            throw new IllegalStateException("fixture rejected play submission");
        }
        return null;
    }

    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private void expect(String expected) {
        check(expected.equals(calls.toString()), "expected " + expected + "but saw " + calls);
        calls.setLength(0);
    }

    private void run() {
        permitted = false;
        check(adapter.prepare(URL) && !adapter.setPlaying(true), "opened without permission");
        expect("");
        permitted = true;
        check(!adapter.setPlaying(true), "reused a URL after revoked permission");
        check(adapter.prepare(URL), "initial URL rejected");
        expect("");
        check(adapter.setPlaying(true), "play rejected");
        expect("open ");
        check(adapter.setPlaying(false), "pause while opening rejected");
        opened.onActive(player);
        expect("");
        check(adapter.setPlaying(true), "start after onActive rejected");
        expect("play ");
        check(adapter.setPlaying(false), "pause rejected");
        check(adapter.setPlaying(true), "resume rejected");
        expect("pause resume ");

        IMediaFilePlayerSession old = opened;
        permitted = false;
        adapter.permissionChanged();
        old.onActive(player);
        adapter.stop();
        expect("close ");
        check(!adapter.prepare(URL), "accepted another URL before close completed");
        old.onClose();

        permitted = true;
        check(adapter.prepare(URL) && adapter.setPlaying(true), "new play rejected");
        expect("open ");
        old.onClose();
        old.onActive(player);
        expect("");
        permitted = false;
        opened.onActive(player);
        expect("close ");
        opened.onClose();

        permitted = true;
        check(adapter.prepare(URL) && adapter.setPlaying(true), "play after revocation rejected");
        opened.onActive(player);
        opened.onSuspend();
        expect("open play close ");
        opened.onClose();

        check(adapter.prepare(URL) && adapter.setPlaying(true), "play for close retry rejected");
        opened.onActive(player);
        closeFails = true;
        try {
            adapter.stop();
            throw new AssertionError("expected close submission failure");
        } catch (IllegalStateException expected) {
            expect("open play close ");
        }
        opened.onActive(player);
        check(!adapter.prepare(URL), "accepted another URL while failing close");
        closeFails = false;
        adapter.stop();
        expect("close ");
        opened.onClose();

        playFails = true;
        check(adapter.prepare(URL) && adapter.setPlaying(true), "play for failure case rejected");
        try {
            opened.onActive(player);
            throw new AssertionError("expected play submission failure");
        } catch (IllegalStateException expected) {
            expect("open play close ");
        }
        opened.onClose();
    }

    private void start(String url) {
        expectedUrl = url;
        check(adapter.prepare(url) && adapter.setPlaying(true), "start rejected");
        opened.onActive(player);
        expect("open play ");
    }

    private void earlySeek() {
        check(!adapter.seekPrepared(250), "seek without item");
        check(adapter.prepare(URL, 800) && adapter.seekPrepared(1000) && adapter.seekPrepared(250),
            "early seek rejected");
        expect("");
        check(adapter.setPlaying(true), "early play failed");
        opened.onActive(player);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        expect("open play ");
        entry.bound(URL, 42, nativePlayer);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        expect("entry=42 ms=250 ");
        check(!adapter.state().positionKnown, "predicted start position");
        adapter.stop(); opened.onClose(); expect("close ");
        check(adapter.prepare(URL, 500) && adapter.seekPrepared(0), "zero seek");
        check(adapter.setPlaying(true), "play after zero failed");
        opened.onActive(player); entry.bound(URL, 43, nativePlayer);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        expect("open play ");
    }
    private void runSeek() {
        check(!adapter.seekToSeconds(5), "seek before open");
        start(URL);
        P5092FilePlayer.EntryListener oldEntry = entry;
        IMediaFilePlayerSession oldSession = opened;
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        opened.updatePlayPosition(12, 150);
        check(!adapter.seekToSeconds(90), "public position callback authorized seek");
        entry.position(4294967303L, 12000, 150000);
        check(!adapter.seekToSeconds(90), "position callback before binding authorized seek");
        check(!adapter.state().ready, "unbound entry reported ready");
        entry.bound(URL, 4294967303L, nativePlayer);
        check(adapter.state().ready && adapter.state().playing, "native ready/playing state missing");
        check(!adapter.state().positionKnown && !adapter.state().durationKnown, "guessed native times");
        check(adapter.seekToSeconds(90), "bound seek rejected");
        expect("entry=4294967303 ms=90000 ");
        entry.position(4294967303L, 12000, 150000);
        P5092FilePlayer.State state = adapter.state();
        check(state.positionKnown && state.positionMs == 12000 && state.durationKnown
              && state.durationMs == 150000, "native times lost or replaced by seek target");
        check(!adapter.seekToSeconds(151), "seek past known duration admitted");
        entry.position(7L, 0, 1000000);
        check(!adapter.seekToSeconds(151), "foreign ID replaced duration");
        opened.updateState(IMediaPlayerSession.STATE_PAUSED);
        check(adapter.state().ready && !adapter.state().playing, "pause state ignored");
        check(adapter.seekToSeconds(0), "seek at pause rejected");
        expect("entry=4294967303 ms=0 ");
        opened.updateState(IMediaPlayerSession.STATE_SEEKING);
        check(adapter.seekToSeconds(150), "seek to exact duration rejected");
        expect("entry=4294967303 ms=150000 ");
        check(!adapter.seekToSeconds(-1) && !adapter.seekToSeconds(Integer.MAX_VALUE),
              "negative/overflow seek admitted");
        entry.position(4294967303L, 0, -1);
        check(!adapter.state().durationKnown, "invalid duration retained");
        check(adapter.seekToSeconds(2147483), "largest representable seconds rejected");
        check(!adapter.seekToSeconds(2147484), "millisecond overflow admitted");
        expect("entry=4294967303 ms=2147483000 ");
        adapter.stop();
        expect("close ");
        check(cancellations == 1, "stop did not cancel observation");
        check(!adapter.seekToSeconds(1), "seek during close");
        oldSession.onClose();

        // Same URL, new session: an old producer capability must never bind the new one.
        start(URL);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        oldEntry.bound(URL, 4294967303L, nativePlayer);
        oldEntry.position(4294967303L, 0, 1000000);
        check(!adapter.state().ready && !adapter.state().durationKnown, "old entry leaked into new state");
        oldSession.updateState(IMediaPlayerSession.STATE_PAUSED);
        check(!adapter.seekToSeconds(90), "old entry bound a new same-URL session");
        entry.bound(URL, Long.MIN_VALUE + 7, nativePlayer);
        check(adapter.seekToSeconds(90), "64-bit ID high bit was lost");
        expect("entry=-9223372036854775801 ms=90000 ");
        opened.updateState(IMediaPlayerSession.STATE_STOPPED);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        entry.bound(URL, Long.MIN_VALUE + 7, nativePlayer);
        check(!adapter.seekToSeconds(90), "stopped entry resurrected");
        opened.onClose();
        check(cancellations == 2, "unsolicited close leaked observation");
        expect("");

        start(URL + "?next");
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        entry.bound(URL, 42L, nativePlayer);
        entry.bound(expectedUrl, 43L, nativePlayer);
        check(!adapter.seekToSeconds(1), "mismatched URL binding resurrected");
        adapter.stop();
        opened.onClose();
        expect("close ");

        start(URL);
        entry.bound(URL, 42L, nativePlayer);
        opened.updateState(IMediaPlayerSession.STATE_READY);
        check(!adapter.seekToSeconds(1), "ready state admitted seek");
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        entry.bound(URL, 43L, nativePlayer);
        check(!adapter.seekToSeconds(1), "different entry ID silently replaced binding");
        adapter.stop();
        opened.onClose();
        expect("close ");

        start(URL);
        entry.bound(URL, 42L, nativePlayer);
        opened.updateState(IMediaPlayerSession.STATE_PAUSED);
        permitted = false;
        check(!adapter.seekToSeconds(1), "Park loss admitted seek");
        expect("close ");
        oldEntry = entry;
        oldEntry.bound(URL, 42L, nativePlayer);
        opened.onClose();
        permitted = true;

        start(URL);
        entry.bound(URL, 42L, nativePlayer);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        seekFails = true;
        try {
            adapter.seekToSeconds(5);
            throw new AssertionError("expected seek submission failure");
        } catch (IllegalStateException expected) {
            expect("entry=42 ms=5000 close ");
        }
        seekFails = false;
        check(!adapter.seekToSeconds(5), "failed seek retained binding");
        opened.onClose();

        start(URL);
        cancelFails = true;
        try {
            adapter.stop();
            throw new AssertionError("expected cancel failure");
        } catch (IllegalStateException expected) {
            expect("close ");
        }
        cancelFails = false;
        int beforeRetry = cancellations;
        adapter.stop();
        check(cancellations == beforeRetry + 1, "failed cancel was not retried");
        expect("");
        opened.onClose();

        start(URL);
        opened.updateState(IMediaPlayerSession.STATE_PAUSED);
        entry.bound(URL, 42L, nativePlayer);
        entry.unavailable();
        entry.bound(URL, 42L, nativePlayer);
        check(!adapter.seekToSeconds(5), "lost producer binding resurrected");
        opened.onClose();

        start(URL);
        opened.updateState(IMediaPlayerSession.STATE_PLAYING);
        entry.bound(URL, 42L, nativePlayer);
        DSIMediaPlayer another = (DSIMediaPlayer) Proxy.newProxyInstance(
            DSIMediaPlayer.class.getClassLoader(), new Class[] {DSIMediaPlayer.class}, this);
        entry.bound(URL, 42L, another);
        check(!adapter.seekToSeconds(5), "binding moved to another physical player proxy");
        opened.onSuspend();
        expect("close ");
        opened.onClose();

        start(URL);
        opened.updateState(IMediaPlayerSession.STATE_PAUSED);
        entry.bound(URL, 42L, nativePlayer);
        opened.onActive(player);
        expect("");
        IMediaFileSessionPlayer replacement = (IMediaFileSessionPlayer) Proxy.newProxyInstance(
            IMediaFileSessionPlayer.class.getClassLoader(),
            new Class[] {IMediaFileSessionPlayer.class}, this);
        opened.onActive(replacement);
        expect("close ");
        check(!adapter.seekToSeconds(5), "active handle replacement retained the old binding");
        opened.onClose();
    }

    public static void main(String[] args) {
        new P5092FilePlayerTest().run();
        new P5092FilePlayerTest().earlySeek();
        new P5092FilePlayerTest().runSeek();
        System.out.println("P5092 FilePlayer adapter: deferred play, pause/resume and revocation PASS");
        System.out.println("P5092 FilePlayer seek: entry ownership, stale callbacks, state, range and failure cleanup PASS");
    }
}
