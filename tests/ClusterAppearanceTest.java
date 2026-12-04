package com.luka.carplay.core;
import com.luka.carplay.bus.CarplayBus;
public final class ClusterAppearanceTest {
    private static int mode = 2;
    private static final ClusterAppearance.Source SOURCE = new ClusterAppearance.Source() {
        public int getMode() { return mode; }
    };
    private static void expect(int value) {
        ClusterAppearance.publish(SOURCE);
        if (CarplayBus.last != value) throw new RuntimeException("appearance: " + CarplayBus.last);
    }
    public static void main(String[] args) {
        expect(2); // Auto unknown: no assumed daylight.
        ClusterAppearance.setVehicleNight(false); expect(0);
        ClusterAppearance.setVehicleNight(true); expect(1);
        mode = 0; expect(0);
        ClusterAppearance.setVehicleNight(false); expect(0);
        ClusterAppearance.setVehicleNight(true); expect(0); // Keep sampling under override.
        mode = 2; expect(1); // Return to the latest automatic state.
        mode = 1; ClusterAppearance.setVehicleNight(false); expect(1);
        mode = 2; expect(0);
        mode = -1; expect(2);
        mode = 99; expect(2);
        int before = CarplayBus.sends;
        ScreenModule.connected = false; ClusterAppearance.publish(SOURCE);
        ScreenModule.connected = true; CarplayBus.connected = false; ClusterAppearance.publish(SOURCE);
        if (CarplayBus.sends != before) throw new RuntimeException("disconnected send");
        CarplayBus.connected = true; mode = 1; expect(1); expect(1);
        if (CarplayBus.sends != before + 2) throw new RuntimeException("state replay missing");
        System.out.println("Cluster appearance: stock modes, automatic transitions, unknown state and reconnect replay passed");
    }
}
