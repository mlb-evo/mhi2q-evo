package com.luka.carplay.core;
public final class StockClusterMap {
    public static volatile boolean suppressed;
    public static volatile int changes;
    public static boolean isSuppressed() { return suppressed; }
    public static void setSuppressed(boolean value) {
        if (!ScreenModule.isClusterContextWriterThread()) throw new AssertionError("suppression outside worker");
        if (suppressed != value) changes++;
        suppressed = value;
    }
}
