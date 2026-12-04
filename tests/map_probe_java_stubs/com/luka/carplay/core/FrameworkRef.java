package com.luka.carplay.core;
import de.audi.atip.hmi.view.IDisplayManager;
public final class FrameworkRef {
    private final Framework fw;
    public FrameworkRef(IDisplayManager dm) { fw = new Framework(dm); }
    public boolean isReady() { return true; }
    public Framework framework() { return fw; }
    public static final class Framework {
        private final HMI hmi;
        Framework(IDisplayManager dm) { hmi = new HMI(dm); }
        public int getKombiType() { return 1; }
        public HMI getHMIService() { return hmi; }
    }
    public static final class HMI {
        private final IDisplayManager dm;
        HMI(IDisplayManager d) { dm = d; }
        public IDisplayManager getDisplayManager() { return dm; }
    }
}
