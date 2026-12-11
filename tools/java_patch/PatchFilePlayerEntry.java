import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Pinned P5092 seams only; retain stock jobs, listener and event forwarding. */
public final class PatchFilePlayerEntry implements Opcodes {
    static final String BASE = "de/audi/app/media/";
    static final String CONTENT = BASE + "content/media/fileplayer/content/FilePlayerContent";
    static final String SESSION = CONTENT + "$SessionPlayer";
    static final String CONTROLLER = BASE + "dsi/media/MediaDSIPlayerControllerImpl";
    static final String LISTENER = BASE + "dsi/media/MediaDSIPlayerListener";
    static final String SERVICE = BASE + "content/media/fileplayer/FilePlayerController";
    static final String HELPER = "com/luka/carplay/playback/NativeEntrySource";
    static final String DSI = "Lorg/dsi/ifc/media/DSIMediaPlayer;";
    static final String DISPATCHER = "Lde/esolutions/fw/util/commons/job/DispatcherBase;";
    static final String[] OWNERS = {CONTENT, SESSION, CONTROLLER, LISTENER, SERVICE};
    static final String[] HASHES = {
        "367b3a965fafcdeb8ba080f7de277d4df77167b19a745f51b1bf60224b60cad1",
        "400f10ccdb1ffc4f3d67766334c547193923e9cdff13b7149949b4fae81e1ccf",
        "5dd96a4f5807396122e8eae4e352c12b5c3761c3a893e06d3e0d3e8bb123b487",
        "a3fc515e6aef4ca287842ee0757a114f7c1e1cdf180a68a9bd6f154392df67b6",
        "8c992d569fa3ef1f3a5de3590b04e2b51ab69ec8ef324a01da61600c5265cc44"
    };

    static MethodNode method(ClassNode cls, String name, String desc) {
        for (MethodNode m : cls.methods) if (name.equals(m.name) && desc.equals(m.desc)) return m;
        throw new IllegalArgumentException("Missing stock method " + cls.name + "." + name);
    }

    static MethodNode getter(ClassNode cls, String name, String result) {
        for (MethodNode m : cls.methods) if (name.equals(m.name))
            throw new IllegalArgumentException("Already patched: " + name);
        MethodNode m = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, name, "()" + result, null, null);
        cls.methods.add(m);
        m.instructions.add(new VarInsnNode(ALOAD, 0));
        return m;
    }

    static void outer(InsnList code) {
        code.add(new FieldInsnNode(GETFIELD, SESSION, "this$0", "L" + CONTENT + ";"));
    }

    public static byte[] patch(byte[] original) throws Exception {
        ClassNode cls = new ClassNode(ASM5);
        new ClassReader(original).accept(cls, ClassReader.SKIP_FRAMES);
        int index = Arrays.asList(OWNERS).indexOf(cls.name);
        if (index < 0) throw new IllegalArgumentException("Unsupported FilePlayer class");
        StringBuilder hash = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(original))
            hash.append(String.format("%02x", b & 255));
        if (!HASHES[index].equals(hash.toString()))
            throw new IllegalArgumentException("Unreviewed P5092 class " + cls.name);
        if (SERVICE.equals(cls.name)) {
            cls.interfaces.add(HELPER + "$MediaOwner");
            MethodNode m = getter(cls, "carplayDispatcher", DISPATCHER);
            m.instructions.add(new FieldInsnNode(GETFIELD, SERVICE, "mediaDispatcher", DISPATCHER));
            m.instructions.add(new InsnNode(ARETURN));
        } else if (CONTENT.equals(cls.name)) {
            MethodNode m = getter(cls, "carplayController", "Ljava/lang/Object;");
            m.instructions.add(new FieldInsnNode(GETFIELD, CONTENT, "dsiPlayer",
                "L" + BASE + "dsi/media/IMediaDSIPlayerController;"));
            m.instructions.add(new InsnNode(ARETURN));
            m = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, "carplayActive", "(Ljava/lang/Object;)Z", null, null);
            cls.methods.add(m);
            m.instructions.add(new VarInsnNode(ALOAD, 0));
            m.instructions.add(new FieldInsnNode(GETFIELD, CONTENT, "filePlayerState",
                "L" + BASE + "content/media/fileplayer/content/FilePlayerStateImpl;"));
            m.instructions.add(new MethodInsnNode(INVOKEVIRTUAL,
                BASE + "content/media/fileplayer/content/FilePlayerStateImpl", "getActiveSession",
                "()L" + BASE + "content/media/fileplayer/FilePlayerSession;", false));
            m.instructions.add(new VarInsnNode(ALOAD, 1));
            LabelNode inactive = new LabelNode();
            m.instructions.add(new JumpInsnNode(IF_ACMPNE, inactive));
            m.instructions.add(new InsnNode(ICONST_1));
            m.instructions.add(new InsnNode(IRETURN));
            m.instructions.add(inactive);
            m.instructions.add(new InsnNode(ICONST_0));
            m.instructions.add(new InsnNode(IRETURN));
        } else if (CONTROLLER.equals(cls.name)) {
            cls.interfaces.add(HELPER + "$Target");
            MethodNode m = getter(cls, "carplayTarget", DSI);
            m.instructions.add(new FieldInsnNode(GETFIELD, CONTROLLER, "dsiMediaPlayer", DSI));
            m.instructions.add(new InsnNode(ARETURN));
        } else if (SESSION.equals(cls.name)) {
            cls.interfaces.add(HELPER + "$Handle");
            MethodNode controller = getter(cls, "carplayController", "Ljava/lang/Object;");
            outer(controller.instructions);
            controller.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT,
                "carplayController", "()Ljava/lang/Object;", false));
            controller.instructions.add(new InsnNode(ARETURN));
            MethodNode target = getter(cls, "carplayTarget", DSI);
            target.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, SESSION,
                "carplayController", "()Ljava/lang/Object;", false));
            target.instructions.add(new TypeInsnNode(CHECKCAST, HELPER + "$Target"));
            target.instructions.add(new MethodInsnNode(INVOKEINTERFACE, HELPER + "$Target",
                "carplayTarget", "()" + DSI, true));
            target.instructions.add(new InsnNode(ARETURN));
            MethodNode dispatcher = getter(cls, "carplayDispatcher", DISPATCHER);
            outer(dispatcher.instructions);
            dispatcher.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT,
                "getTerminal", "()L" + BASE + "IMediaTerminal;", false));
            dispatcher.instructions.add(new MethodInsnNode(INVOKEINTERFACE, BASE + "IMediaTerminal",
                "getDispatcher", "()" + DISPATCHER, true));
            dispatcher.instructions.add(new InsnNode(ARETURN));
            MethodNode active = getter(cls, "carplayActive", "Z");
            outer(active.instructions);
            active.instructions.add(new VarInsnNode(ALOAD, 0));
            active.instructions.add(new FieldInsnNode(GETFIELD, SESSION, "session",
                "L" + BASE + "content/media/fileplayer/FilePlayerSession;"));
            active.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT,
                "carplayActive", "(Ljava/lang/Object;)Z", false));
            active.instructions.add(new InsnNode(IRETURN));
        } else {
            MethodNode response = method(cls, "responseFullyQualifiedName", "(JLjava/lang/String;)V");
            InsnList code = new InsnList();
            code.add(new VarInsnNode(ALOAD, 0));
            code.add(new FieldInsnNode(GETFIELD, LISTENER, "controller", "L" + CONTROLLER + ";"));
            code.add(new VarInsnNode(LLOAD, 1));
            code.add(new VarInsnNode(ALOAD, 3));
            code.add(new MethodInsnNode(INVOKESTATIC, HELPER, "response",
                "(Ljava/lang/Object;JLjava/lang/String;)Z", false));
            LabelNode stock = new LabelNode();
            code.add(new JumpInsnNode(IFEQ, stock));
            code.add(new InsnNode(RETURN));
            code.add(stock);
            response.instructions.insert(code);
            MethodNode position = method(cls, "updatePlayPosition", "(JIII)V");
            code = new InsnList();
            code.add(new VarInsnNode(ALOAD, 0));
            code.add(new FieldInsnNode(GETFIELD, LISTENER, "controller", "L" + CONTROLLER + ";"));
            code.add(new VarInsnNode(LLOAD, 1));
            for (int i = 3; i <= 5; i++) code.add(new VarInsnNode(ILOAD, i));
            code.add(new MethodInsnNode(INVOKESTATIC, HELPER, "position", "(Ljava/lang/Object;JIII)V", false));
            position.instructions.insert(code);
        }
        cls.version = V1_4;
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        cls.accept(writer);
        return writer.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        boolean verify = args.length == 3 && "--verify".equals(args[0]);
        if (args.length != (verify ? 3 : 2)) throw new IllegalArgumentException("[--verify] stock.jar output");
        try (JarFile stock = new JarFile(args[verify ? 1 : 0]);
             JarFile output = verify ? new JarFile(args[2]) : null) {
            for (String owner : OWNERS) {
                byte[] original;
                try (java.io.InputStream in = stock.getInputStream(stock.getJarEntry(owner + ".class"))) {
                    java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
                    byte[] buffer = new byte[8192];
                    int count;
                    while ((count = in.read(buffer)) != -1) bytes.write(buffer, 0, count);
                    original = bytes.toByteArray();
                }
                byte[] patched = patch(original);
                if (verify) {
                    try (java.io.InputStream in = output.getInputStream(output.getJarEntry(owner + ".class"))) {
                        java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
                        byte[] buffer = new byte[8192];
                        int count;
                        while ((count = in.read(buffer)) != -1) bytes.write(buffer, 0, count);
                        if (!Arrays.equals(patched, bytes.toByteArray()))
                            throw new IllegalArgumentException("Packaged FilePlayer seam mismatch " + owner);
                    }
                } else {
                    Path path = Paths.get(args[1], owner + ".class");
                    Files.createDirectories(path.getParent());
                    Files.write(path, patched);
                }
            }
        }
        System.out.println("P5092 FilePlayer entry seams: " + (verify ? "verified" : "patched"));
    }
}
