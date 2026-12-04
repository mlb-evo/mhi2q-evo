package com.luka.carplay.core;

import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import org.dsi.ifc.carplay.AppState;
import org.dsi.ifc.carplay.DSICarplay;

/** Suppress the native offer while the phone guides and subscribes to RangeWarning. */
public final class CarPlayFuelSearch {
    // P5092 updateMode validity values. Confirmation still carries a snapshot.
    private static final int MODE_VALID = 1;
    private static final int MODE_CONFIRMATION = 0x80;
    private static final String LEASE_PATH = "/tmp/carplay-range-warning.lease";
    private static final long LEASE_MS = 2000;
    private static boolean connected;
    private static boolean phoneGuidance;
    private static long sessionStarted;

    private CarPlayFuelSearch() {}

    public static synchronized void session(boolean active) {
        connected = active;
        phoneGuidance = false;
        sessionStarted = active ? System.currentTimeMillis() : 0;
    }

    public static synchronized void updateMode(AppState[] states, int validity) {
        if ((validity & ~MODE_CONFIRMATION) != MODE_VALID) {
            phoneGuidance = false;
            return;
        }
        if (!connected || states == null) return;
        for (int i = 0; i < states.length; i++) {
            AppState state = states[i];
            if (state != null && state.getAppStateID() == DSICarplay.APPLICATIONID_NAVIGATION)
                phoneGuidance = state.getOwner() == DSICarplay.APPLICATIONOWNER_DEVICE;
        }
    }

    public static synchronized boolean suppressNativeOffer() {
        if (!connected || !phoneGuidance) return false;
        // Only the fuel-popup entry point performs I/O. A missing, partial or
        // expired lease leaves the native offer enabled.
        try {
            File lease = new File(LEASE_PATH);
            if (!lease.isFile()) return false;
            FileReader file = new FileReader(lease);
            try {
                char[] record = new char[32];
                int used = 0, n;
                while (used < record.length && (n = file.read(record, used, record.length - used)) > 0)
                    used += n;
                if (used == record.length || used < 2 || record[used - 1] != '\n') return false;
                long issued = Long.parseLong(new String(record, 0, used - 1));
                long now = System.currentTimeMillis();
                return issued >= sessionStarted && issued <= now && now - issued <= LEASE_MS;
            } finally {
                file.close();
            }
        } catch (IOException failure) {
            return false;
        } catch (IllegalArgumentException failure) {
            return false;
        } catch (SecurityException failure) {
            return false;
        }
    }
}
