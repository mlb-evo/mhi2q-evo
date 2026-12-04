import com.luka.carplay.telephony.GatedPhoneService;
import com.luka.carplay.telephony.GatedPhoneListener;
import com.luka.carplay.bus.CarplayBus;
import de.audi.atip.interapp.combi.bap.phone.CombiBAPServicePhone;
import de.audi.atip.interapp.combi.bap.phone.CombiBAPServicePhoneListener;
import de.audi.atip.interapp.combi.bap.phone.data.*;
import org.dsi.ifc.carplay.CallState;
import java.lang.reflect.*;
import java.util.HashMap;

public final class PhoneClusterBridgeTest {
    private static final HashMap delivered = new HashMap();
    private static int stockAccepts;
    private static void check(boolean ok) { if (!ok) throw new AssertionError(); }
    private static Object[] last(String method) { return (Object[])delivered.get(method); }
    private static Object proxy(Class api) {
        return Proxy.newProxyInstance(api.getClassLoader(), new Class[]{api}, new InvocationHandler() {
            public Object invoke(Object p, Method m, Object[] args) {
                delivered.put(m.getName(), args);
                if (m.getName().equals("acceptCall")) stockAccepts++;
                return null;
            }
        });
    }
    private static void snapshot(GatedPhoneService gate, String method, String text) throws Exception {
        Method setter=GatedPhoneService.class.getDeclaredMethod(method,new Class[]{CarplayBus.Data.class});
        setter.setAccessible(true);
        byte[] bytes=text.getBytes("UTF-8");
        setter.invoke(gate,new Object[]{CarplayBus.parseText(bytes,bytes.length)});
    }
    public static void main(String[] args) throws Exception {
        CombiBAPServicePhone real=(CombiBAPServicePhone)proxy(CombiBAPServicePhone.class);
        GatedPhoneService gate=(GatedPhoneService)GatedPhoneService.wrap(real);
        check(GatedPhoneService.wrap(gate)==gate);
        CombiBAPServicePhoneListener listener=GatedPhoneListener.wrap(
            (CombiBAPServicePhoneListener)proxy(CombiBAPServicePhoneListener.class));
        gate.updateFsgSetup(FsgSetup.builder().setMobileConnectionType(3).build());
        listener.acceptCall();check(stockAccepts==1);
        gate.updateSignalQuality(80);
        gate.updateFSGOperationState(7,true,false);
        gate.updateFsgSetup(FsgSetup.builder().setMobileConnectionType(5).build());
        check(((FsgSetup)last("updateFsgSetup")[0]).getMobileConnectionType()==3);
        CallState[] calls={new CallState("+123","Alice",3,0,"call-a")};
        GatedPhoneService.onCarPlayCalls(calls);
        CombiBAPCallState[] states=(CombiBAPCallState[])last("updateCallStates")[0];
        check(states.length==7 && states[0]!=null && GatedPhoneService.dropStockPhoneKey(20));
        check(((CombiBAPCallInfo[])last("updateCallInfo")[0])[0]!=null);
        // Without a connected manager, a VC action fails and never reaches HFP.
        listener.acceptCall();check(stockAccepts==1 && ((Integer)last("acceptCallResult")[0]).intValue()==1);
        listener.hangupCall(0);check(((Integer)last("hangupCallResult")[0]).intValue()==1);
        check(GatedPhoneService.hasActiveCalls()); // no invented hangup watchdog
        snapshot(gate,"setLists","r.n:n:1\nr.0.a:s:+123\nr.0.b:s:Alice\nr.0.type:n:3\nr.0.ts:n:1700000000\nr.0.occ:n:2\nf.n:n:1\nf.0.a:s:+456\nf.0.b:s:Bob\n");
        CombiBAPCallStackEntry[] recents=(CombiBAPCallStackEntry[])last("updateCombinedNumbers")[0];
        check(recents.length==1 && recents[0].getTelNumber().equals("+123"));
        check(((CombiBAPFavoriteNumberEntry[])last("updateFavoriteList")[0]).length==1);
        check(((Integer)last("updateMissedCallIndication")[0]).intValue()==2);
        listener.resetMissedCallsIndicator();
        check(((Integer)last("updateMissedCallIndication")[0]).intValue()==0);
        snapshot(gate,"setComm","signal:n:4\nregistration:n:5\ncarrier:s:Carrier\nairplane:b:0\nbattery:n:70\n");
        check(((Integer)last("updateSignalQuality")[0]).intValue()==80);
        check(((Integer)last("updateRegisterState")[0]).intValue()==4);
        check(last("updateNetworkProvider")[1].equals("Carrier"));
        final String[] dialed=new String[1];
        GatedPhoneService.setCommands(new GatedPhoneService.Commands() {
            public void dial(String number) { dialed[0]=number; }
        });
        listener.dialNumberFromAdbEntry("", "Alice",recents[0]);check("+123".equals(dialed[0]));
        dialed[0]=null;listener.dialNumber("", "98765");check(dialed[0]==null);
        snapshot(gate,"setLists","r.n:n:0\nf.n:n:2\nf.0.a:s:+111\nf.0.b:s:Twin\nf.1.a:s:+222\nf.1.b:s:Twin\n");
        dialed[0]=null;listener.dialNumber("", "Twin");check(dialed[0]==null);
        GatedPhoneService.onCarPlayCalls(new CallState[0]);check(!GatedPhoneService.dropStockPhoneKey(20));
        gate.updateFsgSetup(FsgSetup.builder().setMobileConnectionType(3).build());
        check(((Integer)last("updateSignalQuality")[0]).intValue()==80);
        check(((Integer)last("updateFSGOperationState")[0]).intValue()==7);
        check(((Boolean)last("updateFSGOperationState")[1]).booleanValue());
        check(((CombiBAPCallStackEntry[])last("updateCombinedNumbers")[0]).length==0);
        listener.acceptCall();check(stockAccepts==2);
        GatedPhoneService.setCommands(null);
        System.out.println("VC Phone BAP: gate/stock replay, DSI calls, failed-command isolation, recents/favorites, missed reset, signal and dial PASS");
    }
}
