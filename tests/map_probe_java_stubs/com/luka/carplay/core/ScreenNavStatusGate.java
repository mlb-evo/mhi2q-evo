package com.luka.carplay.core;
public final class ScreenNavStatusGate {
    public static int presentationChanges;
    public static void onViewAreaModeChanged() { }
    public static void onCarPlayPresentationChanged() { presentationChanges++; }
}
