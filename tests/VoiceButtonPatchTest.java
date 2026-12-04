import java.io.*;
import java.util.jar.*;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;
import jdk.internal.org.objectweb.asm.tree.analysis.*;
import jdk.internal.org.objectweb.asm.util.*;

public class VoiceButtonPatchTest {
    static ClassNode parse(byte[] bytes) {
        ClassNode c = new ClassNode();
        new ClassReader(bytes).accept(c, 0);
        return c;
    }
    static String trace(MethodNode method) {
        Textifier text = new Textifier();
        method.accept(new TraceMethodVisitor(text));
        StringWriter out = new StringWriter();
        text.print(new PrintWriter(out));
        return out.toString();
    }
    public static void main(String[] args) throws Exception {
        JarFile jar = new JarFile(args[0]);
        InputStream in = jar.getInputStream(jar.getJarEntry(PatchVoiceButton.OWNER + ".class"));
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
        jar.close();
        byte[] original = out.toByteArray(), patched = PatchVoiceButton.patch(original);
        ClassNode before = parse(original), after = parse(patched);
        if (before.version != after.version || before.methods.size() != after.methods.size())
            throw new AssertionError("Class ABI changed");
        int changed = 0;
        for (int i = 0; i < before.methods.size(); i++) {
            MethodNode a = before.methods.get(i), b = after.methods.get(i);
            if (!trace(a).equals(trace(b))) {
                boolean shortPress = a.name.equals("handlePTTShort");
                boolean longPress = a.name.equals("handlePTTLong");
                boolean prewarm = a.name.equals("checkAndNotifyExternalSDSKeyListenersForPTT");
                if (!shortPress && !longPress && !prewarm) throw new AssertionError("Changed " + a.name);
                new Analyzer<BasicValue>(new BasicVerifier()).analyze(after.name, b);
                int cancel = -1, hook = -1, nativeStart = -1, index = 0, hooks = 0;
                int connection = -1, blocked = -1, handoff = -1, nativeActive = -1, abortGuard = -1;
                for (AbstractInsnNode instruction : b.instructions.toArray()) {
                    if (instruction instanceof MethodInsnNode) {
                        MethodInsnNode m = (MethodInsnNode)instruction;
                        if (m.name.equals("isTerminalModeSpeechActive")) cancel = index;
                        if (m.name.equals("isSDSActive")) nativeActive = index;
                        if (m.name.equals("isSDSAborting")) abortGuard = index;
                        if (m.owner.equals(PatchVoiceButton.HOOK) && m.name.equals("tryHandoff")) handoff = index;
                        if (m.owner.equals(PatchVoiceButton.HOOK)) { hook = index; hooks++; }
                        if (m.name.equals("activateSDSPrologue")) nativeStart = index;
                        if (m.name.equals("isTerminalModeDeviceActive")) connection = index;
                        if (m.name.equals("isExternalSDSBlocked")) blocked = index;
                    }
                    index++;
                }
                if (shortPress && !(cancel >= 0 && cancel < hook && hook < nativeStart && hooks == 2))
                    throw new AssertionError("Hook must follow cancel and precede native start");
                if (shortPress && !(abortGuard < nativeActive && nativeActive < handoff && handoff < cancel))
                    throw new AssertionError("Native SDS handoff must follow guards and precede stock restart");
                if (!shortPress && !(hook >= 0 && hook < connection && hooks == 1))
                    throw new AssertionError("Connection gate must precede stock external routing");
                if (longPress && !(blocked >= 0 && blocked < hook))
                    throw new AssertionError("Long press must retain the stock blocking guard");
                changed++;
            }
        }
        if (changed != 3) throw new AssertionError("Expected exactly three changed methods");
        try {
            PatchVoiceButton.patch(patched);
            throw new AssertionError("Double patch accepted");
        } catch (IllegalArgumentException expected) { }
        ClassNode unsupported = parse(original);
        for (MethodNode m : unsupported.methods) if (m.name.equals("handlePTTShort")) m.name = "unknown";
        ClassWriter writer = new ClassWriter(0);
        unsupported.accept(writer);
        try {
            PatchVoiceButton.patch(writer.toByteArray());
            throw new AssertionError("Unsupported firmware accepted");
        } catch (IllegalArgumentException expected) { }
        System.out.println("Firmware patch: PASS (stack verified, all other methods unchanged)");
    }
}
