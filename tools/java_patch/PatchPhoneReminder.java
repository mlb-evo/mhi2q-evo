import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Preserve stock PhoneBox/USB+HFP policy, gate TerminalMode on physical USB. */
public final class PatchPhoneReminder implements Opcodes {
    static final String OWNER = "de/audi/app/wirelesscharging/core/ReminderPopupHandler";
    static final String TM_LISTENER = OWNER + "$ReminderTMUpdateListener";
    static final String MANAGER = "de/audi/app/terminalmode/device/DeviceManager";
    static final String SI_LISTENER = MANAGER + "$SMIControllerListener";
    static final String HELPER = "com/luka/carplay/core/PhoneReminderTransport";
    static final String DEVICE_DESC = "Lde/audi/atip/interapp/terminalmode/TerminalModeDevice;";
    static final String FIELD = "phoneReminderDevice";
    static final String SETTER = "setPhoneReminderDevice";
    static final String REFRESH = "phoneReminderTransportChanged";

    static MethodNode method(ClassNode type, String name, String desc) {
        MethodNode found = null;
        for (MethodNode m : type.methods) if (name.equals(m.name) && desc.equals(m.desc)) {
            if (found != null) throw new IllegalArgumentException("Duplicate " + name);
            found = m;
        }
        if (found == null || (found.access & (ACC_STATIC | ACC_ABSTRACT | ACC_NATIVE)) != 0)
            throw new IllegalArgumentException("Unsupported method " + type.name + "." + name);
        return found;
    }

    static InsnList listenerCall(String name) {
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ALOAD, 0));
        code.add(new MethodInsnNode(INVOKESTATIC, HELPER, name, "(L" + HELPER + "$Listener;)V", false));
        return code;
    }

    public static byte[] patch(byte[] original) {
        ClassNode type = new ClassNode(ASM5);
        new ClassReader(original).accept(type, ClassReader.SKIP_FRAMES);
        String expected;
        if (OWNER.equals(type.name)) expected = "cb7272dc3ec37f83df1c3ff85c340320edaac6188cae7f39d3089960db41179b";
        else if (TM_LISTENER.equals(type.name)) expected = "7bc52d24c22b05707f951a40025ce1192e77e00de25fbe1467dec78640b57732";
        else if (SI_LISTENER.equals(type.name)) expected = "5c7b4c8fa780daee91e2bfc5f40c0e2a16ea8b09d22a8828ec734835ac78a917";
        else if (MANAGER.equals(type.name)) expected = "481091ce886956b618724d3aedd6c02f8eb3f4c30de1e7bcf24c7987a99f17a9";
        else throw new IllegalArgumentException("Unsupported reminder class " + type.name);
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(original);
            StringBuilder hex = new StringBuilder();
            for (byte value : digest) hex.append(String.format("%02x", value & 255));
            if (!expected.equals(hex.toString())) throw new IllegalArgumentException("Unreviewed P5092 class " + type.name);
        } catch (java.security.NoSuchAlgorithmException failure) {
            throw new IllegalStateException(failure);
        }
        if (type.version > V1_5) throw new IllegalArgumentException("Unsupported class version");
        for (MethodNode m : type.methods) {
            if (SETTER.equals(m.name) || REFRESH.equals(m.name))
                throw new IllegalArgumentException("Already patched");
            for (AbstractInsnNode n : m.instructions.toArray())
                if (n instanceof MethodInsnNode && HELPER.equals(((MethodInsnNode)n).owner))
                    throw new IllegalArgumentException("Already patched");
        }
        if (OWNER.equals(type.name)) {
            for (FieldNode field : type.fields)
                if (FIELD.equals(field.name)) throw new IllegalArgumentException("Field collision");
            type.fields.add(new FieldNode(ACC_PRIVATE | ACC_VOLATILE, FIELD, DEVICE_DESC, null, null));
            type.interfaces.add(HELPER + "$Listener");
            for (String name : new String[] {"isPopupReminderRequired", "isSoundReminderRequired"}) {
                MethodNode m = method(type, name, "()Z");
                int count = 0;
                for (AbstractInsnNode n : m.instructions.toArray()) {
                    if (!(n instanceof FieldInsnNode)) continue;
                    FieldInsnNode field = (FieldInsnNode)n;
                    if (field.getOpcode() == GETFIELD && OWNER.equals(field.owner)
                            && "isTerminalModeActive".equals(field.name) && "Z".equals(field.desc)) {
                        AbstractInsnNode replacement = new FieldInsnNode(GETFIELD, OWNER, FIELD, DEVICE_DESC);
                        m.instructions.set(n, replacement);
                        m.instructions.insert(replacement, new MethodInsnNode(INVOKESTATIC, HELPER,
                            "isActiveUsb", "(" + DEVICE_DESC + ")Z", false));
                        count++;
                    }
                }
                if (count != 1) throw new IllegalArgumentException("Unexpected reminder predicate " + name);
            }
            MethodNode setter = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, SETTER,
                "(" + DEVICE_DESC + ")V", null, null);
            setter.instructions.add(new VarInsnNode(ALOAD, 0));
            setter.instructions.add(new VarInsnNode(ALOAD, 1));
            setter.instructions.add(new FieldInsnNode(PUTFIELD, OWNER, FIELD, DEVICE_DESC));
            setter.instructions.add(new InsnNode(RETURN));
            type.methods.add(setter);
            MethodNode refresh = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, REFRESH, "()V", null, null);
            LabelNode update = new LabelNode(), done = new LabelNode();
            refresh.instructions.add(new VarInsnNode(ALOAD, 0));
            refresh.instructions.add(new FieldInsnNode(GETFIELD, OWNER, "isPopupReminderShowing", "Z"));
            refresh.instructions.add(new JumpInsnNode(IFEQ, update));
            refresh.instructions.add(new VarInsnNode(ALOAD, 0));
            refresh.instructions.add(new MethodInsnNode(INVOKESPECIAL, OWNER, "isPopupReminderRequired", "()Z", false));
            refresh.instructions.add(new JumpInsnNode(IFNE, done));
            refresh.instructions.add(new VarInsnNode(ALOAD, 0));
            refresh.instructions.add(new MethodInsnNode(INVOKESPECIAL, OWNER, "stopReminderPopupTimer", "()V", false));
            refresh.instructions.add(new JumpInsnNode(GOTO, done));
            refresh.instructions.add(update);
            refresh.instructions.add(new VarInsnNode(ALOAD, 0));
            refresh.instructions.add(new MethodInsnNode(INVOKESPECIAL, OWNER, "updateExtendedPowerState", "()V", false));
            refresh.instructions.add(done);
            refresh.instructions.add(new InsnNode(RETURN));
            type.methods.add(refresh);
            MethodNode init = method(type, "init", "()V");
            for (AbstractInsnNode n : init.instructions.toArray())
                if (n.getOpcode() == RETURN) init.instructions.insertBefore(n, listenerCall("addListener"));
            MethodNode deinit = method(type, "deinit", "()V");
            InsnList cleanup = listenerCall("removeListener");
            cleanup.add(new VarInsnNode(ALOAD, 0));
            cleanup.add(new InsnNode(ACONST_NULL));
            cleanup.add(new FieldInsnNode(PUTFIELD, OWNER, FIELD, DEVICE_DESC));
            deinit.instructions.insert(cleanup);
        } else if (TM_LISTENER.equals(type.name)) {
            MethodNode update = method(type, "updateActiveDeviceState", "(" + DEVICE_DESC + ")V");
            InsnList code = new InsnList();
            code.add(new VarInsnNode(ALOAD, 0));
            code.add(new FieldInsnNode(GETFIELD, TM_LISTENER, "this$0", "L" + OWNER + ";"));
            code.add(new VarInsnNode(ALOAD, 1));
            code.add(new MethodInsnNode(INVOKEVIRTUAL, OWNER, SETTER, "(" + DEVICE_DESC + ")V", false));
            update.instructions.insert(code);
            for (AbstractInsnNode n : update.instructions.toArray()) if (n.getOpcode() == RETURN) {
                InsnList refresh = new InsnList();
                refresh.add(new VarInsnNode(ALOAD, 0));
                refresh.add(new FieldInsnNode(GETFIELD, TM_LISTENER, "this$0", "L" + OWNER + ";"));
                refresh.add(new MethodInsnNode(INVOKEVIRTUAL, OWNER, REFRESH, "()V", false));
                update.instructions.insertBefore(n, refresh);
            }
        } else if (SI_LISTENER.equals(type.name)) {
            MethodNode update = method(type, "updateDiscoveredDevices", "(Lde/audi/atip/utils/generics/GList;)V");
            InsnList code = new InsnList();
            code.add(new VarInsnNode(ALOAD, 1));
            code.add(new MethodInsnNode(INVOKESTATIC, HELPER, "updateDevices",
                "(Lde/audi/atip/utils/generics/GList;)V", false));
            update.instructions.insert(code);
        } else if (MANAGER.equals(type.name)) {
            method(type, "deinit", "()V").instructions.insert(new MethodInsnNode(INVOKESTATIC,
                HELPER, "clearDevices", "()V", false));
        } else throw new IllegalArgumentException("Unsupported reminder class " + type.name);
        type.version = V1_4;
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        type.accept(writer);
        return writer.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 3 && "--verify".equals(args[0])) {
            try (JarFile stock = new JarFile(args[1]); JarFile output = new JarFile(args[2])) {
                for (String owner : new String[] {OWNER, TM_LISTENER, SI_LISTENER, MANAGER}) {
                    if (output.getJarEntry(owner + ".class") == null)
                        throw new IllegalArgumentException("Missing packaged class " + owner);
                    byte[] expected = patch(new ClassReader(stock.getInputStream(stock.getJarEntry(owner + ".class"))).b);
                    byte[] actual = new ClassReader(output.getInputStream(output.getJarEntry(owner + ".class"))).b;
                    if (!java.util.Arrays.equals(expected, actual))
                        throw new IllegalArgumentException("Packaged reminder patch differs " + owner);
                }
                for (String owner : new String[] {HELPER, HELPER + "$Listener"}) {
                    if (output.getJarEntry(owner + ".class") == null)
                        throw new IllegalArgumentException("Missing packaged helper " + owner);
                    ClassNode type = new ClassNode();
                    new ClassReader(output.getInputStream(output.getJarEntry(owner + ".class"))).accept(type, 0);
                    if (type.version != V1_4) throw new IllegalArgumentException("Helper class version");
                }
            }
            System.out.println("Packaged phone reminder patch verified against reviewed P5092 classes");
            return;
        }
        if (args.length != 2) throw new IllegalArgumentException("stock.jar classes-output");
        try (JarFile jar = new JarFile(args[0])) {
            for (String owner : new String[] {OWNER, TM_LISTENER, SI_LISTENER, MANAGER}) {
                if (jar.getJarEntry(owner + ".class") == null) throw new IllegalArgumentException("Missing " + owner);
                byte[] bytes = new ClassReader(jar.getInputStream(jar.getJarEntry(owner + ".class"))).b;
                Path output = Paths.get(args[1], owner + ".class");
                if (Files.exists(output)) throw new IllegalArgumentException("Overlapping replacement " + owner);
                Files.createDirectories(output.getParent());
                Files.write(output, patch(bytes));
            }
        }
        System.out.println("Phone reminder: four stock classes patched; PhoneBox and USB+HFP preserved");
    }
}
