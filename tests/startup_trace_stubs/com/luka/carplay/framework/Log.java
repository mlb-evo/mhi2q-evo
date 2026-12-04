package com.luka.carplay.framework;
public final class Log {
    public static String last;
    public static boolean fail;
    public static void w(String tag, String message) {
        if (fail) throw new IllegalStateException("synthetic logging failure");
        last = tag + " " + message;
    }
}
