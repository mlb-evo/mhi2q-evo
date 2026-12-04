import java.io.*;
import java.lang.reflect.*;
import java.util.*;
import java.util.jar.*;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;
import jdk.internal.org.objectweb.asm.tree.analysis.*;
import jdk.internal.org.objectweb.asm.util.*;
import sun.misc.Unsafe;
import com.luka.carplay.core.PhoneReminderTransport;
import de.audi.atip.interapp.terminalmode.TerminalModeDevice;

/** Execute the patched stock predicates, and verify the complete patched classes. */
public final class PhoneReminderPatchTest implements Opcodes {
    public interface WlcApp { boolean isWLCInfoPopupEnabled(); }
    static int powerUpdates, timerStops;
    public static void powerUpdated() { powerUpdates++; }
    public static void timerStopped() { timerStops++; }
    static ClassNode parse(byte[] bytes) {
        ClassNode type = new ClassNode();
        new ClassReader(bytes).accept(type, ClassReader.SKIP_FRAMES);
        return type;
    }
    static byte[] bytes(JarFile jar, String owner) throws Exception {
        return new ClassReader(jar.getInputStream(jar.getJarEntry(owner + ".class"))).b;
    }
    static String trace(MethodNode method) {
        Textifier text = new Textifier();
        method.accept(new TraceMethodVisitor(text));
        StringWriter result = new StringWriter();
        text.print(new PrintWriter(result));
        return result.toString();
    }
    static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
    static void verify(String owner, byte[] original, byte[] patched) throws Exception {
        ClassNode before = parse(original), after = parse(patched);
        check(after.version == V1_4, "Foundation class version");
        int expectedAdded = owner.equals(PatchPhoneReminder.OWNER) ? 2 : 0;
        check(after.methods.size() == before.methods.size() + expectedAdded, "method ABI");
        check(after.fields.size() == before.fields.size() + (expectedAdded == 2 ? 1 : 0), "field ABI");
        Set<String> changes = new HashSet<String>();
        if (owner.equals(PatchPhoneReminder.OWNER)) Collections.addAll(changes,
            "isPopupReminderRequired", "isSoundReminderRequired", "init", "deinit");
        else if (owner.equals(PatchPhoneReminder.TM_LISTENER)) changes.add("updateActiveDeviceState");
        else if (owner.equals(PatchPhoneReminder.SI_LISTENER)) changes.add("updateDiscoveredDevices");
        else changes.add("deinit");
        for (int i = 0; i < before.methods.size(); i++) {
            MethodNode a = before.methods.get(i), b = after.methods.get(i);
            // ASM represents a pre-Java-5 Synthetic attribute with an internal
            // high bit. The JVM access flags and synthetic status are unchanged.
            check(a.name.equals(b.name) && a.desc.equals(b.desc) && (a.access & 0xffff) == (b.access & 0xffff),
                "method signature " + owner + "." + a.name + ": " + a.access + " -> " + b.access);
            if (!changes.contains(a.name)) check(trace(a).equals(trace(b)), "unexpected change: " + a.name);
            if (a.name.equals("isPopupReminderRequired") || a.name.equals("isSoundReminderRequired")) {
                MethodNode restored = parse(patched).methods.get(i);
                int replacements = 0;
                for (AbstractInsnNode n : restored.instructions.toArray()) {
                    if (!(n instanceof MethodInsnNode) || !PatchPhoneReminder.HELPER.equals(((MethodInsnNode)n).owner)) continue;
                    check(((MethodInsnNode)n).name.equals("isActiveUsb"), "wrong predicate helper");
                    FieldInsnNode field = (FieldInsnNode)n.getPrevious();
                    check(field.name.equals(PatchPhoneReminder.FIELD), "missing current device");
                    restored.instructions.set(field, new FieldInsnNode(GETFIELD, owner, "isTerminalModeActive", "Z"));
                    restored.instructions.remove(n);
                    replacements++;
                }
                check(replacements == 1 && trace(a).equals(trace(restored)), "PhoneBox/USB+HFP predicate changed");
            }
        }
        for (MethodNode m : after.methods)
            if ((m.access & (ACC_ABSTRACT | ACC_NATIVE)) == 0)
                new Analyzer<BasicValue>(new BasicVerifier()).analyze(owner, m);
        try { PatchPhoneReminder.patch(patched); throw new AssertionError("double patch accepted"); }
        catch (IllegalArgumentException expected) { }
        ClassNode changed = parse(original);
        changed.access ^= ACC_FINAL;
        ClassWriter writer = new ClassWriter(0);
        changed.accept(writer);
        try { PatchPhoneReminder.patch(writer.toByteArray()); throw new AssertionError("unreviewed firmware accepted"); }
        catch (IllegalArgumentException expected) { }
    }
    static void replaceWithSpy(ClassNode type, String name, String spy) {
        MethodNode method = PatchPhoneReminder.method(type, name, "()V");
        method.instructions.clear();
        method.tryCatchBlocks.clear();
        if (method.localVariables != null) method.localVariables.clear();
        if (spy != null) method.instructions.add(new MethodInsnNode(INVOKESTATIC,
            "PhoneReminderPatchTest", spy, "()V", false));
        method.instructions.add(new InsnNode(RETURN));
    }
    static void field(Object owner, String name, Object value) throws Exception {
        Field field = owner.getClass().getDeclaredField(name);
        field.setAccessible(true);
        field.set(owner, value);
    }
    static boolean predicate(Object owner, String name) throws Exception {
        Method method = owner.getClass().getDeclaredMethod(name);
        method.setAccessible(true);
        return ((Boolean)method.invoke(owner)).booleanValue();
    }
    static void runtime(byte[] patched) throws Exception {
        ClassNode fixture = parse(patched);
        // Stock logging/power/timer services need real HU infrastructure. Replace
        // only those boundaries; execute original PhoneBox and patched predicates.
        replaceWithSpy(fixture, "logState", null);
        replaceWithSpy(fixture, "updateExtendedPowerState", "powerUpdated");
        replaceWithSpy(fixture, "stopReminderPopupTimer", "timerStopped");
        // The reconstructed JAR omits optional swdiagnosis interfaces required
        // by the stock constructor/init. Keep only the tested methods/fields and
        // replace the WLC service interface at the boundary with one boolean.
        fixture.superName = "java/lang/Object";
        fixture.interfaces.clear();
        fixture.interfaces.add(PatchPhoneReminder.HELPER + "$Listener");
        Set<String> keptMethods = new HashSet<String>(Arrays.asList("isPhoneInPhoneBox",
            "isPopupReminderRequired", "isSoundReminderRequired", "logState", "updateExtendedPowerState",
            "stopReminderPopupTimer", PatchPhoneReminder.SETTER, PatchPhoneReminder.REFRESH));
        for (Iterator<MethodNode> it = fixture.methods.iterator(); it.hasNext();)
            if (!keptMethods.contains(it.next().name)) it.remove();
        Set<String> keptFields = new HashSet<String>(Arrays.asList("chargingInfo", "isDeviceConnectedViaUsbAndBT",
            "isPopupReminderShowing", "wlcApp", PatchPhoneReminder.FIELD));
        for (Iterator<FieldNode> it = fixture.fields.iterator(); it.hasNext();) {
            FieldNode field = it.next();
            if (!keptFields.contains(field.name)) it.remove();
            else if (field.name.equals("wlcApp")) field.desc = "LPhoneReminderPatchTest$WlcApp;";
        }
        for (MethodNode method : fixture.methods) for (AbstractInsnNode n : method.instructions.toArray()) {
            if (n instanceof FieldInsnNode && ((FieldInsnNode)n).name.equals("wlcApp"))
                ((FieldInsnNode)n).desc = "LPhoneReminderPatchTest$WlcApp;";
            if (n instanceof MethodInsnNode && ((MethodInsnNode)n).name.equals("isWLCInfoPopupEnabled"))
                ((MethodInsnNode)n).owner = "PhoneReminderPatchTest$WlcApp";
        }
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        fixture.accept(writer);
        final byte[] runtimeBytes = writer.toByteArray();
        ClassLoader loader = new ClassLoader(PhoneReminderPatchTest.class.getClassLoader()) {
            protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
                if (!name.equals(PatchPhoneReminder.OWNER.replace('/', '.'))) return super.loadClass(name, resolve);
                Class<?> type = findLoadedClass(name);
                if (type == null) type = defineClass(name, runtimeBytes, 0, runtimeBytes.length);
                if (resolve) resolveClass(type);
                return type;
            }
        };
        Class<?> type = loader.loadClass(PatchPhoneReminder.OWNER.replace('/', '.'));
        Field unsafeField = Unsafe.class.getDeclaredField("theUnsafe");
        unsafeField.setAccessible(true);
        Object owner = ((Unsafe)unsafeField.get(null)).allocateInstance(type);
        Field appField = type.getDeclaredField("wlcApp");
        final boolean[] popupEnabled = {true};
        Object app = Proxy.newProxyInstance(loader, new Class<?>[] {appField.getType()}, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if (method.getName().equals("isWLCInfoPopupEnabled")) return Boolean.valueOf(popupEnabled[0]);
                throw new AssertionError("Unexpected WLC call " + method);
            }
        });
        field(owner, "wlcApp", app);
        Method setDevice = type.getMethod(PatchPhoneReminder.SETTER, TerminalModeDevice.class);
        // Literal captured enum vectors: OFF/EMPTY/NONWLC=0/1/2,
        // WLCFOD/WLCHARGE/WLCFULL=3/4/5. Test both stock predicates.
        for (int charging = 0; charging <= 5; charging++) {
            for (int bt = 0; bt <= 1; bt++) {
                for (int transport = 0; transport <= 2; transport++) {
                    PhoneReminderTransportTest.snapshot(PhoneReminderTransportTest.physical("a", transport), null);
                    for (int active = 0; active <= 1; active++) {
                        setDevice.invoke(owner, PhoneReminderTransportTest.phone("a", active == 1));
                        field(owner, "chargingInfo", Integer.valueOf(charging));
                        field(owner, "isDeviceConnectedViaUsbAndBT", Boolean.valueOf(bt == 1));
                        boolean expected = charging >= 3 || bt == 1 || (transport == 1 && active == 1);
                        for (int enabled = 0; enabled <= 1; enabled++) {
                            popupEnabled[0] = enabled == 1;
                            check(predicate(owner, "isPopupReminderRequired") == (expected && popupEnabled[0]), "popup matrix");
                            check(predicate(owner, "isSoundReminderRequired") == expected, "sound matrix");
                        }
                    }
                }
            }
        }
        popupEnabled[0] = true;
        field(owner, "chargingInfo", Integer.valueOf(1));
        field(owner, "isDeviceConnectedViaUsbAndBT", Boolean.FALSE);
        setDevice.invoke(owner, PhoneReminderTransportTest.phone("a", true));
        PhoneReminderTransport.addListener((PhoneReminderTransport.Listener)owner);
        int updates = powerUpdates;
        PhoneReminderTransportTest.snapshot(PhoneReminderTransportTest.physical("a", 2), null);
        check(powerUpdates == updates + 1 && !predicate(owner, "isSoundReminderRequired"), "transport change refreshes EPS");
        field(owner, "isPopupReminderShowing", Boolean.TRUE);
        int stops = timerStops;
        PhoneReminderTransportTest.snapshot(PhoneReminderTransportTest.physical("a", 1), null);
        check(timerStops == stops, "USB popup retained");
        PhoneReminderTransportTest.snapshot(PhoneReminderTransportTest.physical("a", 2), null);
        check(timerStops == stops + 1, "wireless popup timer stopped");
        field(owner, "chargingInfo", Integer.valueOf(4));
        stops = timerStops;
        PhoneReminderTransport.clearDevices();
        check(timerStops == stops && predicate(owner, "isSoundReminderRequired"), "PhoneBox preserved during loss");
        PhoneReminderTransport.removeListener((PhoneReminderTransport.Listener)owner);
    }
    public static void main(String[] args) throws Exception {
        try (JarFile jar = new JarFile(args[0])) {
            for (String owner : new String[] {PatchPhoneReminder.OWNER, PatchPhoneReminder.TM_LISTENER,
                    PatchPhoneReminder.SI_LISTENER, PatchPhoneReminder.MANAGER}) {
                byte[] original = bytes(jar, owner), patched = PatchPhoneReminder.patch(original);
                verify(owner, original, patched);
                if (owner.equals(PatchPhoneReminder.OWNER)) runtime(patched);
            }
        }
        System.out.println("Phone reminder patch: PASS (stock predicate matrix, EPS, timer, bytecode verification)");
    }
}
