import com.luka.carplay.core.PhoneReminderTransport;
import de.audi.app.terminalmode.SmartphoneManager;
import de.audi.app.terminalmode.device.TMDeviceID;
import de.audi.atip.interapp.terminalmode.TerminalModeDevice;
import de.audi.atip.utils.generics.GList;
import de.audi.atip.utils.generics.Generics;
import org.dsi.ifc.smartphoneintegration.Device;

public final class PhoneReminderTransportTest {
    static int refreshes;
    static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    static TerminalModeDevice phone(String address, boolean active) {
        return new TerminalModeDevice(new TMDeviceID(address, SmartphoneManager.SmartphoneType.CARPLAY),
            "Same phone name", 1, active, true, true);
    }
    static Device physical(String address, int transport) {
        // Literal stock wire vectors: USB=1, WLAN=2, CarPlay method mask=2.
        return new Device(7, "Same phone name", transport, address, 2);
    }
    static void snapshot(Device a, Device b) {
        GList list = Generics.newArrayList();
        if (a != null) list.add(a);
        if (b != null) list.add(b);
        PhoneReminderTransport.updateDevices(list);
    }
    public static void main(String[] args) {
        PhoneReminderTransport.Listener listener = new PhoneReminderTransport.Listener() {
            public void phoneReminderTransportChanged() { refreshes++; }
        };
        PhoneReminderTransport.addListener(listener);
        PhoneReminderTransport.addListener(listener);
        int before = refreshes;
        snapshot(physical("phone-a", 1), null);
        check(refreshes == before + 1, "duplicate registration");
        check(PhoneReminderTransport.isActiveUsb(phone("phone-a", true)), "real USB");
        check(!PhoneReminderTransport.isActiveUsb(phone("phone-a", false)), "inactive USB");
        check(!PhoneReminderTransport.isActiveUsb(phone("phone-b", true)), "same name, different identity");
        TerminalModeDevice active = phone("phone-a", true);
        snapshot(physical("phone-a", 2), physical("phone-b", 1));
        check(!PhoneReminderTransport.isActiveUsb(active), "wireless plus another USB phone");
        snapshot(physical("phone-a", 1), null);
        check(PhoneReminderTransport.isActiveUsb(active), "WLAN to USB without active edge");
        snapshot(physical("phone-a", 0), null);
        check(!PhoneReminderTransport.isActiveUsb(active), "unknown transport");
        snapshot(physical("phone-a", 1), physical("phone-a", 2));
        check(!PhoneReminderTransport.isActiveUsb(active), "conflicting transports");
        snapshot(physical("phone-a", 2), physical("phone-a", 1));
        check(!PhoneReminderTransport.isActiveUsb(active), "conflict reversed");
        Device storage = physical("phone-a", 1);
        storage.connectionMethod = 0;
        snapshot(storage, null);
        check(!PhoneReminderTransport.isActiveUsb(active), "USB storage without CarPlay method");
        snapshot(physical("phone-a", 1), null);
        TerminalModeDevice otherType = new TerminalModeDevice(
            new TMDeviceID("phone-a", SmartphoneManager.SmartphoneType.CARLIFE), "Same phone name", 3, true, true, true);
        check(!PhoneReminderTransport.isActiveUsb(otherType), "different smartphone type");
        check(!PhoneReminderTransport.isActiveUsb(null), "missing active device");
        check(!PhoneReminderTransport.isActiveUsb(new TerminalModeDevice("phone-a", "name", 1, true, true, true)),
            "unsupported token");
        snapshot(null, null);
        check(!PhoneReminderTransport.isActiveUsb(active), "removed device");
        snapshot(physical("phone-a", 1), null);
        PhoneReminderTransport.clearDevices();
        check(!PhoneReminderTransport.isActiveUsb(active), "manager shutdown");
        PhoneReminderTransport.removeListener(listener);
        before = refreshes;
        snapshot(null, null);
        check(refreshes == before, "listener removed");
        System.out.println("Phone reminder transport: PASS");
    }
}
