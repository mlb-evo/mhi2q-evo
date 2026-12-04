import java.lang.reflect.*;
import de.audi.atip.interapp.combi.bap.phone.data.CombiBAPCallStackEntry;
import de.audi.atip.interapp.combi.bap.data.CombiBAPArrayElement;
import de.audi.atip.interapp.phone.TelAdbEntryStruct;
import de.audi.app.phone.core.bap.telephone.BAPPropertyTelCombinedNumbers;
import de.audi.app.phone.core.state.IGlobalTelephoneStateStruct;
import de.audi.app.phone.core.callstacks.TelCallStacksUtils;
import de.vw.mib.bap.datatypes.ArrayHeader;
import de.vw.mib.bap.datatypes.BAPString;
import de.vw.mib.bap.generated.telephone.serializer.CombinedNumbers_Data;
import org.dsi.ifc.kombifastlist.DataCombinedNumbers;
import org.dsi.ifc.telephoneng.CallStackEntry;

/* Executes ORIGINAL firmware conversion code. No HU services, no patched classes.
 * Constructor bypass is restricted to stateless conversion methods on adapters;
 * it cannot validate OSGi, transport initialization, or the real instrument UI. */
public final class PhoneBapStockContractTest {
    private static boolean phoneReady, dialingPossible;
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }
    private static Object converter(String name) throws Exception {
        Class unsafeClass = Class.forName("sun.misc.Unsafe");
        Field f = unsafeClass.getDeclaredField("theUnsafe"); f.setAccessible(true);
        return unsafeClass.getMethod("allocateInstance", new Class[] {Class.class}).invoke(
            f.get(null), new Object[] {Class.forName(name)});
    }
    private static Object convert(Object adapter, CombiBAPCallStackEntry entry, boolean bap) throws Exception {
        Class[] signature = bap ? new Class[] {CombiBAPArrayElement.class, ArrayHeader.class}
                                : new Class[] {CombiBAPArrayElement.class};
        Method m = adapter.getClass().getDeclaredMethod("convertArrayElement", signature);
        m.setAccessible(true);
        return m.invoke(adapter, bap ? new Object[] {entry, new ArrayHeader()} : new Object[] {entry});
    }
    private static String repeat(String s, int count) {
        StringBuffer b = new StringBuffer();
        for (int i=0; i<count; ++i) b.append(s);
        return b.toString();
    }
    private static CallStackEntry source(int id, int type, int day) {
        CallStackEntry e = new CallStackEntry();
        e.clEntryID=id; e.clEntryType=type; e.clName="Fixture"; e.clNumber="+10000000000";
        e.clYear=2026; e.clMonth=9; e.clDay=(short)day; e.clHour=21; e.clMinute=24;
        return e;
    }
    public static void main(String[] args) throws Exception {
        IGlobalTelephoneStateStruct state = (IGlobalTelephoneStateStruct)Proxy.newProxyInstance(
            PhoneBapStockContractTest.class.getClassLoader(), new Class[] {IGlobalTelephoneStateStruct.class},
            new InvocationHandler() {
                public Object invoke(Object proxy, Method method, Object[] values) {
                    String n=method.getName();
                    if (n.equals("isPhoneReady")) return Boolean.valueOf(phoneReady);
                    if (n.equals("isDialingPossible")) return Boolean.valueOf(dialingPossible);
                    if (n.equals("isMailboxNumber") || n.equals("isInfoNumber") ||
                        n.equals("isEmergencyNumber") || n.equals("isBreakdownNumber")) return Boolean.FALSE;
                    throw new AssertionError("Unexpected state access: " + n);
                }
            });
        Class support=Class.forName("de.audi.app.phone.core.bap.telephone.BAPPropertyTelMobileServiceSupport");
        Method historyGate=support.getDeclaredMethod("isCombinedNumbersSupported",new Class[]{IGlobalTelephoneStateStruct.class});
        Method dialGate=support.getDeclaredMethod("isDialNumberSupported",new Class[]{IGlobalTelephoneStateStruct.class});
        historyGate.setAccessible(true); dialGate.setAccessible(true);
        check(!((Boolean)historyGate.invoke(null,new Object[]{null})).booleanValue(),"No history without state");
        check(!((Boolean)dialGate.invoke(null,new Object[]{null})).booleanValue(),"No dial without state");
        for(int flags=0;flags<4;flags++) {
            phoneReady=(flags&1)!=0; dialingPossible=(flags&2)!=0;
            check(((Boolean)historyGate.invoke(null,new Object[]{state})).booleanValue()==phoneReady,"History gate");
            check(((Boolean)dialGate.invoke(null,new Object[]{state})).booleanValue()==(phoneReady && dialingPossible),"Dial gate");
        }
        CallStackEntry[] input = {source(900,0,28), source(400,1,27), source(800,2,26), source(600,99,25)};
        CombiBAPCallStackEntry[] mapped = BAPPropertyTelCombinedNumbers.getBAPCallStackEntries(input,null,state);
        int[] modes={3,2,1,0};
        for(int i=0;i<mapped.length;i++) {
            check(mapped[i].getPosID()==i,"Position must not copy DSI record ID");
            check(mapped[i].getCallMode()==modes[i],"DSI/BAP call enum");
            check(mapped[i].getCallStackEntry()!=null,"Stock conversion owns ADB metadata");
            check(mapped[i].getYear()==2026,"Full year in shared object");
        }
        CallStackEntry undated = new CallStackEntry();
        CallStackEntry[] sorted = TelCallStacksUtils.createCombinedCallStack(
            new CallStackEntry[]{input[2]},new CallStackEntry[]{undated,input[0]},new CallStackEntry[]{input[1]});
        check(sorted.length==4 && sorted[0]==input[0] && sorted[1]==input[1] &&
              sorted[2]==input[2] && sorted[3]==undated,"Newest first, missing timestamp last");
        check(TelCallStacksUtils.createCombinedCallStack(null,null,null).length==0,"Empty lists");
        CombiBAPCallStackEntry shortEntry = new CombiBAPCallStackEntry(0,"Fixture","+10000000000",0,1);
        check(shortEntry.getCallStackEntry()!=null,"Short constructor creates default ADB object");
        CombiBAPCallStackEntry nullAdb = new CombiBAPCallStackEntry(0,"Fixture","+10000000000",0,1,
            (short)28,(short)9,(short)2026,(short)21,(short)24,(short)0,null);
        check(nullAdb.getCallStackEntry()==null,"Full constructor preserves explicit null ADB");
        Object bap = converter("de.audi.app.combi.bap.app.phone.list.CombinedNumbersListAdapterBAP");
        Object fast = converter("de.audi.app.combi.bap.app.phone.list.CombinedNumbersListAdapterFastList");
        CombinedNumbers_Data wire = (CombinedNumbers_Data)convert(bap,mapped[0],true);
        DataCombinedNumbers fastWire = (DataCombinedNumbers)convert(fast,mapped[0],false);
        check(wire.year==26 && fastWire.year==2026,"Transport-specific year");
        check(wire.callMode==3 && fastWire.callMode==3 && wire.getPos()==0,"Wire metadata");
        String longName=repeat("\u0416",70), longNumber="+"+repeat("1",45);
        CombiBAPCallStackEntry longEntry = new CombiBAPCallStackEntry(0,longName,longNumber,0,1);
        wire=(CombinedNumbers_Data)convert(bap,longEntry,true);
        fastWire=(DataCombinedNumbers)convert(fast,longEntry,false);
        check(wire.pbName.toString().getBytes("UTF-8").length<=99,"Name UTF-8 budget");
        check(wire.telNumber.toString().getBytes("UTF-8").length<=40,"Number UTF-8 budget");
        check(!wire.pbName.toString().equals(longEntry.getPbName()),"BAP name differs from managed list");
        check(!wire.telNumber.toString().equals(longEntry.getTelNumber()),"BAP number differs from managed list");
        check(fastWire.pbName.equals(longName) && fastWire.telNumber.equals(longNumber),"FastList keeps full strings");
        // Independent normalized stock fixture: no experimental receiver or bridge.
        String displayedName=new BAPString(100).setContent(longName).toString();
        CombiBAPCallStackEntry safe=new CombiBAPCallStackEntry(0,displayedName,"+10000000000",0,1);
        wire=(CombinedNumbers_Data)convert(bap,safe,true);
        fastWire=(DataCombinedNumbers)convert(fast,safe,false);
        check(wire.pbName.toString().equals(fastWire.pbName) && wire.pbName.toString().equals(safe.getPbName()),
            "Normalized stock name is identical across actual transports");
        check("+10000000000".equals(wire.telNumber.toString()) &&
            "+10000000000".equals(fastWire.telNumber),"Untruncated number survives both adapters");
        check(new BAPString(100).setContent("  Fixture  ").toString().equals("Fixture"),"Stock trims spaces");
        check(new BAPString(100).setContent((String)null).toString().equals(""),"Null string normalization");
        System.out.println("Stock P5092: capability gates, enums, positions, dates, sorting, constructor semantics and BAP/FastList string divergence passed");
    }
}
