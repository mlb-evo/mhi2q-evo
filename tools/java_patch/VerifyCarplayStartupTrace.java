import java.util.*;
import java.util.jar.*;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;
import jdk.internal.org.objectweb.asm.tree.analysis.*;

/** Independent stack/data-flow and original instruction preservation checks. */
public final class VerifyCarplayStartupTrace implements Opcodes {
    private static final String TRACE = "com/luka/carplay/core/CarplayStartupTrace";
    private static ClassNode read(JarFile jar, String name) throws Exception {
        ClassNode result = new ClassNode();
        new ClassReader(jar.getInputStream(jar.getJarEntry(name))).accept(result, ClassReader.SKIP_FRAMES);
        return result;
    }
    private static List<String> instructions(MethodNode method, boolean patched) {
        Set<AbstractInsnNode> omitted = new HashSet<AbstractInsnNode>();
        if (patched) {
            for (AbstractInsnNode node : method.instructions.toArray()) {
                if (!(node instanceof MethodInsnNode) || !TRACE.equals(((MethodInsnNode)node).owner)) continue;
                MethodInsnNode call = (MethodInsnNode)node;
                if (!"event".equals(call.name)) continue;
                AbstractInsnNode cursor = node.getPrevious();
                int count = cursor instanceof FieldInsnNode ||
                    (cursor.getPrevious() != null && cursor.getPrevious().getPrevious() instanceof FieldInsnNode) ? 4 : 3;
                omitted.add(node);
                while (count-- > 0) { omitted.add(cursor); cursor = cursor.getPrevious(); }
            }
            // Added catch/rethrow code follows the appended handler label.
            if (method.tryCatchBlocks.size() > 0) {
                TryCatchBlockNode last = method.tryCatchBlocks.get(method.tryCatchBlocks.size() - 1);
                boolean traceHandler = false;
                for (AbstractInsnNode n = last.handler; n != null; n = n.getNext())
                    if (n instanceof MethodInsnNode && TRACE.equals(((MethodInsnNode)n).owner) &&
                        "failure".equals(((MethodInsnNode)n).name)) traceHandler = true;
                if (traceHandler)
                    for (AbstractInsnNode n = last.handler; n != null; n = n.getNext()) omitted.add(n);
            }
        }
        List<String> result = new ArrayList<String>();
        for (AbstractInsnNode n : method.instructions.toArray()) {
            if (n.getOpcode() < 0 || omitted.contains(n)) continue;
            String text = "" + n.getOpcode();
            if (n instanceof MethodInsnNode) {
                MethodInsnNode x = (MethodInsnNode)n; text += ":" + x.owner + ":" + x.name + ":" + x.desc;
            } else if (n instanceof FieldInsnNode) {
                FieldInsnNode x = (FieldInsnNode)n; text += ":" + x.owner + ":" + x.name + ":" + x.desc;
            } else if (n instanceof VarInsnNode) text += ":" + ((VarInsnNode)n).var;
            else if (n instanceof LdcInsnNode) text += ":" + ((LdcInsnNode)n).cst;
            else if (n instanceof IntInsnNode) text += ":" + ((IntInsnNode)n).operand;
            else if (n instanceof TypeInsnNode) text += ":" + ((TypeInsnNode)n).desc;
            else if (n instanceof IincInsnNode) text += ":" + ((IincInsnNode)n).var + ":" + ((IincInsnNode)n).incr;
            result.add(text);
        }
        return result;
    }
    public static void main(String[] args) throws Exception {
        int classes = 0, methods = 0, calls = 0;
        try (JarFile stock = new JarFile(args[0]); JarFile patch = new JarFile(args[1])) {
            Enumeration<JarEntry> entries = patch.entries();
            while (entries.hasMoreElements()) {
                String name = entries.nextElement().getName();
                if (!name.endsWith(".class") || stock.getJarEntry(name) == null ||
                    name.startsWith("de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController")) continue;
                ClassNode changed = read(patch, name);
                boolean traced = false;
                for (MethodNode method : changed.methods)
                    for (AbstractInsnNode n : method.instructions.toArray())
                        if (n instanceof MethodInsnNode && TRACE.equals(((MethodInsnNode)n).owner)) { traced = true; calls++; }
                if (!traced) continue;
                ClassNode original = read(stock, name);
                if (changed.version != V1_4 || original.fields.size() != changed.fields.size() ||
                    original.methods.size() != changed.methods.size()) throw new AssertionError(name + " structure");
                for (int i = 0; i < original.methods.size(); i++) {
                    MethodNode before = original.methods.get(i), after = changed.methods.get(i);
                    if (!before.name.equals(after.name) || !before.desc.equals(after.desc) ||
                        !instructions(before, false).equals(instructions(after, true)))
                        throw new AssertionError(name + "." + before.name + " original instructions changed");
                    if ((after.access & (ACC_ABSTRACT | ACC_NATIVE)) == 0) {
                        new Analyzer<BasicValue>(new BasicVerifier()).analyze(changed.name, after);
                        methods++;
                    }
                }
                classes++;
            }
        }
        if (classes != 13 || calls < 70) throw new AssertionError("Missing trace coverage");
        System.out.println("Startup trace verification: " + classes + " classes, " + methods +
            " methods, stack/data-flow valid; original instructions preserved");
    }
}
