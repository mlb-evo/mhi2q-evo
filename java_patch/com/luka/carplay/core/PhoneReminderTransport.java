package com.luka.carplay.core;

import java.util.Hashtable;
import java.util.Vector;
import de.audi.app.terminalmode.device.DeviceManager;
import de.audi.app.terminalmode.device.TMDeviceID;
import de.audi.atip.interapp.terminalmode.TerminalModeDevice;
import de.audi.atip.utils.generics.GIterator;
import de.audi.atip.utils.generics.GList;
import org.dsi.ifc.smartphoneintegration.Constants;
import org.dsi.ifc.smartphoneintegration.Device;
import com.luka.carplay.framework.Log;

/** Read-only physical transport snapshot for the stock exit reminder. Java 1.4. */
public final class PhoneReminderTransport {
    public interface Listener {
        void phoneReminderTransportChanged();
    }

    private static volatile Hashtable usbDevices = new Hashtable();
    private static final Vector listeners = new Vector();

    private PhoneReminderTransport() {}

    public static boolean isActiveUsb(TerminalModeDevice device) {
        return device != null && device.isActive()
            && device.getToken() instanceof TMDeviceID
            && Boolean.TRUE.equals(usbDevices.get(device.getToken()));
    }

    public static void updateDevices(GList devices) {
        Hashtable next = new Hashtable();
        try {
            if (devices != null) {
                GIterator entries = devices.iterator();
                while (entries.hasNext()) {
                    Device device = (Device) entries.next();
                    if (device == null || device.getDeviceAddress() == null) continue;
                    GIterator types = DeviceManager.getSmarphoneTypes(device).iterator();
                    while (types.hasNext()) {
                        TMDeviceID id = new TMDeviceID(device.getDeviceAddress(),
                            (de.audi.app.terminalmode.SmartphoneManager.SmartphoneType) types.next());
                        Boolean usb = device.getConnectionType() == Constants.CONNECTIONTYPE_USB
                            ? Boolean.TRUE : Boolean.FALSE;
                        // An ambiguous USB/WLAN row must never establish physical USB.
                        if (Boolean.FALSE.equals(next.get(id))) usb = Boolean.FALSE;
                        next.put(id, usb);
                    }
                }
            }
        } catch (Throwable failure) {
            next = new Hashtable();
            Log.w("PhoneReminder", "Physical transport snapshot unavailable", failure);
        }
        usbDevices = next;
        notifyListeners();
    }

    public static void clearDevices() {
        usbDevices = new Hashtable();
        notifyListeners();
    }

    public static void addListener(Listener listener) {
        synchronized (listeners) {
            if (!listeners.contains(listener)) listeners.addElement(listener);
        }
        refresh(listener);
    }

    public static void removeListener(Listener listener) {
        synchronized (listeners) {
            listeners.removeElement(listener);
        }
    }

    private static void notifyListeners() {
        Object[] copy;
        synchronized (listeners) {
            copy = listeners.toArray();
        }
        for (int i = 0; i < copy.length; i++) refresh((Listener) copy[i]);
    }

    private static void refresh(Listener listener) {
        try {
            listener.phoneReminderTransportChanged();
        } catch (Throwable failure) {
            Log.w("PhoneReminder", "Reminder refresh failed", failure);
        }
    }
}
