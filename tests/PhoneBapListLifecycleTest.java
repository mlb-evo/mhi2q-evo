import java.lang.reflect.Field;
import java.util.ArrayList;
import de.audi.app.bap.fw.arrays.*;
import de.audi.app.combi.bap.app.phone.list.CombinedNumbersListHandler;
import de.audi.atip.interapp.combi.bap.data.CombiBAPArrayElement;
import de.audi.atip.interapp.combi.bap.phone.data.CombiBAPCallStackEntry;
import de.audi.atip.log.LogChannel;
import de.vw.mib.bap.datatypes.ArrayHeader;

/** Runs original managed-list methods with captured adapter calls. Constructor
 * bypass replaces only OSGi/module setup; this does not exercise a real BAP bus,
 * adapter serialization, service registration or the instrument cluster. */
public final class PhoneBapListLifecycleTest {
    private static final class SilentLog extends LogChannel {
        public void log(int l,String s,Object a,Object b,Object c,Object d,
                        long x,long y,long z,int f,Throwable t) { }
        public void log(int l,int s,Object a,Object b,Object c,Object d,
                        long x,long y,long z,int f,Throwable t) { }
    }
    private static final class Capture implements IListAdapter {
        int changed, responses;
        GetArrayIndication request;
        CombiBAPArrayElement[] rows;
        public IArrayHeader createArrayHeader() { return new ArrayHeaderBAP(); }
        public boolean sendFullRangeUpdate() { ++changed; return true; }
        public boolean isSpontaneousStatusRequestSupported() { return false; }
        public void sendStatusRequest(GetArrayIndication r,CombiBAPArrayElement[] data) {
            ++responses; request=r; rows=data;
        }
        public void sendChangedArrayRequest(ListDelta delta) {
            throw new AssertionError("CombinedNumbers must use full-range notifications");
        }
    }
    private static void check(boolean b,String why) { if(!b) throw new AssertionError(why); }
    private static void set(Object object,Class type,String name,Object value) throws Exception {
        Field f=type.getDeclaredField(name); f.setAccessible(true); f.set(object,value);
    }
    static CombinedNumbersListHandler handler() throws Exception {
        Class unsafe=Class.forName("sun.misc.Unsafe");
        Field f=unsafe.getDeclaredField("theUnsafe"); f.setAccessible(true);
        CombinedNumbersListHandler h=(CombinedNumbersListHandler)unsafe.getMethod(
            "allocateInstance",new Class[]{Class.class}).invoke(f.get(null),
            new Object[]{CombinedNumbersListHandler.class});
        // Same initial list/adapter state as the stock constructors. No module
        // is supplied: any accidental service-dependent path fails the test.
        set(h,AbstractArrayHandler.class,"logChannel",new SilentLog());
        set(h,AbstractArrayHandler.class,"className","CombinedNumbersListHandler");
        set(h,AbstractArrayHandler.class,"listAdapters",new ArrayList());
        set(h,AbstractManagedListHandler.class,"list",new CombiBAPArrayElement[0]);
        return h;
    }
    private static void request(CombinedNumbersListHandler h,Capture a,Capture b,
                                int start,int count,boolean backward,int[] positions) {
        ArrayHeader header=new ArrayHeader(); header.start=start; header.elements=count;
        header.mode.arrayDirectionIsBackward=backward;
        GetArrayIndication q=new GetArrayIndication(2,17,new ArrayHeaderBAP(header));
        int before=a.responses;
        h.requestListElements(q);
        check(a.responses==before+1 && b.responses==a.responses,"Adapter fanout");
        check(a.request==q && b.request==q,"Preserve request/ASG/transaction");
        check(a.rows.length==positions.length && b.rows.length==positions.length,"Page size");
        for(int i=0;i<positions.length;i++) {
            check(a.rows[i].getPosID()==positions[i],"Page order");
            check(a.rows[i]==b.rows[i],"Same snapshot for both adapters");
        }
        h.responseListElements(18,new CombiBAPArrayElement[0]);
        h.responseListElements(17,new CombiBAPArrayElement[0]);
        check(a.responses==before+1,"Completed request must not accept late response");
    }
    public static void main(String[] args) throws Exception {
        CombinedNumbersListHandler h=handler(); Capture a=new Capture(), b=new Capture();
        h.addListAdapter(a); h.addListAdapter(b);
        h.updateList(new CombiBAPCallStackEntry[0]);
        check(a.changed==0 && b.changed==0,"Empty to empty is silent");
        // Exercise the stock list directly with independent BAP fixtures.
        CombiBAPCallStackEntry[] exported=new CombiBAPCallStackEntry[64];
        for(int i=0;i<exported.length;i++) exported[i]=new CombiBAPCallStackEntry(
            i,"Synthetic "+i,"+10000000000",0,i%4);
        h.updateList(exported);
        check(a.changed==1 && b.changed==1 && h.getNumberOfElements()==64,"Fill and notify");
        check(h.getManagedList()==exported,"Stock retains the supplied array");
        request(h,a,b,0,3,false,new int[]{0,1,2});
        request(h,a,b,62,5,false,new int[]{62,63});
        request(h,a,b,63,3,true,new int[]{63,62,61});
        request(h,a,b,64,1,false,new int[0]);
        check(h.getArrayElement(63)==exported[63] && h.getArrayElement(64)==null,"ID lookup bounds");
        h.updateList((CombiBAPCallStackEntry[])exported.clone());
        check(a.changed==2 && b.changed==2,"Identical nonempty content still notifies");
        h.updateList(new CombiBAPCallStackEntry[]{
            new CombiBAPCallStackEntry(0,"Synthetic 8","+10000000000",0,0)});
        check(a.changed==3 && h.getNumberOfElements()==1,"Replacement shrinks list");
        request(h,a,b,0,5,false,new int[]{0});
        check(((CombiBAPCallStackEntry)a.rows[0]).getPbName().equals("Synthetic 8"),"Replacement content");
        h.updateList(new CombiBAPCallStackEntry[0]);
        check(a.changed==4 && b.changed==4 && h.getNumberOfElements()==0,"Session end clears stock list");
        request(h,a,b,0,5,false,new int[0]);
        check(h.getArrayElement(0)==null,"No stale lookup after clear");
        h.updateList(new CombiBAPCallStackEntry[0]); check(a.changed==4,"Repeated clear is silent");
        try { h.updateList(null); throw new AssertionError("Stock accepted null"); }
        catch(NullPointerException expected) { }
        check(h.getNumberOfElements()==0 && a.changed==4,"Null is not an alternative clear operation");
        System.out.println("Stock managed history: fill/replace/clear, forward/backward pages, bounds, " +
            "adapter fanout, transaction completion and snapshot ownership passed");
    }
}
