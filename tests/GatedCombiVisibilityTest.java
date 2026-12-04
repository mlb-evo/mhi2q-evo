import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import com.luka.carplay.rgd.GatedCombiService;
import de.audi.atip.interapp.combi.bap.navi.CombiBAPServiceNavi;

public final class GatedCombiVisibilityTest implements InvocationHandler {
    private boolean main;
    private boolean supplementary;
    private int writes;
    private int distanceWrites;

    public Object invoke(Object proxy, Method method, Object[] args) {
        if (method.getName().equals("updateMapVisibility")) {
            main = ((Boolean) args[0]).booleanValue();
            supplementary = ((Boolean) args[1]).booleanValue();
            writes++;
        } else if (method.getName().equals("updateDistanceToNextManeuver")) {
            distanceWrites++;
        }
        return null;
    }

    private void expect(boolean a, boolean b, String context) {
        if (main != a || supplementary != b) throw new AssertionError(context);
    }

    public static void main(String[] args) {
        GatedCombiVisibilityTest recorder = new GatedCombiVisibilityTest();
        CombiBAPServiceNavi service = (CombiBAPServiceNavi) Proxy.newProxyInstance(
            CombiBAPServiceNavi.class.getClassLoader(),
            new Class[] { CombiBAPServiceNavi.class }, recorder);
        GatedCombiService gate = new GatedCombiService(service);
        gate.setSupplementaryMapHidden(true);
        if (recorder.writes != 0) throw new AssertionError("invented main-map state");
        gate.updateMapVisibility(true, true);
        recorder.expect(true, false, "full must hide frame only");
        gate.updateMapVisibility(false, true);
        recorder.expect(false, false, "main-map off must pass through");
        gate.updateMapVisibility(true, true);
        gate.setSupplementaryMapHidden(false);
        recorder.expect(true, true, "small restores frame without a stock delta");
        gate.setSupplementaryMapHidden(true);
        recorder.expect(true, false, "return to full");
        gate.updateMapVisibility(true, true);
        recorder.expect(true, false, "stock refresh must not reopen frame");
        gate.setSupplementaryMapHidden(false);
        recorder.expect(true, true, "release restores stock visibility");
        gate.setSupplementaryMapHidden(true);
        gate.updateMapVisibility(true, false);
        gate.setSupplementaryMapHidden(false);
        recorder.expect(true, false, "restore latest stock request, not stale visible");
        gate.setSupplementaryMapHidden(true);
        gate.updateDistanceToNextManeuver(500, 0, false, 0);
        if (recorder.distanceWrites != 1) throw new AssertionError("frame gate blocked route data");
        System.out.println("GatedCombiVisibilityTest: PASS");
    }
}
