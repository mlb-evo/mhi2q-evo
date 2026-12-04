package com.luka.carplay.core;
/** Video safe-area selection; never changes Audi/KDK's two-state mode. */
public final class ClusterViewProfile {
    private ClusterViewProfile() { }
    public static int select(int mode, String layout) {
        if (mode == 1 && layout != null &&
            (layout.endsWith(".LayoutMIB2HighB9") || layout.endsWith(".LayoutMIB2HighQ7"))) return 2;
        return mode;
    }
}
