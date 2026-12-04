package com.luka.carplay.core;

import com.luka.carplay.framework.Log;

/** Diagnostic-only startup trace. No configuration or device state mutation. */
public final class CarplayStartupTrace {
    private static int sequence;

    private CarplayStartupTrace() {}

    private static synchronized int nextSequence() {
        return ++sequence;
    }

    private static String ownerName(Object owner) {
        return owner == null ? "null" : owner.getClass().getName();
    }

    public static void event(Object owner, String stage, int state) {
        try {
            // Startup is stable: each traced call keeps its outcome (return/throw)
            // and drops its entry markers, halving the per-session trace.
            if (stage.endsWith(":enter") || stage.endsWith(":proxy_call")) {
                return;
            }
            String name = ownerName(owner);
            // AbstractDSIController is shared by every subsystem. Keep its
            // callbacks visible only for the CarPlay lifecycle controller.
            if (stage.startsWith("controller_") &&
                !name.equals("de.audi.app.terminalmode.dsi.carplay.CarplayDSILifecycleController")) {
                return;
            }
            Log.w("CarplayStartup", "seq=" + nextSequence() + " wall-ms=" +
                System.currentTimeMillis() + " stage=" + stage + " owner=" + name +
                " state=" + state);
        } catch (Throwable ignored) {
            // Logging must never change the stock callback outcome.
        }
    }

    public static void failure(Object owner, String stage, Throwable failure) {
        try {
            Log.w("CarplayStartup", "seq=" + nextSequence() + " wall-ms=" +
                System.currentTimeMillis() + " stage=" + stage + " owner=" +
                ownerName(owner) + " exception=" + ownerName(failure));
        } catch (Throwable ignored) {
        }
    }
}
