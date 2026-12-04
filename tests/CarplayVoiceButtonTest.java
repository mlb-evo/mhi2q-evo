import com.luka.carplay.core.CarPlayApp;
import com.luka.carplay.core.CarplayVoiceButton;
import de.audi.app.sdsmanager.AppSDSManager;
import de.audi.app.sdsmanager.apps.terminalmode.ITerminalModeSDSHandler;

public class CarplayVoiceButtonTest {
    static class Terminal implements ITerminalModeSDSHandler {
        volatile boolean connected = true;
        volatile boolean speech;
        public boolean isTerminalModeDeviceActive() { return connected; }
        public boolean isTerminalModeSpeechActive() { return speech; }
    }
    static void check(boolean value) {
        if (!value) throw new AssertionError();
    }
    static void awaitCleanup(AppSDSManager manager, boolean expectSiri) throws Exception {
        long deadline = System.currentTimeMillis() + 4500L;
        while ((manager.listenerCount() != 0 || (expectSiri && !manager.events.equals("2,3,")))
                && System.currentTimeMillis() < deadline) Thread.sleep(5L);
        Thread.sleep(20L); // worker clears its pending token after unregister/dispatch
        check(manager.listenerCount() == 0);
        check(manager.events.equals(expectSiri ? "2,3," : ""));
    }
    static void handoffTests() throws Exception {
        Terminal terminal = new Terminal();
        CarPlayApp.active = true;
        AppSDSManager manager = new AppSDSManager();
        check(CarplayVoiceButton.tryHandoff(manager, terminal));
        check(manager.aborts == 1 && manager.events.equals(""));
        check(CarplayVoiceButton.tryHandoff(manager, terminal));
        check(manager.aborts == 1); // duplicate press cannot duplicate an abort/start
        manager.endDialog();
        awaitCleanup(manager, true);
        for (int mode = 0; mode < 5; mode++) {
            manager = new AppSDSManager();
            CarPlayApp.active = true;
            check(CarplayVoiceButton.tryHandoff(manager, terminal));
            if (mode == 0) CarPlayApp.active = false;
            if (mode == 1) CarPlayApp.generation++; // disconnect/reconnect before END
            if (mode == 2) manager.blocker = 5;
            if (mode == 3) terminal.speech = true;
            if (mode != 4) manager.endDialog(); // mode 4: timeout; never launch
            awaitCleanup(manager, false);
            terminal.speech = false;
        }
        CarPlayApp.active = true;
        manager = new AppSDSManager();
        manager.abortSucceeds = false;
        check(CarplayVoiceButton.tryHandoff(manager, terminal));
        awaitCleanup(manager, false);
        manager = new AppSDSManager();
        manager.endSynchronously = true;
        check(CarplayVoiceButton.tryHandoff(manager, terminal));
        awaitCleanup(manager, true); // END callback may run during abort()
        CarPlayApp.active = false;
        manager = new AppSDSManager();
        check(CarplayVoiceButton.tryHandoff(manager, terminal));
        check(manager.aborts == 1 && manager.listenerCount() == 0 && manager.events.equals(""));
    }
    public static void main(String[] args) throws Exception {
        AppSDSManager manager = new AppSDSManager();
        Terminal terminal = new Terminal();
        // Disconnected and Android Auto presses are consumed without native SDS.
        check(CarplayVoiceButton.tryStart(manager, terminal));
        check(!CarplayVoiceButton.isCarplayConnected(terminal));
        check(manager.events.equals(""));
        CarPlayApp.active = true;
        terminal.connected = false; // Activating or disconnecting is not enough.
        check(CarplayVoiceButton.tryStart(manager, terminal));
        check(CarplayVoiceButton.tryStart(manager, null));
        check(!CarplayVoiceButton.isCarplayConnected(terminal));
        check(!CarplayVoiceButton.isCarplayConnected(null));
        check(manager.events.equals(""));
        terminal.connected = true;
        check(CarplayVoiceButton.isCarplayConnected(terminal));
        manager.blocker = 5;
        check(CarplayVoiceButton.tryStart(manager, terminal));
        check(manager.events.equals(""));
        manager.blocker = 0;
        check(CarplayVoiceButton.tryStart(manager, terminal));
        check(manager.events.equals("2,3,")); // start once, then physical release
        CarPlayApp.active = false;
        check(CarplayVoiceButton.tryStart(manager, terminal));
        check(manager.events.equals("2,3,"));
        handoffTests();
        System.out.println("Voice button routing and bounded native SDS handoff: PASS");
    }
}
