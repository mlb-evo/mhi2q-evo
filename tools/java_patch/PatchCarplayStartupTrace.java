import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.jar.JarFile;
import jdk.internal.org.objectweb.asm.*;
import jdk.internal.org.objectweb.asm.tree.*;

/** Build-only instrumentation of original HMI classes. No control-flow replacement. */
public final class PatchCarplayStartupTrace implements Opcodes {
    private static final String ROOT = "de/audi/app/terminalmode/";
    private static final String TRACE = "com/luka/carplay/core/CarplayStartupTrace";
    private static InsnList event(String stage, int stateLocal, String stateField, String owner) {
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ALOAD, 0));
        code.add(new LdcInsnNode(stage));
        if (stateLocal >= 0) code.add(new VarInsnNode(ILOAD, stateLocal));
        else if (stateField != null) {
            code.add(new VarInsnNode(ALOAD, 0));
            code.add(new FieldInsnNode(GETFIELD, owner, stateField, "Z"));
        } else code.add(new InsnNode(ICONST_M1));
        code.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
        return code;
    }
    private static void instrument(ClassNode type, String name, String desc, String stage,
                                   int stateLocal, String stateField) {
        MethodNode method = null;
        for (MethodNode candidate : type.methods) {
            if (name.equals(candidate.name) && desc.equals(candidate.desc)) {
                if (method != null) throw new IllegalStateException("Duplicate " + name);
                method = candidate;
            }
        }
        if (method == null || (method.access & (ACC_ABSTRACT | ACC_STATIC | ACC_NATIVE)) != 0)
            throw new IllegalStateException("Missing concrete instance method " + type.name + "." + name + desc);
        for (AbstractInsnNode node : method.instructions.toArray()) {
            if (node instanceof MethodInsnNode && TRACE.equals(((MethodInsnNode)node).owner))
                throw new IllegalStateException("Already instrumented " + type.name);
        }
        LabelNode begin = new LabelNode(), end = new LabelNode(), handler = new LabelNode();
        AbstractInsnNode[] original = method.instructions.toArray();
        InsnList entry = event(stage + ":enter", stateLocal, stateField, type.name);
        entry.add(begin);
        method.instructions.insert(entry);
        for (AbstractInsnNode node : original) {
            int opcode = node.getOpcode();
            if (opcode >= IRETURN && opcode <= RETURN)
                method.instructions.insertBefore(node, event(stage + ":return", stateLocal, stateField, type.name));
        }
        int exceptionLocal = method.maxLocals++;
        method.instructions.add(end);
        method.instructions.add(handler);
        method.instructions.add(new VarInsnNode(ASTORE, exceptionLocal));
        method.instructions.add(new VarInsnNode(ALOAD, 0));
        method.instructions.add(new LdcInsnNode(stage + ":throw"));
        method.instructions.add(new VarInsnNode(ALOAD, exceptionLocal));
        method.instructions.add(new MethodInsnNode(INVOKESTATIC, TRACE, "failure",
            "(Ljava/lang/Object;Ljava/lang/String;Ljava/lang/Throwable;)V", false));
        method.instructions.add(new VarInsnNode(ALOAD, exceptionLocal));
        method.instructions.add(new InsnNode(ATHROW));
        method.tryCatchBlocks.add(new TryCatchBlockNode(begin, end, handler, "java/lang/Throwable"));
    }
    private static ClassNode read(JarFile jar, String owner) throws Exception {
        ClassNode type = new ClassNode();
        if (jar.getJarEntry(owner + ".class") == null) throw new IllegalStateException("Missing " + owner);
        new ClassReader(jar.getInputStream(jar.getJarEntry(owner + ".class"))).accept(type, ClassReader.SKIP_FRAMES);
        if (type.version > V1_5) throw new IllegalStateException("Unexpected class version " + owner);
        // Saved reconstructed P5092 classes use version 49. Emit the project's
        // established Foundation 1.1 class version.
        type.version = V1_4;
        return type;
    }
    private static void save(Path output, ClassNode type) throws Exception {
        ClassWriter writer = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        type.accept(writer);
        Path destination = output.resolve(type.name + ".class");
        if (Files.exists(destination)) throw new IllegalStateException("Source replacement overlaps stock trace " + type.name);
        Files.createDirectories(destination.getParent());
        Files.write(destination, writer.toByteArray());
    }
    public static void main(String[] args) throws Exception {
        if (args.length != 2) throw new IllegalArgumentException("stock.jar classes-output");
        Path output = Paths.get(args[1]);
        try (JarFile jar = new JarFile(args[0])) {
            ClassNode type = read(jar, ROOT + "smartphone/carplay/CarPlayDSIManager");
            instrument(type, "activate", "()V", "carplay_activate", -1, "active");
            instrument(type, "startService", "(L" + ROOT + "statemachine/TMState;)V", "manager_start_service", -1, null);
            save(output, type);
            type = read(jar, ROOT + "smartphone/AbstractDSISmartphoneManager");
            instrument(type, "dsiAvailable", "()V", "manager_dsi_available", -1, "dsiAvailable");
            instrument(type, "dsiUnavailable", "()V", "manager_dsi_unavailable", -1, "dsiAvailable");
            instrument(type, "isDsiAvailable", "()Z", "manager_dsi_available_check", -1, "dsiAvailable");
            save(output, type);
            type = read(jar, ROOT + "dsi/AbstractDSIController");
            instrument(type, "addingService", "(Lorg/osgi/framework/ServiceReference;)Ljava/lang/Object;", "controller_adding_service", -1, "dsiAvailable");
            instrument(type, "setDSIAvailable", "(Z)V", "controller_set_available", 1, null);
            instrument(type, "notifyAvailabilityState", "(Z)V", "controller_notify_available", 1, null);
            instrument(type, "setStateListener", "(L" + ROOT + "dsi/IDSIControllerStateListener;)V", "controller_state_listener", -1, "dsiAvailable");
            save(output, type);
            type = read(jar, ROOT + "SmartphoneManager");
            instrument(type, "updateDSIState", "(Z)V", "update_dsi_state", 1, null);
            int queued = 0;
            for (MethodNode method : type.methods) {
                if (!"updateDSIState".equals(method.name)) continue;
                for (AbstractInsnNode node : method.instructions.toArray()) {
                    if (node instanceof MethodInsnNode &&
                        (ROOT + "ConvenientCommandList").equals(((MethodInsnNode)node).owner) &&
                        "addSingle".equals(((MethodInsnNode)node).name)) {
                        method.instructions.insert(node, event("start_service_command:queued", -1, null, type.name));
                        queued++;
                    }
                }
            }
            if (queued != 1) throw new IllegalStateException("Unexpected StartService queue shape");
            save(output, type);
            type = read(jar, ROOT + "statemachine/commands/StartService");
            instrument(type, "execute", "()V", "start_service_command", -1, null);
            save(output, type);
            type = read(jar, ROOT + "dsi/carplay/DSICarplaySafeProxy");
            instrument(type, "startService", "(Lorg/dsi/ifc/carplay/ServiceConfiguration;)V", "safe_proxy_start_service", -1, null);
            instrument(type, "addDSIService", "(Lorg/dsi/ifc/carplay/DSICarplay;)V", "safe_proxy_add_service", -1, null);
            instrument(type, "removeDSIService", "()V", "safe_proxy_remove_service", -1, null);
            for (MethodNode method : type.methods) {
                if (!"startService".equals(method.name)) continue;
                InsnList target = new InsnList();
                target.add(new VarInsnNode(ALOAD, 0));
                target.add(new FieldInsnNode(GETFIELD, type.name, "dsi", "Lorg/dsi/ifc/carplay/DSICarplay;"));
                target.add(new LdcInsnNode("safe_proxy_dsi_target"));
                target.add(new InsnNode(ICONST_M1));
                target.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
                method.instructions.insert(target);
            }
            save(output, type);
            type = read(jar, ROOT + "device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$SubsystemActive$ActivatingSubsystem");
            instrument(type, "enter", "(Lde/audi/atip/utils/statemachine/Message;)V", "subsystem_activation", -1, null);
            int selections = 0;
            for (MethodNode method : type.methods) {
                for (AbstractInsnNode node : method.instructions.toArray()) {
                    if (!(node instanceof MethodInsnNode)) continue;
                    MethodInsnNode call = (MethodInsnNode)node;
                    if ((ROOT + "ITMDeviceSubsystem").equals(call.owner) && "activate".equals(call.name) && "()V".equals(call.desc)) {
                        InsnList selected = new InsnList();
                        selected.add(new InsnNode(DUP));
                        selected.add(new LdcInsnNode("subsystem_selected"));
                        selected.add(new InsnNode(ICONST_M1));
                        selected.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
                        method.instructions.insertBefore(node, selected);
                        selections++;
                    }
                }
            }
            if (selections != 1) throw new IllegalStateException("Unexpected subsystem selection shape");
            save(output, type);
            type = read(jar, ROOT + "device/TMDeviceControl");
            instrument(type, "activateDevice", "()V", "device_activate", -1, null);
            instrument(type, "activateOtherModeforDevice", "()V", "device_activate_other", -1, null);
            instrument(type, "deactivateDevice", "()V", "device_deactivate", -1, null);
            save(output, type);
            type = read(jar, ROOT + "device/PhysicalDevice");
            instrument(type, "connectDevice", "(L" + ROOT + "device/TMDeviceControl;)V", "physical_connect", -1, null);
            instrument(type, "disconnectDevice", "(L" + ROOT + "device/TMDeviceControl;)Z", "physical_disconnect", -1, null);
            save(output, type);
            type = read(jar, ROOT + "device/TMDeviceControl$SM$BaseState$DiscoveredState");
            instrument(type, "enter", "(Lde/audi/atip/utils/statemachine/Message;)V", "device_discovered", -1, null);
            instrument(type, "deviceDiscovered", "(L" + ROOT + "device/PhysicalDevice;)V", "device_rediscovered", -1, null);
            save(output, type);
            type = read(jar, ROOT + "device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$Connecting");
            instrument(type, "enter", "(Lde/audi/atip/utils/statemachine/Message;)V", "device_connecting", -1, null);
            instrument(type, "exit", "(Lde/audi/atip/utils/statemachine/Message;)V", "device_connecting_exit", -1, null);
            instrument(type, "connectionStateConnected", "()V", "device_connecting_connected", -1, null);
            instrument(type, "connectionStateStopped", "()V", "device_connecting_stopped", -1, null);
            instrument(type, "connectionStateDisconnected", "()V", "device_connecting_disconnected", -1, null);
            instrument(type, "connectionStateFailed", "(I)V", "device_connecting_failed", 1, null);
            instrument(type, "timeout", "(Ljava/lang/String;)V", "device_connecting_timeout", -1, null);
            save(output, type);
            type = read(jar, ROOT + "device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$SubsystemActive");
            instrument(type, "connectionStateStopped", "()V", "device_active_stopped", -1, null);
            instrument(type, "connectionStateDisconnected", "()V", "device_active_disconnected", -1, null);
            instrument(type, "connectionStateFailed", "(I)V", "device_active_failed", 1, null);
            save(output, type);
            type = read(jar, ROOT + "dsi/smartphoneintegration/SmartphoneIntegrationDSILifecycleController$SmartphoneIntegrationDSIController");
            instrument(type, "connectDevice", "(IL" + ROOT + "SmartphoneManager$SmartphoneType;)V", "si_connect_device", 1, null);
            instrument(type, "disconnectDevice", "(I)V", "si_disconnect_device", 1, null);
            save(output, type);
        }
        System.out.println("Stock CarPlay startup trace: thirteen classes instrumented; Java 1.4 preserved");
    }
}
