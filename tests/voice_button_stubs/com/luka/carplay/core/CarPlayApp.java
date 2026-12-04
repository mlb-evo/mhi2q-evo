package com.luka.carplay.core;
public final class CarPlayApp {
    public static volatile boolean active;
    public static volatile int generation;
    public static int voiceSessionGeneration() { return generation; }
    public static boolean isActive() { return active; }
}
