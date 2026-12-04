import java.io.File;
import java.io.FileWriter;
import java.lang.reflect.*;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;
import jdk.internal.org.objectweb.asm.tree.analysis.*;
import com.luka.carplay.core.CarPlayFuelSearch;
import org.dsi.ifc.carplay.AppState;
import sun.misc.Unsafe;

public final class VehicleFuelSearchTest {
    static void check(boolean value, String label) {
        if (!value) throw new AssertionError(label);
    }
    private static final File lease = new File("/tmp/carplay-range-warning.lease");
    static void mode(int id, int owner) {
        mode(id, owner, 1);
    }
    static void mode(int id, int owner, int validity) {
        CarPlayFuelSearch.updateMode(new AppState[] {new AppState(id, owner, 0)}, validity);
    }
    static void lease(long issued) throws Exception {
        FileWriter out = new FileWriter(lease);
        try { out.write(Long.toString(issued) + "\n"); }
        finally { out.close(); }
    }
    public static void main(String[] args) throws Exception {
        // Independent P5092 wire values: navigation=2, device=2, main unit=1.
        mode(2, 2);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "disconnected callback");
        CarPlayFuelSearch.session(true);
        mode(1, 2);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "phone/audio is not guidance");
        mode(2, 2);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "session without RangeWarning");
        lease(System.currentTimeMillis() - 5000);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "expired lease");
        lease(System.currentTimeMillis());
        check(CarPlayFuelSearch.suppressNativeOffer(), "subscribed phone guidance");
        mode(2, 2, 0x81);
        check(CarPlayFuelSearch.suppressNativeOffer(), "valid confirmation snapshot");
        mode(2, 1, 0x81);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "confirmation switches to native");
        mode(2, 2, 0x81);
        mode(3, 1);
        check(CarPlayFuelSearch.suppressNativeOffer(), "partial speech update");
        CarPlayFuelSearch.updateMode(null, 0x80);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "invalidated mode");
        mode(2, 2);
        CarPlayFuelSearch.session(false);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "disconnect");
        CarPlayFuelSearch.session(true);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "reconnect clears old guidance");
        mode(2, 1);
        check(!CarPlayFuelSearch.suppressNativeOffer(), "native guidance");
        final byte[] bytes;
        try (JarFile stock = new JarFile(args[0])) {
            byte[] original = new ClassReader(stock.getInputStream(stock.getJarEntry(PatchVehicleFuelSearch.OWNER + ".class"))).b;
            bytes = PatchVehicleFuelSearch.patch(original);
            ClassNode type = new ClassNode();
            new ClassReader(bytes).accept(type, ClassReader.SKIP_FRAMES);
            check(type.version == Opcodes.V1_4, "Foundation class version");
            for (MethodNode method : type.methods)
                if ((method.access & (Opcodes.ACC_ABSTRACT | Opcodes.ACC_NATIVE)) == 0)
                    new Analyzer<BasicValue>(new BasicVerifier()).analyze(type.name, method);
            try { PatchVehicleFuelSearch.patch(bytes); throw new AssertionError("double patch"); }
            catch (IllegalArgumentException expected) { }
        }
        Class type = new ClassLoader(VehicleFuelSearchTest.class.getClassLoader()) {
            Class define() { return defineClass(PatchVehicleFuelSearch.OWNER.replace('/', '.'), bytes, 0, bytes.length); }
        }.define();
        Field field = Unsafe.class.getDeclaredField("theUnsafe");
        field.setAccessible(true);
        Object service = ((Unsafe)field.get(null)).allocateInstance(type);
        Method fuel = type.getDeclaredMethod("fuelLevelLow", new Class[] {Integer.TYPE});
        fuel.setAccessible(true);
        mode(2, 2);
        lease(System.currentTimeMillis());
        fuel.invoke(service, new Object[] {Integer.valueOf(1)});
        check(lease.delete(), "remove lease on subscription stop");
        try {
            fuel.invoke(service, new Object[] {Integer.valueOf(1)});
            throw new AssertionError("native policy was skipped");
        } catch (InvocationTargetException expected) {
            check(expected.getCause() instanceof NullPointerException, "stock body reached without initialized services");
        }
        System.out.println("Vehicle native fuel-search guard and RangeWarning lease: PASS");
    }
}
