package com.luka.carplay.cluster;
import de.audi.tghu.fwhmi.IDisplayManagerKombiControl;
public final class ClusterLayerController {
    public static volatile boolean kdkVisible;
    public static void reapply() {}
    public static void bind(IDisplayManagerKombiControl d, int terminal) {}
    public static boolean isKdkVisible() { return kdkVisible; }
}
