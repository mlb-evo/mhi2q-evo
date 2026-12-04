package com.luka.carplay.rgd;

public final class RendererManeuverPacketTest {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }
    public static void main(String[] args) {
        byte[] packet = RendererServer.maneuverPacket(2, -1, -181, 1,
            new int[] {180, -270}, 9, 1, true, true, true, 3);
        // Independent literal packet: signed half-degree angles, phase 3, level 9.
        byte[] expected = {
            0x01, 0x3e, 0x02, (byte)0xff, (byte)0xff, 0x4b, 0x01, 0x02,
            0x00, (byte)0xb4, (byte)0xfe, (byte)0xf2, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 3, 0, 9, 1
        };
        check(java.util.Arrays.equals(packet, expected), "maneuver wire layout changed");
        int[] crowded = new int[20];
        for (int i = 0; i < crowded.length; ++i) crowded[i] = -100 - i;
        packet = RendererServer.maneuverPacket(6, 0, 180, 0, crowded,
            16, 1, true, false, false, 1);
        check(packet.length == 48 && packet[7] == 18, "junction limit");
        check(packet[42] == (byte)0xff && packet[43] == (byte)0x8b, "last angle");
        check(packet[44] == 1 && packet[45] == 0 && packet[46] == 16 && packet[47] == 1,
            "junctions overwrite reserved/progress fields");
        packet = RendererServer.maneuverPacket(1, 0, 0, 0, null,
            0, 0, false, false, false, -1);
        check(packet[1] == 0 && packet[45] == 0, "priming packet requests a camera mode");
        packet = RendererServer.progressPacket(6, 1, 1, 75, 200);
        byte[] distanceExpected = {
            0x06, 0x60, 6, 1, 1, 0, 0, 0, 75, 0, 0, 0, (byte)200,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        };
        check(java.util.Arrays.equals(packet, distanceExpected), "distance wire layout");
        byte[] batch = RendererServer.maneuverSnapshot(2, -1, -181, 1,
            new int[] {180, -270}, 6, 1, true, false, false, 1, 75, 200);
        check(batch.length == 96 && batch[0] == 1 && (batch[1] & 0x40) != 0,
            "maneuver snapshot marker");
        for (int i = 0; i < 48; ++i)
            check(batch[48+i] == distanceExpected[i], "initial distance snapshot");
        packet = RendererServer.progressPacket(0, 0, 0, -1, 0);
        check(packet[5] == (byte)255 && packet[8] == (byte)255, "unknown distance sentinel");
        System.out.println("RendererManeuverPacketTest passed");
    }
}
