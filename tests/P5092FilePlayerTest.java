import de.audi.atip.audio.AudioConnection;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

public final class P5092FilePlayerTest
        implements IMediaFilePlayerService, P5092FilePlayer.Permission, InvocationHandler {
    private static final String URL = "http://example.invalid/fixture.mp4";
    private final StringBuffer calls = new StringBuffer();
    private final P5092FilePlayer adapter = new P5092FilePlayer(
        this, this, AudioConnection.FILE_PLAYER_BORDBOOK, IMediaFilePlayerSession.TYPE_BOARDBOOK);
    private final IMediaFileSessionPlayer player = (IMediaFileSessionPlayer) Proxy.newProxyInstance(
        IMediaFileSessionPlayer.class.getClassLoader(), new Class[] {IMediaFileSessionPlayer.class},
        this);
    private IMediaFilePlayerSession opened;
    private boolean permitted = true;
    private boolean closeFails, playFails;

    public boolean allowed() { return permitted; }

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
            check(URL.equals(args[0]) && Boolean.FALSE.equals(args[1]), "unexpected play arguments");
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

    public static void main(String[] args) {
        new P5092FilePlayerTest().run();
        System.out.println("P5092 FilePlayer adapter: deferred play, pause/resume and revocation PASS");
    }
}
