import com.luka.carplay.bus.CarplayBus;
import com.luka.carplay.playback.*;
import de.audi.atip.interapp.media.*;
import de.esolutions.fw.util.commons.job.*;
import org.dsi.ifc.media.DSIMediaPlayer;
import de.audi.atip.hmi.view.IDisplayManager;
import de.audi.atip.hmi.view.IDisplayListener;
import java.lang.reflect.*;
import java.util.concurrent.*;

/** Host-only HMI process: real CPHB, actor, adapter and NativeEntrySource. */
public final class PlaybackEndpointFixture implements InvocationHandler {
    final ScheduledExecutorService nativeQueue = Executors.newSingleThreadScheduledExecutor();
    final class Owner extends DispatcherBase {
        final BlockingQueue<Runnable> jobs = new LinkedBlockingQueue<Runnable>();
        final Thread thread;
        Owner() {
            super("playback-fixture", null, null, null);
            thread = new Thread(new Runnable() { public void run() {
                try { while (!Thread.currentThread().isInterrupted()) jobs.take().run(); }
                catch (InterruptedException done) { }
            } });
            thread.start();
        }
        public boolean isDispatchThread() { return Thread.currentThread() == thread; }
        public Job execute(Object task) { jobs.add((Runnable) task); return null; }
        public Job execute(final Object task, long delay) {
            nativeQueue.schedule(new Runnable() { public void run() { jobs.add((Runnable) task); } }, delay, TimeUnit.MILLISECONDS);
            return null;
        }
    }
    final Owner owner = new Owner();
    final Object controller = new Object();
    final DSIMediaPlayer target = (DSIMediaPlayer) proxy(DSIMediaPlayer.class);
    final IMediaFileSessionPlayer player = (IMediaFileSessionPlayer) Proxy.newProxyInstance(
        getClass().getClassLoader(), new Class[] {IMediaFileSessionPlayer.class, NativeEntrySource.Handle.class}, this);
    volatile IMediaFilePlayerSession client;
    volatile boolean active;
    volatile long entry;
    volatile String url;
    volatile int opens, closes, seeks, lastSeek;
    int displayContext = 78, switches, scalings;
    volatile boolean scopeChecked;
    int firstGeneration = -1;
    final Object focusClient = new Object();
    int sharedFocus;
    boolean focus(final int app) {
        P5092PlaybackAudio.Replay callback = new P5092PlaybackAudio.Replay() {
            public void playbackRequestFocus() { focus(43); }
            public boolean playbackMediaStarted() { return true; }
            public void playbackReplay() { focus(app); }
        };
        return P5092PlaybackAudio.resolve(app == 43, 0, app, callback, owner, focusClient);
    }

    Object proxy(Class type) { return Proxy.newProxyInstance(getClass().getClassLoader(), new Class[] {type}, this); }
    public Object invoke(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if ("carplayModeReady".equals(name)) return Boolean.TRUE;
        if ("carplayCancelURL".equals(name)) return null;
        if ("carplayController".equals(name)) return controller;
        if ("carplayTarget".equals(name)) return target;
        if ("carplayDispatcher".equals(name)) return owner;
        if ("carplayActive".equals(name)) return active;
        if ("toString".equals(name)) return "private-playback-fixture";
        if ("open".equals(name)) {
            assertOwner();
            client = (IMediaFilePlayerSession) args[0]; active = true; entry = 0; opens++;
            P5092PlaybackAudio.activating(client);
            if (!focus(2)) throw new AssertionError("native FilePlayer stole phone audio");
            sharedFocus++;
            client.updateVideoContext(25);
            client.onActive(player); client.updateState(opens == 3
                ? IMediaPlayerSession.STATE_STOPPED_WITH_ERROR : IMediaPlayerSession.STATE_PLAYING);
        } else if ("close".equals(name)) {
            assertOwner();
            final IMediaFilePlayerSession ending = (IMediaFilePlayerSession) args[0];
            active = false; closes++;
            owner.execute(new Runnable() { public void run() {
                if (client == ending) client = null;
                focus(43);
                ending.onClose();
            } }, 40);
        } else if ("getExtends".equals(name)) {
            assertOwner(); if (((Integer) args[0]).intValue() != 16) throw new AssertionError("wrong viewport layer");
            return new int[] {1024, 480};
        } else if ("getDisplayables".equals(name)) {
            assertOwner(); int context = ((Integer) args[0]).intValue();
            if (context == 78) return new int[] {16, 59};
            if (context == 25) return new int[] {16, 43};
            if (context == 26) return new int[] {16, 44};
            throw new AssertionError("wrong display context");
        } else if ("getCurrentContextID".equals(name)) {
            assertOwner(); if (((Integer) args[0]).intValue() != 0) throw new AssertionError("not main terminal");
            return new Integer(displayContext);
        } else if ("switchContext".equals(name)) {
            assertOwner(); if (((Integer) args[1]).intValue() != 0) throw new AssertionError("context/terminal swapped");
            displayContext = ((Integer) args[0]).intValue(); switches++;
            // Fourth session receives its VideoContext, but the display never ACKs the take.
            // Its restore is still ACKed so shutdown can complete.
            if (args[2] != null && (opens != 4 || displayContext == 78))
                ((IDisplayListener) args[2]).activeContext(displayContext, 0);
        } else if ("setVideoScaling".equals(name)) {
            assertOwner(); if (((Integer) args[0]).intValue() != 0 || ((Integer) args[1]).intValue() != 0
                || ((Integer) args[2]).intValue() != 1024 || ((Integer) args[3]).intValue() != 480)
                throw new AssertionError("wrong viewport");
            scalings++;
        } else if ("play".equals(name)) {
            assertOwner(); url = (String) args[0]; entry++;
            final long id = entry;
            nativeQueue.schedule(new Runnable() { public void run() {
                NativeEntrySource.position(controller, id, 0, 120000, 1);
            } }, 1, TimeUnit.MILLISECONDS);
        } else if ("requestFullyQualifiedName".equals(name)) {
            assertOwner();
            final long request = ((Long) args[0]).longValue();
            final long tag = request & NativeEntrySource.FENCE_MASK;
            final String value = tag == NativeEntrySource.URL_TAG ? url : String.format("%016x", entry);
            nativeQueue.schedule(new Runnable() { public void run() {
                NativeEntrySource.response(controller, request, value);
            } }, 1, TimeUnit.MILLISECONDS);
        } else if ("setEntry".equals(name)) {
            assertOwner();
            if (!active || ((Long) args[0]).longValue() != entry) throw new AssertionError("wrong native seek owner");
            lastSeek = ((Integer) args[1]).intValue(); seeks++;
        } else if ("pause".equals(name) || "resume".equals(name)) {
            assertOwner();
            client.updateState("pause".equals(name) ? IMediaPlayerSession.STATE_PAUSED : IMediaPlayerSession.STATE_PLAYING);
        }
        else throw new AssertionError("Unexpected operation " + name);
        return null;
    }
    void assertOwner() { if (!owner.isDispatchThread()) throw new AssertionError("off-owner FilePlayer call"); }
    void run() throws Exception {
        final CarplayBus bus = CarplayBus.getInstance();
        focus(1);
        final PlaybackEndpoint actor = new PlaybackEndpoint((IMediaFilePlayerService) proxy(IMediaFilePlayerService.class),
            owner, new NativeEntrySource(), new P5092VideoDisplay((IDisplayManager) proxy(IDisplayManager.class)), P5092PlaybackAudio.INSTANCE,
            new PlaybackEndpoint.Peer() {
                public boolean callActive() { return false; }
                public int generation() { return bus.currentGeneration(); }
                public boolean event(int generation, byte[] data) {
                    return bus.sendScoped(CarplayBus.CMD_PLAYBACK_EVENT, CarplayBus.FLAG_BINARY,
                        data, data.length, generation);
                }
                public boolean reply(int generation, byte[] payload) {
                    return bus.sendScoped(CarplayBus.CMD_PLAYBACK_REPLY, CarplayBus.FLAG_BINARY,
                        payload, payload.length, generation);
                }
            }, new PlaybackEndpoint.Clock() { public long now() { return System.nanoTime() / 1000000; } });
        bus.on(CarplayBus.EVT_PLAYBACK, actor);
        bus.start();
        nativeQueue.scheduleAtFixedRate(new Runnable() { public void run() {
            int current = bus.currentGeneration();
            if (firstGeneration == -1 && current != -1) firstGeneration = current;
            if (current != -1 && firstGeneration != -1 && current != firstGeneration) {
                byte[] stale = PlaybackWire.reply(1, 1, PlaybackWire.OK);
                if (bus.sendScoped(CarplayBus.CMD_PLAYBACK_REPLY, CarplayBus.FLAG_BINARY,
                        stale, stale.length, firstGeneration)) throw new AssertionError("stale ACK crossed socket generation");
                scopeChecked = true;
            }
            actor.pulse();
        } }, 0, 20, TimeUnit.MILLISECONDS);
        System.out.println("PLAYBACK_READY"); System.out.flush();
        System.in.read();
        actor.close();
        long end = System.nanoTime() + TimeUnit.SECONDS.toNanos(3);
        while (!actor.isClosed() && System.nanoTime() < end) Thread.sleep(10);
        bus.stop(); nativeQueue.shutdownNow(); owner.thread.interrupt(); owner.thread.join(1000);
        if (sharedFocus != opens || !actor.isClosed() || opens < 3 || closes < 3 || seeks < 4 || lastSeek != 90999 || !scopeChecked || switches < 4 || scalings < 2 || displayContext != 78)
            throw new AssertionError("incomplete actor/native/epoch checks " + opens + "/" + closes + "/" + seeks + "/" + lastSeek + "/" + scopeChecked);
        System.out.println("PLAYBACK_HMI_PASS");
    }
    public static void main(String[] args) throws Exception { new PlaybackEndpointFixture().run(); }
}
