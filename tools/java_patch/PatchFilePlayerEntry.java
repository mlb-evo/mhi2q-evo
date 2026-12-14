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
    static final String OPEN = BASE + "content/media/fileplayer/JobSessionOpen";
    static final String URL_JOB = BASE + "content/media/fileplayer/content/JobPlayURL";
    static final String CLOSE = BASE + "content/media/fileplayer/JobSessionClose";
    static final String EXTERNAL = "de/audi/app/terminalmode/ExternalEventsListener";
    static final String TRACE = "com/luka/carplay/playback/PlaybackTrace";
    static final String FOCUS = "de/audi/app/terminalmode/audio/AudioManager$AudioFocusClient$1";
    static final String FOCUS_CLIENT = "de/audi/app/terminalmode/audio/AudioManager$AudioFocusClient";
    static final String AUDIO_MANAGER = "de/audi/app/terminalmode/audio/AudioManager";
    static final String WRAPPER = BASE + "content/media/fileplayer/FilePlayerSession";
    static final String ATTACH = BASE + "content/media/fileplayer/content/JobAttachSession";
    static final String JOB_PATH = BASE + "content/media/fileplayer/content/";
    static final String PLAYER = "L" + JOB_PATH + "IFilePlayer;";
    static final String DETACH = JOB_PATH + "JobDettachSession";
    static final String ABSTRACT_JOB = JOB_PATH + "AbstractFilePlayerJob";
    static final String SEEK = JOB_PATH + "JobSeek";
    static final String SKIP = JOB_PATH + "JobSkip";
    static final String RESUME = SESSION + "$1";
    static final String AUDIO_HELPER = "com/luka/carplay/playback/P5092PlaybackAudio";
    static final String HELPER = "com/luka/carplay/playback/NativeEntrySource";
    static final String DSI = "Lorg/dsi/ifc/media/DSIMediaPlayer;";
    static final String DISPATCHER = "Lde/esolutions/fw/util/commons/job/DispatcherBase;";
    static final String[] OWNERS = {CONTENT, SESSION, CONTROLLER, LISTENER, SERVICE, OPEN, FOCUS, URL_JOB, CLOSE, EXTERNAL, WRAPPER, ATTACH, DETACH, ABSTRACT_JOB, SEEK, SKIP, RESUME};
    static final String[] HASHES = {
        "367b3a965fafcdeb8ba080f7de277d4df77167b19a745f51b1bf60224b60cad1",
        "400f10ccdb1ffc4f3d67766334c547193923e9cdff13b7149949b4fae81e1ccf",
        "5dd96a4f5807396122e8eae4e352c12b5c3761c3a893e06d3e0d3e8bb123b487",
        "a3fc515e6aef4ca287842ee0757a114f7c1e1cdf180a68a9bd6f154392df67b6",
        "8c992d569fa3ef1f3a5de3590b04e2b51ab69ec8ef324a01da61600c5265cc44",
        "9a45ef7cbe629cc3a5590c6ba4d37ce12a63ee3310127ef8a99371c6b21296fc",
        "629f6c9a2458295606e484a5745445be25ac8a0494c2f829c338d294389390d0",
        "e8444587bece2bbf4ade3655a576f76864204587be10fdbe139a856ba20d6251",
        "54864697a378961076b01debdfb41416b9ce50c472c9ba0f7915969d2f9f28fd",
        "38f4ce0f3d8cd8245ae2e4c9258512edd4ec80ca1d122a3c952e01b6a3b6c8d6",
        "6572167a97918c084b8d16ebbbc57bba949217c07eb0e2c972e4bb9a34442e17",
        "93fbdb2a8ca8f328755e203b2ad873d0cae3270c5cc1343be34bcd00cbe48945",
        "101e2b77cdff1fad457ddc4de48843229c93730c1df94ea31d74e761e14151ea",
        "35bed6946597bf83221b09e5d39146586ddd27c67514e43a43fd30437dbc55b4",
        "df210ac0e35231629f7e361cbe422358f4f784c48ba8692aa7d03f06b5547242",
        "931ac617c1d45c4eb86a05e6ec17cece070722830ebef49d98b5d97057010c2e",
        "37dd139b006aa44f1ce6dfdf0363985b10dc210df6c3de9b01e9ef0a5a5b26bf"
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

    static InsnList trace(String event, boolean value) {
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ALOAD, 0));
        code.add(new LdcInsnNode(event));
        code.add(value ? new VarInsnNode(ILOAD, 1) : new InsnNode(ICONST_0));
        code.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
        return code;
    }

    static MethodInsnNode call(MethodNode m, String name) {
        MethodInsnNode match = null;
        for (AbstractInsnNode n : m.instructions.toArray()) {
            if (!(n instanceof MethodInsnNode) || !name.equals(((MethodInsnNode)n).name)) continue;
            if (match != null) throw new IllegalArgumentException("Ambiguous " + name);
            match = (MethodInsnNode)n;
        }
        if (match == null) throw new IllegalArgumentException("Missing " + name);
        return match;
    }

    static InsnList player(String job) {
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ALOAD, 0));
        code.add(new MethodInsnNode(INVOKEVIRTUAL, job, "getPlayer", "()" + PLAYER, false));
        return code;
    }

    static InsnList guardReady() {
        InsnList guard = player(URL_JOB);
        guard.add(new VarInsnNode(ALOAD, 0));
        guard.add(new FieldInsnNode(GETFIELD, URL_JOB, "url", "Ljava/lang/String;"));
        guard.add(new VarInsnNode(ALOAD, 0));
        guard.add(new FieldInsnNode(GETFIELD, URL_JOB, "repeat", "Z"));
        guard.add(new MethodInsnNode(INVOKESTATIC, HELPER, "staleReady",
            "(Ljava/lang/Object;Ljava/lang/String;Z)Z", false));
        LabelNode proceed = new LabelNode();
        guard.add(new JumpInsnNode(IFEQ, proceed));
        guard.add(new InsnNode(RETURN));
        guard.add(proceed);
        return guard;
    }

    static MethodInsnNode borrowed() {
        return new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "borrowed", "(Ljava/lang/Object;)Z", false);
    }

    static void guardAudioCalls(ClassNode cls) {
        int count = 0;
        for (MethodNode m : cls.methods) for (AbstractInsnNode n : m.instructions.toArray()) {
            if (!(n instanceof MethodInsnNode)) continue;
            MethodInsnNode old = (MethodInsnNode)n;
            if (!(BASE + "audio/IAudioManager").equals(old.owner)) continue;
            if (!"resumeAudio".equals(old.name) && !"requestVolumelock".equals(old.name)
                    && !"releaseVolumelock".equals(old.name)) continue;
            m.instructions.insertBefore(n, player(cls.name));
            String desc = "(L" + old.owner + ";" + old.desc.substring(1).replace(")", PLAYER + ")");
            m.instructions.set(n, new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, old.name, desc, false));
            count++;
        }
        if (count != (ABSTRACT_JOB.equals(cls.name) ? 5 : 1))
            throw new IllegalArgumentException("Unreviewed Media audio jobs");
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
        if (URL_JOB.equals(cls.name)) {
            InsnList phase = new InsnList();
            phase.add(new VarInsnNode(ALOAD, 0)); phase.add(new VarInsnNode(ALOAD, 0));
            phase.add(new MethodInsnNode(INVOKEVIRTUAL, URL_JOB, "getPlayer",
                "()L" + BASE + "content/media/fileplayer/content/IFilePlayer;", false));
            phase.add(new VarInsnNode(ILOAD, 1));
            phase.add(new MethodInsnNode(INVOKESTATIC, TRACE, "urlPhase",
                "(Ljava/lang/Object;L" + BASE + "content/media/fileplayer/content/IFilePlayer;I)V", false));
            MethodNode state = method(cls, "setState", "(I)V");
            state.instructions.insert(phase);
            int reads = 0;
            for (AbstractInsnNode n : state.instructions.toArray()) {
                if (!(n instanceof MethodInsnNode) || !"getPlaybackMode".equals(((MethodInsnNode)n).name)) continue;
                InsnList read = new InsnList();
                read.add(new VarInsnNode(ALOAD, 0));
                read.add(new MethodInsnNode(INVOKEVIRTUAL, URL_JOB, "getPlayer",
                    "()L" + BASE + "content/media/fileplayer/content/IFilePlayer;", false));
                read.add(new VarInsnNode(ALOAD, 0));
                read.add(new FieldInsnNode(GETFIELD, URL_JOB, "url", "Ljava/lang/String;"));
                read.add(new VarInsnNode(ALOAD, 0));
                read.add(new FieldInsnNode(GETFIELD, URL_JOB, "repeat", "Z"));
                read.add(new MethodInsnNode(INVOKESTATIC, HELPER, "jobMode",
                    "(ILjava/lang/Object;Ljava/lang/String;Z)I", false));
                state.instructions.insert(n, read); reads++;
            }
            if (reads != 1) throw new IllegalArgumentException("Unreviewed mode read");
            MethodNode playback = method(cls, "onPlaybackStateChanged", "()V");
            method(cls, "onPlayerError", "(I)V").instructions.insert(trace("url_player_error", true));
            // The READY branch starts with aload_0; setVideoScaling(). Preserve
            // both stock paths unless a newer terminal callback is queued.
            AbstractInsnNode ready = call(playback, "setVideoScaling").getPrevious();
            if (ready.getOpcode() != ALOAD || ((VarInsnNode) ready).var != 0)
                throw new IllegalArgumentException("Unreviewed READY branch");
            InsnList guard = guardReady();
            guard.add(trace("url_ready", false));
            playback.instructions.insertBefore(ready, guard);
            // The scaling call can overlap a terminal DSI notification.
            playback.instructions.insert(call(playback, "setVideoScaling"), guardReady());
            playback.instructions.insertBefore(call(playback, "resume"), trace("url_resume", false));
            InsnList audible = player(URL_JOB);
            audible.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "audible", "(Z" + PLAYER + ")Z", false));
            playback.instructions.insert(call(playback, "isAudible"), audible);
        } else if (CLOSE.equals(cls.name)) {
            MethodNode close = method(cls, "onActiveSessionDetached", "()V");
            MethodInsnNode release = call(close, "releaseAudio");
            LabelNode released = new LabelNode();
            InsnList guard = new InsnList();
            guard.add(new VarInsnNode(ALOAD, 0));
            guard.add(new FieldInsnNode(GETFIELD, CLOSE, "session", "L" + WRAPPER + ";"));
            guard.add(borrowed());
            guard.add(new JumpInsnNode(IFNE, released));
            close.instructions.insertBefore(release.getPrevious().getPrevious(), guard);
            close.instructions.insert(release, released);
            method(cls, "start", "()V").instructions.insert(trace("close_job_start", false));
            method(cls, "onActiveSessionDetached", "()V").instructions.insert(trace("detach_completed", false));
        } else if (EXTERNAL.equals(cls.name)) {
            method(cls, "audioFocusChanged", "(Z)V").instructions.insert(trace("focus_notification", true));
        } else if (OPEN.equals(cls.name)) {
            cls.fields.add(new FieldNode(ACC_PRIVATE | ACC_FINAL | ACC_SYNTHETIC,
                "carplayClient", "Ljava/lang/Object;", null, null));
            MethodNode ctor = method(cls, "<init>", "(Lde/audi/atip/log/LogChannel;L" + BASE
                + "content/media/fileplayer/IFilePlayerController;Lde/audi/atip/interapp/media/IMediaFilePlayerSession;)V");
            int returns = 0;
            for (AbstractInsnNode n : ctor.instructions.toArray()) if (n.getOpcode() == RETURN) {
                InsnList store = new InsnList();
                store.add(new VarInsnNode(ALOAD, 0)); store.add(new VarInsnNode(ALOAD, 3));
                store.add(new FieldInsnNode(PUTFIELD, OPEN, "carplayClient", "Ljava/lang/Object;"));
                ctor.instructions.insertBefore(n, store); returns++;
            }
            if (returns != 1) throw new IllegalArgumentException("Unreviewed open constructor");
            InsnList begin = new InsnList();
            begin.add(new VarInsnNode(ALOAD, 0));
            begin.add(new FieldInsnNode(GETFIELD, OPEN, "carplayClient", "Ljava/lang/Object;"));
            begin.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "activating", "(Ljava/lang/Object;)V", false));
            method(cls, "start", "()V").instructions.insert(begin);
            int attaches = 0;
            for (MethodNode m : cls.methods) for (AbstractInsnNode n : m.instructions.toArray())
                if (n instanceof MethodInsnNode && "attachSession".equals(((MethodInsnNode)n).name)) {
                    InsnList code = new InsnList();
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new FieldInsnNode(GETFIELD, OPEN, "carplayClient", "Ljava/lang/Object;"));
                    code.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "attaching", "(Ljava/lang/Object;)V", false));
                    m.instructions.insertBefore(n, code); attaches++;
                }
            if (attaches != 2) throw new IllegalArgumentException("Unreviewed open attachment count " + attaches);
        } else if (WRAPPER.equals(cls.name)) {
            cls.interfaces.add(AUDIO_HELPER + "$Wrapped");
            MethodNode owner = getter(cls, "carplayRouteOwner", "Ljava/lang/Object;");
            owner.instructions.add(new FieldInsnNode(GETFIELD, WRAPPER, "clientSession",
                "Lde/audi/atip/interapp/media/IMediaPlayerSession;"));
            owner.instructions.add(new InsnNode(ARETURN));
        } else if (ATTACH.equals(cls.name)) {
            MethodNode start = method(cls, "start", "()V");
            LabelNode stock = new LabelNode();
            InsnList route = new InsnList();
            route.add(new VarInsnNode(ALOAD, 0));
            route.add(new FieldInsnNode(GETFIELD, ATTACH, "session", "Lde/audi/atip/interapp/media/IMediaFilePlayerSession;"));
            route.add(borrowed());
            route.add(new JumpInsnNode(IFEQ, stock));
            route.add(trace("attach_borrowed", false));
            route.add(new VarInsnNode(ALOAD, 0));
            route.add(new MethodInsnNode(INVOKESPECIAL, ATTACH, "finishJob", "()V", false));
            route.add(new InsnNode(RETURN));
            route.add(stock);
            start.instructions.insert(route);
        } else if (DETACH.equals(cls.name)) {
            MethodNode finish = method(cls, "finishJob", "()V");
            LabelNode clear = new LabelNode();
            InsnList gate = player(DETACH);
            gate.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "borrowedPlayer", "(" + PLAYER + ")Z", false));
            gate.add(new JumpInsnNode(IFNE, clear));
            finish.instructions.insert(call(finish, "releaseAudio"), clear);
            finish.instructions.insert(gate);
        } else if (ABSTRACT_JOB.equals(cls.name) || SEEK.equals(cls.name) || SKIP.equals(cls.name)) {
            guardAudioCalls(cls);
        } else if (RESUME.equals(cls.name)) {
            // Keep the stock session identity check. Reuse its JobResume enqueue
            // block and return before the unconditional Media resumeAudio call.
            MethodNode run = method(cls, "run", "()V");
            MethodInsnNode audible = call(run, "isAudible");
            LabelNode enqueue = new LabelNode(), stock = new LabelNode(), done = new LabelNode();
            AbstractInsnNode queue = call(run, "access$1600").getPrevious().getPrevious().getPrevious();
            run.instructions.insertBefore(queue, enqueue);
            InsnList guard = new InsnList();
            guard.add(new VarInsnNode(ALOAD, 0));
            guard.add(new FieldInsnNode(GETFIELD, RESUME, "this$1", "L" + SESSION + ";"));
            guard.add(new MethodInsnNode(INVOKEVIRTUAL, SESSION, "getSession", "()L" + WRAPPER + ";", false));
            guard.add(new InsnNode(DUP));
            guard.add(borrowed());
            guard.add(new JumpInsnNode(IFEQ, stock));
            guard.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "canResume", "(Ljava/lang/Object;)Z", false));
            guard.add(new JumpInsnNode(IFNE, enqueue));
            guard.add(new InsnNode(RETURN));
            guard.add(stock); guard.add(new InsnNode(POP));
            AbstractInsnNode begin = audible;
            for (int k = 0; k < 5; k++) begin = begin.getPrevious();
            run.instructions.insertBefore(begin, guard);
            InsnList after = new InsnList();
            after.add(new VarInsnNode(ALOAD, 0));
            after.add(new FieldInsnNode(GETFIELD, RESUME, "this$1", "L" + SESSION + ";"));
            after.add(new MethodInsnNode(INVOKEVIRTUAL, SESSION, "getSession", "()L" + WRAPPER + ";", false));
            after.add(borrowed());
            after.add(new JumpInsnNode(IFEQ, done)); after.add(new InsnNode(RETURN)); after.add(done);
            run.instructions.insert(call(run, "enqueue"), after);
        } else if (FOCUS.equals(cls.name)) {
            cls.interfaces.add(AUDIO_HELPER + "$Replay");
            MethodNode replay = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, "playbackReplay", "()V", null, null);
            replay.instructions.add(new VarInsnNode(ALOAD, 0));
            replay.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, FOCUS, "run", "()V", false));
            replay.instructions.add(new InsnNode(RETURN)); cls.methods.add(replay);
            MethodNode request = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, "playbackRequestFocus", "()V", null, null);
            request.instructions.add(new VarInsnNode(ALOAD, 0));
            request.instructions.add(new FieldInsnNode(GETFIELD, FOCUS, "this$1", "L" + FOCUS_CLIENT + ";"));
            request.instructions.add(new MethodInsnNode(INVOKESTATIC, FOCUS_CLIENT, "access$2200",
                "(L" + FOCUS_CLIENT + ";)L" + AUDIO_MANAGER + ";", false));
            request.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, AUDIO_MANAGER, "requestAudioFocus", "()V", false));
            request.instructions.add(new InsnNode(RETURN)); cls.methods.add(request);
            MethodNode run = method(cls, "run", "()V");
            int matches = 0;
            for (AbstractInsnNode n : run.instructions.toArray())
                if (n instanceof VarInsnNode && n.getOpcode() == ISTORE && ((VarInsnNode)n).var == 1) {
                    InsnList code = new InsnList();
                    code.add(new VarInsnNode(ILOAD, 1));
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new FieldInsnNode(GETFIELD, FOCUS, "val$pTerminalID", "I"));
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new FieldInsnNode(GETFIELD, FOCUS, "val$pAppId", "I"));
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new FieldInsnNode(GETFIELD, FOCUS, "this$1", "L" + FOCUS_CLIENT + ";"));
                    code.add(new MethodInsnNode(INVOKESTATIC, FOCUS_CLIENT, "access$2200",
                        "(L" + FOCUS_CLIENT + ";)L" + AUDIO_MANAGER + ";", false));
                    code.add(new MethodInsnNode(INVOKESTATIC, AUDIO_MANAGER, "access$2000",
                        "(L" + AUDIO_MANAGER + ";)Lde/audi/app/terminalmode/IContext;", false));
                    code.add(new MethodInsnNode(INVOKEINTERFACE, "de/audi/app/terminalmode/IContext",
                        "getDispatcher", "()" + DISPATCHER, true));
                    code.add(new VarInsnNode(ALOAD, 0));
                    code.add(new FieldInsnNode(GETFIELD, FOCUS, "this$1", "L" + FOCUS_CLIENT + ";"));
                    code.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "resolve",
                        "(ZIIL" + AUDIO_HELPER + "$Replay;" + DISPATCHER + "Ljava/lang/Object;)Z", false));
                    code.add(new VarInsnNode(ISTORE, 1));
                    run.instructions.insert(n, code); matches++;
                }
            if (matches != 1) throw new IllegalArgumentException("Unreviewed focus calculation");
        } else if (SERVICE.equals(cls.name)) {
            cls.interfaces.add(HELPER + "$MediaOwner");
            MethodNode m = getter(cls, "carplayDispatcher", DISPATCHER);
            m.instructions.add(new FieldInsnNode(GETFIELD, SERVICE, "mediaDispatcher", DISPATCHER));
            m.instructions.add(new InsnNode(ARETURN));
        } else if (CONTENT.equals(cls.name)) {
            cls.interfaces.add(HELPER + "$Content");
            MethodNode changed = method(cls, "audioStateChanged", "(L" + BASE + "audio/AudioState;)V");
            InsnList gate = new InsnList();
            LabelNode normal = new LabelNode();
            gate.add(new VarInsnNode(ALOAD, 0));
            gate.add(new MethodInsnNode(INVOKESTATIC, AUDIO_HELPER, "borrowedPlayer", "(" + PLAYER + ")Z", false));
            gate.add(new JumpInsnNode(IFEQ, normal));
            gate.add(new InsnNode(RETURN)); gate.add(normal);
            changed.instructions.insert(call(changed, "setAudioState"), gate);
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
            MethodNode mode = getter(cls, "carplayModeReady", "Z");
            mode.instructions.add(new FieldInsnNode(GETFIELD, CONTENT, "filePlayerState",
                "L" + BASE + "content/media/fileplayer/content/FilePlayerStateImpl;"));
            mode.instructions.add(new MethodInsnNode(INVOKESTATIC, HELPER, "modeReady", "(Ljava/lang/Object;)Z", false));
            mode.instructions.add(new InsnNode(IRETURN));
            MethodNode cancel = new MethodNode(ACC_PUBLIC | ACC_SYNTHETIC, "carplayCancelURL",
                "(Ljava/lang/Object;)V", null, null);
            cls.methods.add(cancel);
            InsnList c = cancel.instructions;
            LabelNode done = new LabelNode();
            c.add(new VarInsnNode(ALOAD, 0)); c.add(new VarInsnNode(ALOAD, 1));
            c.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT, "carplayActive", "(Ljava/lang/Object;)Z", false));
            c.add(new JumpInsnNode(IFEQ, done));
            String queue = BASE + "queue/Queue";
            String job = BASE + "queue/IQueueJob";
            c.add(new VarInsnNode(ALOAD, 0));
            c.add(new FieldInsnNode(GETFIELD, CONTENT, "filePlayerContentQueue", "L" + queue + ";"));
            c.add(new VarInsnNode(ASTORE, 2));
            c.add(new VarInsnNode(ALOAD, 2));
            c.add(new MethodInsnNode(INVOKEVIRTUAL, queue, "getRunningJob", "()L" + job + ";", false));
            c.add(new VarInsnNode(ASTORE, 3));
            c.add(new VarInsnNode(ALOAD, 3));
            c.add(new TypeInsnNode(INSTANCEOF, BASE + "content/media/fileplayer/content/JobPlayURL"));
            c.add(new JumpInsnNode(IFEQ, done));
            c.add(new VarInsnNode(ALOAD, 2));
            c.add(new InsnNode(ICONST_1)); c.add(new TypeInsnNode(ANEWARRAY, "java/lang/Class"));
            c.add(new InsnNode(DUP)); c.add(new InsnNode(ICONST_0)); c.add(new VarInsnNode(ALOAD, 3));
            c.add(new MethodInsnNode(INVOKEVIRTUAL, "java/lang/Object", "getClass", "()Ljava/lang/Class;", false));
            c.add(new InsnNode(AASTORE));
            c.add(new MethodInsnNode(INVOKEVIRTUAL, queue, "abort", "([Ljava/lang/Class;)V", false));
            c.add(new VarInsnNode(ALOAD, 3)); c.add(new LdcInsnNode("url_abort_completed"));
            c.add(new InsnNode(ICONST_0));
            c.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
            c.add(done); c.add(new InsnNode(RETURN));
        } else if (CONTROLLER.equals(cls.name)) {
            MethodNode modeRequest = method(cls, "setPlaybackMode", "(I)Z");
            modeRequest.instructions.insert(trace("mode_request", true));
            int sends = 0;
            for (AbstractInsnNode n : modeRequest.instructions.toArray()) {
                if (n instanceof MethodInsnNode && "setPlaybackMode".equals(((MethodInsnNode)n).name)) {
                    modeRequest.instructions.insert(n, trace("mode_sent", true));
                    sends++;
                }
            }
            if (sends != 1) throw new IllegalArgumentException("Unreviewed mode submission");
            cls.interfaces.add(HELPER + "$Target");
            cls.fields.add(new FieldNode(ACC_VOLATILE | ACC_SYNTHETIC, "carplayConfirmedMode",
                "Ljava/lang/Object;", null, null));
            MethodNode mode = getter(cls, "carplayMode", "Ljava/lang/Object;");
            mode.instructions.add(new FieldInsnNode(GETFIELD, CONTROLLER, "carplayConfirmedMode", "Ljava/lang/Object;"));
            mode.instructions.add(new InsnNode(ARETURN));
            for (MethodNode change : new MethodNode[] {method(cls, "setPlaybackMode", "(I)Z"),
                    method(cls, "addDSIService", "(Lorg/dsi/ifc/base/DSIBase;)V"),
                    method(cls, "removeDSIService", "()V"), method(cls, "deinit", "()V")}) {
                InsnList clear = new InsnList();
                clear.add(new VarInsnNode(ALOAD, 0)); clear.add(new InsnNode(ACONST_NULL));
                clear.add(new FieldInsnNode(PUTFIELD, CONTROLLER, "carplayConfirmedMode", "Ljava/lang/Object;"));
                change.instructions.insert(clear);
            }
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
            MethodNode mode = getter(cls, "carplayModeReady", "Z");
            outer(mode.instructions);
            mode.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT, "carplayModeReady", "()Z", false));
            mode.instructions.add(new InsnNode(IRETURN));
            MethodNode cancel = getter(cls, "carplayCancelURL", "V");
            outer(cancel.instructions);
            cancel.instructions.add(new VarInsnNode(ALOAD, 0));
            cancel.instructions.add(new FieldInsnNode(GETFIELD, SESSION, "session",
                "L" + BASE + "content/media/fileplayer/FilePlayerSession;"));
            cancel.instructions.add(new MethodInsnNode(INVOKEVIRTUAL, CONTENT,
                "carplayCancelURL", "(Ljava/lang/Object;)V", false));
            cancel.instructions.add(new InsnNode(RETURN));
        } else {
            InsnList incoming = new InsnList();
            incoming.add(new VarInsnNode(ALOAD, 0));
            incoming.add(new FieldInsnNode(GETFIELD, LISTENER, "controller", "L" + CONTROLLER + ";"));
            incoming.add(new VarInsnNode(ILOAD, 1));
            incoming.add(new VarInsnNode(ILOAD, 2));
            incoming.add(new MethodInsnNode(INVOKESTATIC, HELPER, "playbackState",
                "(L" + HELPER + "$Target;II)V", false));
            method(cls, "updatePlaybackState", "(II)V").instructions.insert(incoming);
            InsnList url = new InsnList();
            url.add(new VarInsnNode(ALOAD, 0));
            url.add(new FieldInsnNode(GETFIELD, LISTENER, "controller", "L" + CONTROLLER + ";"));
            url.add(new VarInsnNode(ALOAD, 1));
            url.add(new MethodInsnNode(INVOKESTATIC, HELPER, "urlResponse",
                "(L" + HELPER + "$Target;Ljava/lang/String;)V", false));
            method(cls, "responseSetPlaybackURL", "(Ljava/lang/String;)V").instructions.insert(url);
            InsnList observe = trace("mode_callback", true);
            observe.add(new VarInsnNode(ALOAD, 0));
            observe.add(new FieldInsnNode(GETFIELD, LISTENER, "controller", "L" + CONTROLLER + ";"));
            observe.add(new InsnNode(DUP));
            observe.add(new VarInsnNode(ILOAD, 1)); observe.add(new VarInsnNode(ILOAD, 2));
            observe.add(new MethodInsnNode(INVOKESTATIC, HELPER, "observedMode",
                "(L" + HELPER + "$Target;II)Ljava/lang/Object;", false));
            observe.add(new FieldInsnNode(PUTFIELD, CONTROLLER, "carplayConfirmedMode", "Ljava/lang/Object;"));
            method(cls, "updatePlaybackMode", "(II)V").instructions.insert(observe);
            InsnList error = trace("dsi_error_code", true);
            error.add(new VarInsnNode(ALOAD, 0)); error.add(new LdcInsnNode("dsi_error_request"));
            error.add(new VarInsnNode(ILOAD, 3));
            error.add(new MethodInsnNode(INVOKESTATIC, TRACE, "event", "(Ljava/lang/Object;Ljava/lang/String;I)V", false));
            method(cls, "asyncException", "(ILjava/lang/String;I)V").instructions.insert(error);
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
