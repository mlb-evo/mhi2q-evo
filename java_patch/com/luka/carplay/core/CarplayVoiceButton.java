package com.luka.carplay.core;

import com.luka.carplay.framework.Log;
import de.audi.app.sdsmanager.AppSDSManager;
import de.audi.atip.interapp.ISDSServiceStatusListener;
import de.audi.app.sdsmanager.apps.terminalmode.ITerminalModeSDSHandler;

/** Routes idle and active-native-SDS branches of the stock short-PTT handler.
 * Firmware busy/aborting guards and active-Siri cancellation remain in place.
 */
public final class CarplayVoiceButton {
    private static final int PTT_BLOCK_EXTERNAL_SWAP = 5;
    private static final long HANDOFF_TIMEOUT_MS = 3000L;
    private static final Object handoffLock = new Object();
    private static Handoff pending;
    private CarplayVoiceButton() { }

    private static void startSiri(AppSDSManager manager) {
        manager.notifyExternalSDSKeyListeners(ITerminalModeSDSHandler.PTT_LONG_DETECTED);
        manager.notifyExternalSDSKeyListeners(ITerminalModeSDSHandler.PTT_RELEASED_AFTER_LONG_PRESS);
    }

    /** Called in the stock active-native-SDS branch, after its busy guards. */
    public static boolean tryHandoff(AppSDSManager manager, ITerminalModeSDSHandler terminal) {
        if (!isCarplayConnected(terminal) || manager.getPTTBlocked() == PTT_BLOCK_EXTERNAL_SWAP) {
            manager.abortSDSSession(true);
            return true;
        }
        Handoff handoff;
        synchronized (handoffLock) {
            if (pending != null) return true;
            handoff = new Handoff(manager, terminal, CarPlayApp.voiceSessionGeneration());
            pending = handoff;
        }
        boolean started = false;
        try {
            manager.registerStatusListener(handoff);
            Thread worker = new Thread(handoff, "carplay-voice-handoff");
            worker.setDaemon(true);
            worker.start();
            started = true;
            if (!manager.abortSDSSession(true)) handoff.cancel();
        } catch (Throwable error) {
            handoff.cancel();
            Log.e("VoiceButton", "native SDS handoff failed: " + error);
        } finally {
            if (!started) {
                try { manager.unregisterStatusListener(handoff); }
                catch (Throwable error) { Log.e("VoiceButton", "handoff cleanup failed: " + error); }
                finally { synchronized (handoffLock) { if (pending == handoff) pending = null; } }
            }
        }
        return true;
    }

    private static final class Handoff implements ISDSServiceStatusListener, Runnable {
        private final AppSDSManager manager;
        private final ITerminalModeSDSHandler terminal;
        private final int generation;
        private boolean ended, cancelled;
        Handoff(AppSDSManager manager, ITerminalModeSDSHandler terminal, int generation) {
            this.manager = manager;
            this.terminal = terminal;
            this.generation = generation;
        }
        public void notifySDSDialogStarted() { }
        public void notifySDSDialogAborting() { }
        public synchronized void notifySDSDialogEnded() { ended = true; notifyAll(); }
        synchronized void cancel() { cancelled = true; notifyAll(); }
        public void run() {
            boolean launch = false, registered = true;
            try {
                long deadline = System.currentTimeMillis() + HANDOFF_TIMEOUT_MS;
                synchronized (this) {
                    while (!ended && !cancelled) {
                        long remaining = deadline - System.currentTimeMillis();
                        if (remaining <= 0L) break;
                        wait(remaining);
                    }
                    launch = ended && !cancelled;
                }
                // Stock iterates status listeners under its mutex. Unregister on
                // this worker, after the end callback has returned, never in it.
                manager.unregisterStatusListener(this);
                registered = false;
                if (!launch) Log.i("VoiceButton", "native SDS handoff expired or cancelled");
                synchronized (handoffLock) {
                    if (pending == this && launch
                            && generation == CarPlayApp.voiceSessionGeneration()
                            && isCarplayConnected(terminal)
                            && manager.getPTTBlocked() != PTT_BLOCK_EXTERNAL_SWAP
                            && !terminal.isTerminalModeSpeechActive()) {
                        Log.i("VoiceButton", "native SDS ended -> Siri");
                        startSiri(manager);
                    }
                }
            } catch (Throwable error) {
                Log.e("VoiceButton", "native SDS handoff cancelled: " + error);
            } finally {
                try { if (registered) manager.unregisterStatusListener(this); }
                catch (Throwable error) { Log.e("VoiceButton", "handoff cleanup failed: " + error); }
                finally { synchronized (handoffLock) { if (pending == this) pending = null; } }
            }
        }
    }

    public static boolean isCarplayConnected(ITerminalModeSDSHandler terminal) {
        return CarPlayApp.isActive() && terminal != null
                && terminal.isTerminalModeDeviceActive();
    }

    public static boolean tryStart(AppSDSManager manager, ITerminalModeSDSHandler terminal) {
        synchronized (handoffLock) { if (pending != null) return true; }
        if (!isCarplayConnected(terminal)) {
            // Reserved for the future CarPlay configuration assistant.
            Log.i("VoiceButton", "short PTT consumed: CarPlay disconnected");
            return true;
        }
        // Same external-SDS blocker as the stock long-press path (SWaP).
        // Consume a blocked press instead of falling through to native SDS.
        if (manager.getPTTBlocked() == PTT_BLOCK_EXTERNAL_SWAP) return true;
        Log.i("VoiceButton", "short PTT -> Siri");
        // The physical button is already released. Queue the stock start and
        // release commands in order; do not set the physical long-push flag.
        startSiri(manager);
        return true;
    }
}
