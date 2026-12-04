package com.luka.carplay.core;

/** One action per physical press/release; repeated press notifications do not restart the hold. */
public final class ServiceMenuGesture {
    public static final int NONE = 0, SHORT = 1, HOLD = 2;
    private boolean pressed;
    private long pressedAt;

    public synchronized void reset() { pressed = false; }

    public synchronized int update(boolean down, boolean eligible, long now) {
        if (!eligible) { reset(); return NONE; }
        if (down) {
            if (!pressed) { pressed = true; pressedAt = now; }
            return NONE;
        }
        if (!pressed) return NONE;
        pressed = false;
        long elapsed = now - pressedAt;
        if (elapsed < 0 || elapsed > 30000L) return NONE;
        return elapsed >= 2000L ? HOLD : SHORT;
    }
}
