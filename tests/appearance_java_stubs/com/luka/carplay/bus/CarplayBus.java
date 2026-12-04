package com.luka.carplay.bus;
public final class CarplayBus {
    public static final int CMD_MAP_NIGHT = 0x0111, FLAG_BINARY = 2;
    private static final CarplayBus INSTANCE = new CarplayBus();
    public static boolean connected = true;
    public static int sends, last;
    public static CarplayBus getInstance() { return INSTANCE; }
    public boolean isConnected() { return connected; }
    public boolean send(int type, int flags, byte[] payload, int len) {
        if (type != 0x0111 || flags != 2 || len != 1) throw new RuntimeException("wire format");
        ++sends; last = payload[0]; return true;
    }
}
