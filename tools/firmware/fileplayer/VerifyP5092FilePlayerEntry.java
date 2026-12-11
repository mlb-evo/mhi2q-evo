import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Host-only evidence checks; never loaded by the firmware or installed in its JAR. */
public final class VerifyP5092FilePlayerEntry implements Opcodes {
    private static final String MEDIA = "de/audi/app/media/";
    private static final String CONTENT = MEDIA + "content/media/fileplayer/content/FilePlayerContent";
    private static final String DSI = MEDIA + "dsi/media/";

    private static MethodNode method(JarFile jar, String owner, String name, String desc)
            throws Exception {
        ClassNode cls = new ClassNode(ASM5);
        try (InputStream input = jar.getInputStream(jar.getJarEntry(owner + ".class"))) {
            new ClassReader(input).accept(cls, 0);
        }
        for (MethodNode method : cls.methods)
            if (method.name.equals(name) && method.desc.equals(desc)) return method;
        throw new AssertionError("Missing method: " + owner + "." + name + desc);
    }

    private static List<AbstractInsnNode> code(MethodNode method) {
        List<AbstractInsnNode> result = new ArrayList<AbstractInsnNode>();
        for (AbstractInsnNode insn : method.instructions.toArray())
            if (insn.getOpcode() >= 0 && insn.getOpcode() != NOP) result.add(insn);
        return result;
    }

    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private static boolean call(AbstractInsnNode insn, String owner, String name, String desc) {
        if (!(insn instanceof MethodInsnNode)) return false;
        MethodInsnNode method = (MethodInsnNode) insn;
        return method.owner.equals(owner) && method.name.equals(name) && method.desc.equals(desc);
    }

    public static void main(String[] args) throws Exception {
        byte[] digest = MessageDigest.getInstance("SHA-256").digest(Files.readAllBytes(Paths.get(args[0])));
        StringBuilder hash = new StringBuilder();
        for (byte value : digest) hash.append(String.format("%02x", value & 255));
        check(hash.toString().equals("2a275c1c7f089eec21183a783792f408ef251bdaf94f56c48ed0be3b12ca5cf8"),
              "Expected the saved stock P5092 JAR");
        try (JarFile jar = new JarFile(args[0])) {
            List<AbstractInsnNode> position = code(method(jar, CONTENT + "$1", "updatePlayPosition", "(JII)V"));
            int[] opcodes = {ALOAD, GETFIELD, INVOKESTATIC, ILOAD, ILOAD, INVOKEVIRTUAL, RETURN};
            check(position.size() == opcodes.length, "Changed position forwarding shape");
            for (int i = 0; i < opcodes.length; i++)
                check(position.get(i).getOpcode() == opcodes[i], "Changed position instruction " + i);
            check(((VarInsnNode) position.get(3)).var == 3
                    && ((VarInsnNode) position.get(4)).var == 4,
                  "Expected only position and duration, with entry ID unused");
            check(call(position.get(5), MEDIA + "content/media/fileplayer/content/AbstractFilePlayerJob",
                       "onUpdatePlayPosition", "(II)V"), "Changed job forwarding");

            List<AbstractInsnNode> response = code(method(jar, CONTENT + "$1", "responseSetPlaybackURL",
                                                         "(Ljava/lang/String;)V"));
            boolean ack = false;
            for (AbstractInsnNode insn : response) {
                check(!(insn instanceof VarInsnNode) || ((VarInsnNode) insn).var != 1,
                      "URL response now uses its URL argument; reassess correlation");
                ack |= call(insn, MEDIA + "content/media/fileplayer/content/AbstractFilePlayerJob",
                            "onResponsePlaybackURL", "()V");
            }
            check(ack, "Missing URL job acknowledgement");

            List<AbstractInsnNode> dispatch = code(method(jar, DSI + "MediaDSIPlayerListener$21", "run", "()V"));
            check(dispatch.size() == 12, "Changed deferred position dispatch");
            check(call(dispatch.get(3), DSI + "MediaDSIPlayerControllerImpl", "getPlayerListener",
                       "()L" + DSI + "IMediaPlayerListener;"), "Listener no longer resolved at execution");
            check(call(dispatch.get(10), DSI + "IMediaPlayerListener", "updatePlayPosition", "(JII)V"),
                  "Deferred callback no longer carries native entry ID");
            System.out.println("P5092 entry ID: retained by deferred DSI callback, discarded by FilePlayer PASS");
            System.out.println("P5092 URL response: URL discarded; callback alone does not establish session ownership PASS");
        }
    }
}
