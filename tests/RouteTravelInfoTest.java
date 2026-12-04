package com.luka.carplay.rgd;

import java.lang.reflect.*;
import com.luka.carplay.bus.CarplayBus;
import com.luka.carplay.framework.HuTime;
import de.audi.atip.interapp.combi.bap.navi.CombiBAPServiceNavi;

/** Exercise the real parser and BAP boundary, including partial updates/replay. */
public final class RouteTravelInfoTest {
    static String position, turnTo, signPost;
    static long arrival;
    static int timeType;
    static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }
    static void set(BAPBridge bridge, String name, Object value) throws Exception {
        Field f = BAPBridge.class.getDeclaredField(name);
        f.setAccessible(true);
        f.set(bridge, value);
    }
    static void parse(RouteGuidance rg, String text) throws Exception {
        Method m = RouteGuidance.class.getDeclaredMethod("parse", new Class[]{CarplayBus.Data.class});
        m.setAccessible(true);
        byte[] bytes = text.getBytes("UTF-8");
        m.invoke(rg, new Object[]{CarplayBus.parseText(bytes, bytes.length)});
    }
    public static void main(String[] args) throws Exception {
        RouteGuidance rg = new RouteGuidance();
        Field f = RouteGuidance.class.getDeclaredField("state");
        f.setAccessible(true);
        RouteGuidance.State state = (RouteGuidance.State)f.get(rg);
        CombiBAPServiceNavi service = (CombiBAPServiceNavi)Proxy.newProxyInstance(
            RouteTravelInfoTest.class.getClassLoader(), new Class[]{CombiBAPServiceNavi.class},
            new InvocationHandler() {
                public Object invoke(Object proxy, Method method, Object[] values) {
                    String name = method.getName();
                    if (name.equals("updateCurrentPositionInfo")) position = (String)values[0];
                    if (name.equals("updateTurnToInfo")) {
                        turnTo = (String)values[0]; signPost = (String)values[1];
                    }
                    if (name.equals("updateTimeToDestination")) {
                        timeType = ((Integer)values[0]).intValue();
                        arrival = ((Long)values[2]).longValue();
                    }
                    return null;
                }
            });
        BAPBridge bridge = new BAPBridge();
        set(bridge, "appConnectorNavi", service);
        set(bridge, "initialized", Boolean.TRUE);
        set(bridge, "bapSessionStarted", Boolean.TRUE);
        parse(rg, "route_generation:n:1\nroute_state:n:1\ncurrent_road:s:Brivibas iela\n"
            + "eta_seconds:n:2208988800\ntime_remaining_seconds:n:2700\n"
            + "maneuver_count:n:1\nmaneuver_list:s:0\nm0_full:n:1\nm0_ver:n:1\n"
            + "m0_type:n:2\nm0_after_road:s:Stabu iela\nm0_exit_info:s:Centre\n");
        check(state.etaSeconds == 2208988800L, "64-bit ETA lost in Java parser");
        check(bridge.refreshInfoPresentation(state, 0), "initial presentation failed");
        check("Brivibas iela".equals(position), "next turn displaced current road");
        check("Stabu iela".equals(turnTo) && "Centre".equals(signPost), "turn/signpost lost");
        long expected = HuTime.convertUtcToLocalMs(2208988800000L) / 1000L;
        check(timeType == 1 && arrival == expected, "absolute ETA not sent to native clock");
        check(bridge.refreshInfoPresentation(state, 1), "summary failed");
        check(!"Brivibas iela".equals(position) && "Stabu iela".equals(turnTo),
            "summary must retain independent next turn");
        check(timeType == 1 && arrival == expected, "summary blanked native ETA");
        state.dirtyMask = 0;
        parse(rg, "current_road:s:Terbatas iela\n");
        check(bridge.refreshInfoPresentation(state, 0), "road delta failed");
        check("Terbatas iela".equals(position) && "Stabu iela".equals(turnTo)
            && arrival == expected, "road delta lost cached turn or ETA");
        parse(rg, "route_generation:n:2\nroute_state:n:1\ncurrent_road:s:New route\n");
        check(bridge.refreshInfoPresentation(state, 0), "new generation failed");
        check("New route".equals(position) && "".equals(turnTo) && "".equals(signPost)
            && arrival == -1L, "previous route text/ETA leaked into new generation");
        state.dirtyMask = 0;
        parse(rg, "time_remaining_seconds:n:2700\n");
        long before = BAPBridge.getUtcMillis() / 1000L;
        check(bridge.refreshInfoPresentation(state, 0), "remaining-time fallback failed");
        long after = BAPBridge.getUtcMillis() / 1000L;
        long earliest = HuTime.convertUtcToLocalMs((before + 2700L) * 1000L) / 1000L;
        long latest = HuTime.convertUtcToLocalMs((after + 2700L) * 1000L) / 1000L;
        check(timeType == 1 && arrival >= earliest - 1L && arrival <= latest,
            "remaining duration was sent instead of absolute arrival");
        System.out.println("Route travel info: separate road/turn/signpost, 64-bit ETA, toggle, delta and generation passed");
    }
}
