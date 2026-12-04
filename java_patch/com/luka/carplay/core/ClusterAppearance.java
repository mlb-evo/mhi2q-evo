package com.luka.carplay.core;

import com.luka.carplay.bus.CarplayBus;
import com.luka.carplay.framework.Log;

/** Stock VC colour policy, with the same automatic source as stock CarPlay.
 * Reads persisted Audi setup; never writes firmware files or changes MMI policy. */
public final class ClusterAppearance {
    public interface Source { int getMode(); }
    private static volatile Source source;
    private static volatile int vehicleNight = -1;
    private static Thread worker;
    private static String lastStatus;

    private ClusterAppearance() { }

    /** P5092 BAP and ISetupHandler: day=0, night=1, auto=2. */
    public static int resolve(int mode, int vehicle) {
        if (mode == 0 || mode == 1) return mode;
        if (mode == 2 && (vehicle == 0 || vehicle == 1)) return vehicle;
        return -1;
    }

    public static void setVehicleNight(boolean night) {
        vehicleNight = night ? 1 : 0;
        Log.w("ClusterAppearance", "vehicle night=" + vehicleNight);
    }

    private static void status(String value) {
        if (!value.equals(lastStatus)) {
            lastStatus = value;
            Log.w("ClusterAppearance", value);
        }
    }

    static void publish(Source current) {
        if (current == null) { status("waiting source"); return; }
        if (!ScreenModule.isConnected()) { status("waiting CarPlay"); return; }
        if (!CarplayBus.getInstance().isConnected()) { status("waiting hook bus"); return; }
        int mode = current.getMode(), vehicle = vehicleNight;
        int night = resolve(mode, vehicle);
        // Replay repairs reconnect and early setup. Native deduplicates after readiness.
        byte[] payload = new byte[] { (byte)(night < 0 ? 2 : night) };
        boolean queued = CarplayBus.getInstance().send(CarplayBus.CMD_MAP_NIGHT,
            CarplayBus.FLAG_BINARY, payload, payload.length);
        status("mode=" + mode + " vehicle=" + vehicle + " resolved=" + night + " queued=" + queued);
    }

    public static synchronized void bind(Source value) {
        source = value;
        Log.w("ClusterAppearance", "bound revision=2 source=stock-kombi-setup");
        if (worker != null) return;
        worker = new Thread(new Runnable() { public void run() {
            boolean failed = false;
            while (true) {
                try {
                    publish(source);
                    failed = false;
                } catch (Exception e) {
                    if (!failed) Log.w("ClusterAppearance", "read/send failed: " + e);
                    failed = true;
                }
                try { Thread.sleep(1000L); }
                catch (InterruptedException e) { return; }
            }
        } }, "carplay-cluster-appearance");
        worker.setDaemon(true);
        worker.start();
    }
}
