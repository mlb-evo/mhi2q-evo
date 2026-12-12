package com.luka.carplay.playback;

/** Private CPHB protocol; mirror src/common/carplay_playback_protocol.h. */
public final class PlaybackWire {
    public static final int SCOPE = 0, SERIAL = 8, OPCODE = 16, VALUE = 20, TEXT = 24;
    public static final int REQUEST_BYTES = 24, REPLY_BYTES = 32, STATUS = 16, URL_LIMIT = 4096;
    public static final int OPEN = 1, PERMISSION = 2, PREPARE = 3, PLAY = 4, PAUSE = 5,
        SEEK = 6, STOP = 7, END = 8, INFO = 9, REQUEST_UI = 10;
    public static final int EVENT_PLAYING = 1, EVENT_PAUSED = 2, EVENT_ERROR = 3;
    public static final int OK = 0, UNAVAILABLE = 1, INVALID = 2, FORBIDDEN = 3;
    public static final int HEARTBEAT_MS = 250, LEASE_MS = 1000, ACK_TIMEOUT_MS = 6500;
    public static final int STATE = 20, POSITION = 24, DURATION = 28;
    public static final int STATE_READY = 1, STATE_PLAYING = 2, STATE_POSITION = 4, STATE_DURATION = 8;
    private PlaybackWire() {}
    public static long get64(byte[] b, int offset) {
        long value = 0;
        for (int i = 0; i < 8; i++) value = (value << 8) | (b[offset + i] & 255L);
        return value;
    }
    public static int get32(byte[] b, int offset) {
        int value = 0;
        for (int i = 0; i < 4; i++) value = (value << 8) | (b[offset + i] & 255);
        return value;
    }
    public static void put64(byte[] b, int offset, long value) {
        for (int i = 0; i < 8; i++) b[offset + 7 - i] = (byte)(value >>> (i * 8));
    }
    public static void put32(byte[] b, int offset, int value) {
        for (int i = 0; i < 4; i++) b[offset + 3 - i] = (byte)(value >>> (i * 8));
    }
    public static byte[] reply(long scope, long serial, int status) {
        byte[] frame = new byte[REPLY_BYTES];
        put64(frame, SCOPE, scope); put64(frame, SERIAL, serial); put32(frame, STATUS, status);
        return frame;
    }
}
