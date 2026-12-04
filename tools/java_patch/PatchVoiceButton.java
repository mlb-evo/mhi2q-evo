import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Build-time only: preserve the firmware SDS class, adding guarded CarPlay routing branches.
 * Uses the ASM bundled with our pinned JDK 8 builder; no runtime dependency.
 * Fail closed if the stock idle-session branch does not match the audited shape.
 */
public final class PatchVoiceButton implements Opcodes {
    static final String OWNER = "de/audi/app/sdsmanager/SDSHMIListener";
    static final String MANAGER = "de/audi/app/sdsmanager/AppSDSManager";
    static final String TERMINAL = "de/audi/app/sdsmanager/apps/terminalmode/ITerminalModeSDSHandler";
    static final String HOOK = "com/luka/carplay/core/CarplayVoiceButton";

    public static byte[] patch(byte[] original) {
        ClassReader reader = new ClassReader(original);
        ClassNode cls = new ClassNode(ASM5);
        reader.accept(cls, 0);
        if (!OWNER.equals(cls.name) || cls.version > V1_5)
            throw new IllegalArgumentException("Unsupported SDS class/version");
        int matches = 0, gates = 0;
        for (MethodNode method : cls.methods) {
            for (AbstractInsnNode insn : method.instructions.toArray()) {
                if (insn instanceof MethodInsnNode && HOOK.equals(((MethodInsnNode)insn).owner))
                    throw new IllegalArgumentException("SDS class already patched");
            }
            if ((method.name.equals("handlePTTLong")
                    || method.name.equals("checkAndNotifyExternalSDSKeyListenersForPTT"))
                    && method.desc.equals("()V")) {
                int found = 0;
                for (AbstractInsnNode insn : method.instructions.toArray()) {
                    if (!(insn instanceof MethodInsnNode)
                            || !((MethodInsnNode)insn).owner.equals(TERMINAL)
                            || !((MethodInsnNode)insn).name.equals("isTerminalModeDeviceActive")) continue;
                    AbstractInsnNode field = insn.getPrevious(), start = field.getPrevious();
                    if (!(field instanceof FieldInsnNode)
                            || !((FieldInsnNode)field).owner.equals(OWNER)
                            || !((FieldInsnNode)field).name.equals("terminalModeSDSHandler")
                            || !(start instanceof VarInsnNode) || start.getOpcode() != ALOAD
                            || ((VarInsnNode)start).var != 0)
                        throw new IllegalArgumentException("Unexpected SDS connection branch");
                    InsnList gate = new InsnList();
                    LabelNode connected = new LabelNode();
                    gate.add(new VarInsnNode(ALOAD, 0));
                    gate.add(new FieldInsnNode(GETFIELD, OWNER, "terminalModeSDSHandler", "L" + TERMINAL + ";"));
                    gate.add(new MethodInsnNode(INVOKESTATIC, HOOK, "isCarplayConnected",
                        "(L" + TERMINAL + ";)Z", false));
                    gate.add(new JumpInsnNode(IFNE, connected));
                    gate.add(new InsnNode(RETURN));
                    gate.add(connected);
                    method.instructions.insertBefore(start, gate);
                    found++;
                }
                if (found != 1) throw new IllegalArgumentException("Expected one connection branch in " + method.name);
                gates++;
            }
            if (!method.name.equals("handlePTTShort") || !method.desc.equals("()V")) continue;
            for (AbstractInsnNode insn : method.instructions.toArray()) {
                if (insn instanceof MethodInsnNode && HOOK.equals(((MethodInsnNode)insn).owner))
                    throw new IllegalArgumentException("SDS class already patched");
                if (!(insn instanceof LdcInsnNode)) continue;
                boolean activeNative = "SDSHMIListener#handlePTTShort: SDS active, just sending PTT to restart recognition!".equals(((LdcInsnNode)insn).cst);
                boolean idle = "SDSHMIListener#handlePTTShort: Starting session normally!".equals(((LdcInsnNode)insn).cst);
                if (!activeNative && !idle) continue;
                AbstractInsnNode level = insn.getPrevious();
                AbstractInsnNode field = level.getPrevious();
                AbstractInsnNode start = field.getPrevious();
                if (!(level instanceof LdcInsnNode) || !(field instanceof FieldInsnNode)
                        || !((FieldInsnNode)field).owner.equals(OWNER)
                        || !((FieldInsnNode)field).name.equals("lc")
                        || !(start instanceof VarInsnNode) || start.getOpcode() != ALOAD
                        || ((VarInsnNode)start).var != 0)
                    throw new IllegalArgumentException("Unexpected SDS idle branch");
                InsnList hook = new InsnList();
                LabelNode stock = new LabelNode();
                hook.add(new VarInsnNode(ALOAD, 0));
                hook.add(new FieldInsnNode(GETFIELD, OWNER, "sdsManager", "L" + MANAGER + ";"));
                hook.add(new VarInsnNode(ALOAD, 0));
                hook.add(new FieldInsnNode(GETFIELD, OWNER, "terminalModeSDSHandler", "L" + TERMINAL + ";"));
                hook.add(new MethodInsnNode(INVOKESTATIC, HOOK, activeNative ? "tryHandoff" : "tryStart",
                    "(L" + MANAGER + ";L" + TERMINAL + ";)Z", false));
                hook.add(new JumpInsnNode(IFEQ, stock));
                hook.add(new InsnNode(RETURN));
                hook.add(stock);
                method.instructions.insertBefore(start, hook);
                matches++;
            }
        }
        if (matches != 2 || gates != 2)
            throw new IllegalArgumentException("Expected active/idle branches and two connection gates: " + matches + "/" + gates);
        ClassWriter writer = new ClassWriter(reader, ClassWriter.COMPUTE_MAXS);
        cls.accept(writer);
        return writer.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        try (JarFile jar = new JarFile(args[0])) {
            java.io.InputStream in = jar.getInputStream(jar.getJarEntry(OWNER + ".class"));
            java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) != -1) bytes.write(buffer, 0, n);
            in.close();
            Path output = Paths.get(args[1], OWNER + ".class");
            Files.createDirectories(output.getParent());
            Files.write(output, patch(bytes.toByteArray()));
            System.out.println("Patched stock SDS short press, long press and prewarm routing");
        }
    }
}
