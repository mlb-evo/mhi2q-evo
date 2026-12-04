package de.audi.app.terminalmode.dsi.carplay;

import org.dsi.ifc.carplay.CallState;
import org.dsi.ifc.carplay.DSICarplay;
import org.dsi.ifc.carplay.TelephonyState;

/** Own callback data and withdraw stale phone state when DSI invalidates it. */
public final class CarplayPhoneUpdates {
    private static final int DSI_VALID = 1;
    private static final int DSI_CONFIRM = 0x80;

    private CarplayPhoneUpdates() {
    }

    private static boolean valid(int validity) {
        return (validity & ~DSI_CONFIRM) == DSI_VALID;
    }

    public static TelephonyState phone(TelephonyState state, int validity) {
        if (!valid(validity) || state == null) {
            return new TelephonyState(DSICarplay.SIGNALSTRENGTH_0_BARS_NO_SERVICE,
                DSICarplay.REGISTRATIONSTATE_UNKNOWN, false, "");
        }
        return new TelephonyState(state.getSignalStrength(), state.getRegistrationStatus(),
            state.isAirplaneMode(), state.getMobileOperator());
    }

    public static CallState[] calls(CallState[] states, int validity) {
        if (!valid(validity) || states == null) {
            return new CallState[0];
        }
        CallState[] copied = new CallState[states.length];
        for (int i = 0; i < states.length; i++) {
            CallState state = states[i];
            if (state == null) {
                return new CallState[0];
            }
            copied[i] = new CallState(state.getPhoneNumber(), state.getCallerName(),
                state.getStatus(), state.getDirection(), state.getUniqueCallID());
        }
        return copied;
    }
}
