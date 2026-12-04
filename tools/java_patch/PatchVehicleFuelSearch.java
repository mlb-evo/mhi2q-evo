import java.nio.file.*;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Hash-pinned P5092 fuel offer guard; all stock fuel policy stays in the class. */
public final class PatchVehicleFuelSearch implements Opcodes {
    public static final String OWNER = "de/audi/tghu/navi/app/addressinput/poi/fuelwarning/PoiFuelWarningService";
    public static final String HELPER = "com/luka/carplay/core/CarPlayFuelSearch";
    public static byte[] patch(byte[] original) throws Exception {
        StringBuilder hash = new StringBuilder();
        for (byte value : MessageDigest.getInstance("SHA-256").digest(original))
            hash.append(String.format("%02x", value & 255));
        if (!"0ca42858a1a904733cd3910601aef5f36e2a3454a2c10c53b6b7c059f5e46154".equals(hash.toString()))
            throw new IllegalArgumentException("Unreviewed P5092 fuel service");
        ClassNode type = new ClassNode(ASM5);
        new ClassReader(original).accept(type, ClassReader.SKIP_FRAMES);
        if (!OWNER.equals(type.name) || type.version > V1_5)
            throw new IllegalArgumentException("Unsupported fuel service");
        int patched = 0;
        for (MethodNode method : type.methods) {
            if (!"fuelLevelLow".equals(method.name) || !"(I)V".equals(method.desc)) continue;
            InsnList guard = new InsnList();
            LabelNode stock = new LabelNode();
            guard.add(new MethodInsnNode(INVOKESTATIC, HELPER, "suppressNativeOffer", "()Z", false));
            guard.add(new JumpInsnNode(IFEQ, stock));
            guard.add(new InsnNode(RETURN));
            guard.add(stock);
            method.instructions.insert(guard);
            patched++;
        }
        if (patched != 1) throw new IllegalArgumentException("Unexpected fuel entry point");
        type.version = V1_4;
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        type.accept(writer);
        return writer.toByteArray();
    }
    public static void main(String[] args) throws Exception {
        boolean verify = args.length == 3 && "--verify".equals(args[0]);
        if (!verify && args.length != 2) throw new IllegalArgumentException("stock.jar output-directory");
        try (JarFile stock = new JarFile(args[verify ? 1 : 0])) {
            byte[] expected = patch(new ClassReader(stock.getInputStream(stock.getJarEntry(OWNER + ".class"))).b);
            if (verify) {
                try (JarFile output = new JarFile(args[2])) {
                    byte[] actual = new ClassReader(output.getInputStream(output.getJarEntry(OWNER + ".class"))).b;
                    if (!Arrays.equals(expected, actual)) throw new IllegalArgumentException("Packaged fuel guard differs");
                    if (output.getJarEntry(HELPER + ".class") == null) throw new IllegalArgumentException("Missing fuel guard helper");
                }
            } else {
                Path path = Paths.get(args[1], OWNER + ".class");
                if (Files.exists(path)) throw new IllegalArgumentException("Overlapping fuel replacement");
                Files.createDirectories(path.getParent());
                Files.write(path, expected);
            }
        }
        System.out.println("P5092 native fuel offer guard verified");
    }
}
