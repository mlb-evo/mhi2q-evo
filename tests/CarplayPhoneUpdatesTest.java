import de.audi.app.terminalmode.dsi.carplay.CarplayPhoneUpdates;
import org.dsi.ifc.carplay.CallState;
import org.dsi.ifc.carplay.TelephonyState;

public final class CarplayPhoneUpdatesTest {
    private static final class DeferredDispatcher extends de.esolutions.fw.util.commons.job.DispatcherBase {
        Runnable pending;
        DeferredDispatcher() { super("phone-test", null, null, null); }
        public de.esolutions.fw.util.commons.job.Job execute(Object task) {
            pending = (Runnable)task;
            return null;
        }
        void deliver() { Runnable task = pending; pending = null; task.run(); }
    }
    private static final class QuietLog extends de.audi.atip.log.LogChannel {
        public void log(int level, String text, Object a, Object b, Object c, Object d,
                        long e, long f, long g, int flags, Throwable error) { }
        public void log(int level, int text, Object a, Object b, Object c, Object d,
                        long e, long f, long g, int flags, Throwable error) { }
    }
    private static void listenerDelivery() {
        final Object[] observed = new Object[5];
        de.audi.app.terminalmode.events.IEventBus bus =
            (de.audi.app.terminalmode.events.IEventBus)java.lang.reflect.Proxy.newProxyInstance(
                CarplayPhoneUpdatesTest.class.getClassLoader(),
                new Class[] {de.audi.app.terminalmode.events.IEventBus.class},
                new java.lang.reflect.InvocationHandler() {
                    public Object invoke(Object proxy, java.lang.reflect.Method method, Object[] args) {
                        if (method.getName().equals("updateCallState")) observed[0] = args[0];
                        if (method.getName().equals("updatePhoneState")) observed[1] = args[0];
                        if (method.getName().equals("updateNowPlayingData")) observed[2] = args[0];
                        if (method.getName().equals("updatePlaybackInfo")) observed[3] = args[0];
                        if (method.getName().equals("updatePlayPosition")) observed[4] = args[0];
                        return null;
                    }
                });
        DeferredDispatcher dispatcher = new DeferredDispatcher();
        de.audi.app.terminalmode.dsi.carplay.CarplayDSILifecycleController.DSICarplayListenerImpl listener =
            new de.audi.app.terminalmode.dsi.carplay.CarplayDSILifecycleController.DSICarplayListenerImpl(
                new QuietLog(), dispatcher, bus, null);
        try {
            final String[] phoneUrl = new String[1];
            Object phoneDsi = java.lang.reflect.Proxy.newProxyInstance(
                CarplayPhoneUpdatesTest.class.getClassLoader(),
                new Class[]{de.audi.app.terminalmode.dsi.carplay.DSICarplaySafe.class},
                new java.lang.reflect.InvocationHandler() {
                    public Object invoke(Object p, java.lang.reflect.Method m, Object[] a) {
                        if (m.getName().equals("requestUI2")) phoneUrl[0] = (String)a[0];
                        return null;
                    }
                });
            Class type = listener.getClass();
            java.lang.reflect.Field dsi = type.getDeclaredField("phoneDsi");
            dsi.setAccessible(true); dsi.set(listener, phoneDsi);
            java.lang.reflect.Method set = type.getDeclaredMethod("setPendingTelUrl", new Class[]{String.class});
            set.setAccessible(true);
            java.lang.reflect.Method owner = type.getDeclaredMethod("phoneScreenOwner", new Class[]{org.dsi.ifc.carplay.Resource[].class});
            owner.setAccessible(true);
            set.invoke(listener, new Object[]{"tel:+123"});
            owner.invoke(listener, new Object[]{new org.dsi.ifc.carplay.Resource[]{new org.dsi.ifc.carplay.Resource(2, 1)}});
            check(phoneUrl[0] == null);
            owner.invoke(listener, new Object[]{new org.dsi.ifc.carplay.Resource[]{new org.dsi.ifc.carplay.Resource(2, 2)}});
            check("tel:+123".equals(phoneUrl[0]));
            phoneUrl[0] = null;
            owner.invoke(listener, new Object[]{new org.dsi.ifc.carplay.Resource[]{new org.dsi.ifc.carplay.Resource(2, 2)}});
            check(phoneUrl[0] == null);
            set.invoke(listener, new Object[]{"tel:+456"});
            java.lang.reflect.Field at = type.getDeclaredField("pendingTelUrlAt");
            at.setAccessible(true); at.setLong(listener, System.currentTimeMillis() - 5001);
            owner.invoke(listener, new Object[]{new org.dsi.ifc.carplay.Resource[]{new org.dsi.ifc.carplay.Resource(2, 2)}});
            check(phoneUrl[0] == null);
            set.invoke(listener, new Object[]{"tel:+789"});
            java.lang.reflect.Method reset = type.getDeclaredMethod("resetPhoneUi", new Class[0]);
            reset.setAccessible(true); reset.invoke(listener, new Object[0]);
            check(dsi.get(listener) == null);
            owner.invoke(listener, new Object[]{new org.dsi.ifc.carplay.Resource[]{new org.dsi.ifc.carplay.Resource(2, 2)}});
            check(phoneUrl[0] == null);
        } catch (Exception error) { throw new AssertionError(error); }
        final int[] artwork = new int[2];
        final String[] artworkPath = new String[1];
        com.luka.carplay.coverart.CoverArt ca = com.luka.carplay.coverart.CoverArt.getInstance();
        com.luka.carplay.coverart.CoverArt.Callback callback = new com.luka.carplay.coverart.CoverArt.Callback() {
            public void onNewCoverArt(String path, int id) {
                artwork[0]++; artwork[1] = id; artworkPath[0] = path;
            }
        };
        ca.start(callback);
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(0, "cover.png"), 0x81);
        check(artwork[0] == 1 && ca.hasCoverArt() && ca.getArtId() == 0 && ca.getPath().equals("cover.png"));
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(0, "cover.png"), 1);
        check(artwork[0] == 1);
        listener.updateCoverArtUrl(null, 2);
        check(artwork[0] == 2 && artworkPath[0] == null && !ca.hasCoverArt());
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(-1, "cover.png"), 0x81);
        check(artwork[0] == 3 && artwork[1] == -1);
        ca.resetSession();
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(-1, "cover.png"), 1);
        check(artwork[0] == 4);
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(123, ""), 1);
        check(!ca.hasCoverArt() && artwork[0] == 5);
        ca.stop(callback);
        listener.updateCoverArtUrl(new org.dsi.ifc.global.ResourceLocator(123, "cover.png"), 1);
        check(!ca.hasCoverArt() && artwork[0] == 5);
        CallState[] calls = new CallState[] {new CallState("123", "Caller", 3, 0, "a")};
        listener.updateCallState(calls, 1);
        check(observed[0] == null && dispatcher.pending != null);
        calls[0] = null;
        dispatcher.deliver();
        de.audi.atip.utils.generics.GList events = (de.audi.atip.utils.generics.GList)observed[0];
        check(events.size() == 1);
        check(((de.audi.app.terminalmode.events.CallStateChangedEvent)events.get(0)).getUniqueCallID().equals("a"));
        listener.updateCallState(null, 2);
        dispatcher.deliver();
        check(((de.audi.atip.utils.generics.GList)observed[0]).size() == 0);
        listener.updateTelephonyState(new TelephonyState(5, 4, false, "Operator"), 1);
        check(observed[1] != null);
        Object previous = observed[1];
        listener.updateTelephonyState(null, 2);
        check(observed[1] != previous);
        // A new listener must clear a reused event bus even when its own cache is unknown.
        listener.updatePlayposition(0, 2);
        check(observed[4] != null);
        check(((de.audi.app.terminalmode.events.TrackPlayPositionEvent)observed[4]).getPlayTime() == -1);
        listener.updateNowPlayingData(new org.dsi.ifc.carplay.TrackData("T", 180000, "Album", "A", "G", "C"), 0x81);
        de.audi.app.terminalmode.events.TrackDataChangedEvent track =
            (de.audi.app.terminalmode.events.TrackDataChangedEvent)observed[2];
        check(track.getTitle().equals("T") && track.getDuration() == 180000 && track.getComposer().equals("C"));
        listener.updatePlaybackState(new org.dsi.ifc.carplay.PlaybackInfo(3, 2, 1, "P"), 0x81);
        check(((de.audi.app.terminalmode.events.PlaybackInfoChangedEvent)observed[3]).getState() ==
            de.audi.app.terminalmode.events.PlaybackInfoChangedEvent.PlaybackState.SEEKFORWARD);
        listener.updatePlaybackState(new org.dsi.ifc.carplay.PlaybackInfo(4, 2, 1, "P"), 1);
        check(((de.audi.app.terminalmode.events.PlaybackInfoChangedEvent)observed[3]).getState() ==
            de.audi.app.terminalmode.events.PlaybackInfoChangedEvent.PlaybackState.SEEKBACKWARD);
        listener.updatePlayposition(12345, 0x81);
        de.audi.app.terminalmode.events.TrackPlayPositionEvent position =
            (de.audi.app.terminalmode.events.TrackPlayPositionEvent)observed[4];
        check(position.getPlayTime() == 12 && position.getTotalTimeOfTrack() == 180);
        listener.updatePlayposition(0, 1);
        check(((de.audi.app.terminalmode.events.TrackPlayPositionEvent)observed[4]).getPlayTime() == 0);
        listener.updateNowPlayingData(null, 0x82);
        check(((de.audi.app.terminalmode.events.TrackDataChangedEvent)observed[2]).getTitle().equals(""));
        listener.updatePlaybackState(null, 2);
        check(((de.audi.app.terminalmode.events.PlaybackInfoChangedEvent)observed[3]).getState() ==
            de.audi.app.terminalmode.events.PlaybackInfoChangedEvent.PlaybackState.INVALID);
        listener.updatePlayposition(12345, 2);
        position = (de.audi.app.terminalmode.events.TrackPlayPositionEvent)observed[4];
        check(position.getPlayTime() == -1 && position.getTotalTimeOfTrack() == 0 && position.getTotalTimeStr().equals("-:-"));
    }

    private static void check(boolean condition) {
        if (!condition) throw new AssertionError();
    }
    public static void main(String[] args) {
        TelephonyState phone = new TelephonyState(5, 4, false, "Operator");
        TelephonyState confirmed = CarplayPhoneUpdates.phone(phone, 0x81);
        check(confirmed.getSignalStrength() == 5 && confirmed.getRegistrationStatus() == 4);
        check(confirmed != phone && confirmed.getMobileOperator().equals("Operator"));
        TelephonyState withdrawn = CarplayPhoneUpdates.phone(phone, 2);
        check(withdrawn.getSignalStrength() == 0 && withdrawn.getRegistrationStatus() == 0);
        check(withdrawn.getMobileOperator().equals(""));
        check(CarplayPhoneUpdates.phone(null, 1).getMobileOperator().equals(""));
        CallState original = new CallState("123", "Caller", 3, 0, "a");
        CallState[] calls = new CallState[] {original};
        CallState[] copied = CarplayPhoneUpdates.calls(calls, 0x81);
        check(copied != calls && copied[0] != original && copied[0].getStatus() == 3);
        calls[0] = null;
        check(copied[0].getPhoneNumber().equals("123"));
        check(CarplayPhoneUpdates.calls(copied, 2).length == 0);
        check(CarplayPhoneUpdates.calls(copied, 0x82).length == 0);
        check(CarplayPhoneUpdates.calls(null, 1).length == 0);
        check(CarplayPhoneUpdates.calls(calls, 1).length == 0);
        check(CarplayPhoneUpdates.calls(copied, 1)[0].getUniqueCallID().equals("a"));
        listenerDelivery();
        System.out.println("CarPlay phone/music/artwork callbacks: confirmations, ownership, seek, millisecond units and withdrawal PASS");
    }
}
