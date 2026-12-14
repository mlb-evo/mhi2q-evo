import com.luka.carplay.playback.P5092PlaybackAudio;
import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.app.media.content.media.fileplayer.JobSessionOpen;
import de.audi.app.media.content.media.fileplayer.IFilePlayerController;
import de.audi.app.media.queue.IQueueExecutionContext;
import de.audi.atip.interapp.media.IMediaFilePlayerSession;
import de.audi.atip.log.LogChannel;
import de.esolutions.fw.util.commons.job.DispatcherBase;
import de.esolutions.fw.util.commons.job.Job;
import java.lang.reflect.*;
import java.util.ArrayList;

/** Real lease + real patched stock open job; only terminal/hardware services are doubled. */
public final class P5092PlaybackAudioTest implements P5092FilePlayer.Permission {
    static final class Queue extends DispatcherBase {
        final ArrayList tasks = new ArrayList(); boolean refuse;
        Queue() { super("focus-test", null, null, null); }
        public Job execute(Object task) {
            if (refuse) throw new IllegalStateException("fixture stopped");
            tasks.add(task); return null;
        }
        void drain() { while (!tasks.isEmpty()) ((Runnable)tasks.remove(0)).run(); }
    }
    final Queue queue = new Queue();
    final Object client = new Object();
    boolean permitted = true;
    int replays;
    final P5092PlaybackAudio audio = P5092PlaybackAudio.INSTANCE;
    public boolean allowed() { return permitted; }
    static void check(boolean value, String message) { if (!value) throw new AssertionError(message); }
    final class Callback implements P5092PlaybackAudio.Replay {
        final int app; final Object source; boolean result;
        Callback(int app, Object source) { this.app = app; this.source = source; }
        boolean run() {
            return result = P5092PlaybackAudio.resolve(app == 43, 0, app, this, queue, source);
        }
        public void playbackRequestFocus() { throw new AssertionError("unexpected request"); }
        public void playbackReplay() { replays++; run(); }
    }
    Callback focus(int app) { Callback c = new Callback(app, client); c.run(); return c; }
    static final LogChannel LOG = new LogChannel() {
        public void log(int l, String m, Object a, Object b, Object c, Object d, long x, long y, long z, int f, Throwable t) {}
        public void log(int l, int m, Object a, Object b, Object c, Object d, long x, long y, long z, int f, Throwable t) {}
    };
    Object proxy(Class type, InvocationHandler handler) {
        return Proxy.newProxyInstance(getClass().getClassLoader(), new Class[] {type}, handler);
    }
    IMediaFilePlayerSession session() {
        return (IMediaFilePlayerSession)proxy(IMediaFilePlayerSession.class, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) {
                if ("getName".equals(m.getName())) return "owned FilePlayer";
                if ("getAudioConnection".equals(m.getName())) return new Integer(201);
                if ("getType".equals(m.getName())) return new Integer(0);
                return null;
            }
        });
    }
    void nativeOpen(IMediaFilePlayerSession item, final boolean expected) {
        IFilePlayerController controller = (IFilePlayerController)proxy(IFilePlayerController.class, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) {
                if ("activateFilePlayer".equals(m.getName())) {
                    check(focus(2).result == expected, "stock activation lost or stole CarPlay focus");
                    return Boolean.TRUE;
                }
                return null;
            }
        });
        IQueueExecutionContext execution = (IQueueExecutionContext)proxy(IQueueExecutionContext.class, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) { return null; }
        });
        new JobSessionOpen(LOG, controller, item).start(execution);
    }
    void run() throws Exception {
        Object owner = new Object();
        check(!audio.begin(owner, this), "unknown focus accepted");
        focus(1); check(!audio.begin(owner, this), "radio focus acquired without phone grant");
        focus(43); check(audio.begin(owner, this), "phone focus refused");
        P5092PlaybackAudio.activating(new Object());
        check(!focus(2).result && !audio.current(owner), "foreign native activation shared focus");
        audio.end(owner);

        focus(43);
        IMediaFilePlayerSession actual = session();
        check(audio.begin(actual, this), "native client lease refused");
        nativeOpen(actual, true); // executes the pinned JobSessionOpen.start seam
        check(audio.current(actual), "native Media transition revoked owned session");
        check(!focus(1).result && !audio.current(actual), "radio preemption masked");
        audio.end(actual); queue.drain();

        focus(43); actual = session(); check(audio.begin(actual, this), "phone focus refused");
        nativeOpen(session(), false); // another stock FilePlayer client must stay ordinary Media
        check(!audio.current(actual), "another Boardbook client retained own lease"); audio.end(actual);

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        Callback internal = focus(2); check(internal.result, "native focus not shared");
        IFilePlayerController otherController = (IFilePlayerController)proxy(IFilePlayerController.class, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) {
                if (m.getReturnType() == Boolean.TYPE) return Boolean.FALSE; // already Media, not this client
                return null;
            }
        });
        IQueueExecutionContext otherQueue = (IQueueExecutionContext)proxy(IQueueExecutionContext.class, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) { return null; }
        });
        new JobSessionOpen(LOG, otherController, session()).start(otherQueue);
        check(!audio.current(owner), "foreign attach without new physical focus retained lease");
        queue.drain(); check(!internal.result, "foreign attach did not restore ordinary Media focus");
        audio.end(owner);
        replays = 0;

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        Callback media = focus(2); check(media.result, "internal Media not shared");
        audio.end(owner); check(!audio.current(owner), "end kept lease");
        queue.drain(); check(!media.result && replays == 1, "physical Media focus not reconciled");

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        focus(2); audio.end(owner); focus(1); queue.drain();
        check(replays == 1, "stale replay overwrote newer radio selection");

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        check(focus(2).result, "internal Media not shared"); permitted = false;
        check(!audio.current(owner) && !focus(2).result, "Park/lease revocation ignored");
        audio.end(owner); permitted = true;

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        Callback replacement = new Callback(2, new Object());
        check(!replacement.run() && !audio.current(owner), "new focus provider inherited old lease"); audio.end(owner);

        focus(43); check(audio.begin(owner, this), "lease refused"); P5092PlaybackAudio.activating(owner);
        focus(2); queue.refuse = true;
        try { audio.end(owner); throw new AssertionError("dispatcher refusal ignored"); }
        catch (IllegalStateException expected) {}
        check(!audio.current(owner), "dispatcher failure retained focus authority");
        queue.refuse = false; focus(43);
        Class callback = Class.forName("de.audi.app.terminalmode.audio.AudioManager$AudioFocusClient$1");
        check(P5092PlaybackAudio.Replay.class.isAssignableFrom(callback), "stock replay seam missing");
    }
    static final class AtFocusSink extends RuntimeException {}
    Boolean stockValue = Boolean.TRUE;
    void field(Object target, String name, Object value) throws Exception {
        Field f = target.getClass().getDeclaredField(name); f.setAccessible(true); f.set(target, value);
    }
    Object blank(Class type) throws Exception {
        Class u = Class.forName("sun.misc.Unsafe"); Field f = u.getDeclaredField("theUnsafe"); f.setAccessible(true);
        return u.getMethod("allocateInstance", new Class[] {Class.class}).invoke(f.get(null), new Object[] {type});
    }
    Object inert(final Class type) {
        return proxy(type, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) {
                if ("getDispatcher".equals(m.getName())) return queue;
                if ("accept".equals(m.getName()) && type.getName().endsWith(".Property")) {
                    stockValue = (Boolean)a[0]; throw new AtFocusSink();
                }
                if ("get".equals(m.getName()) && type.getName().endsWith(".Property")) return stockValue;
                Class result = m.getReturnType();
                if (result.isInterface()) return inert(result);
                if (result == Integer.TYPE) return new Integer(0);
                if (result == Boolean.TYPE) return Boolean.FALSE;
                return null;
            }
        });
    }
    Runnable rawFocus(Object rawClient, int app) throws Exception {
        Class type = Class.forName("de.audi.app.terminalmode.audio.AudioManager$AudioFocusClient$1");
        Constructor ctor = type.getDeclaredConstructors()[0]; ctor.setAccessible(true);
        return (Runnable)ctor.newInstance(new Object[] {rawClient, "focus fixture", new Integer(0), new Integer(app)});
    }
    void stockFocus(Object rawClient, int app, boolean expected) throws Exception {
        try { rawFocus(rawClient, app).run(); throw new AssertionError("did not reach stock focus sink"); }
        catch (AtFocusSink reached) { check(stockValue.booleanValue() == expected, "wrong value at REAL stock focus sink"); }
    }
    int requests;
    void beforeAttach(Object owner) {
        focus(43);
        check(audio.begin(owner, this), "missing initial grant");
        P5092PlaybackAudio.activating(owner);
        P5092PlaybackAudio.requestingRoute(new Object(), 201);
        P5092PlaybackAudio.requestingRoute(owner, 0);
        check(!P5092PlaybackAudio.internalPause(queue), "foreign route masked");
    }

    void afterAttach(Object owner) throws Exception {
        check(!P5092PlaybackAudio.internalPause(new Queue()), "foreign dispatcher masked");
        Class syncType = Class.forName("de.audi.app.terminalmode.audio.AudibleStateSyncer");
        Object sync = blank(syncType);
        field(sync, "context", inert(Class.forName("de.audi.app.terminalmode.IContext")));
        Class state = Class.forName("de.audi.app.terminalmode.events.PlaybackInfoChangedEvent$PlaybackState");
        field(sync, "playbackState", state.getField("PLAYING").get(null));
        Object listener = blank(Class.forName(syncType.getName() + "$AudioStateListener"));
        field(listener, "this$0", sync);
        Method pause = listener.getClass().getDeclaredMethod("onPause", new Class[0]);
        pause.setAccessible(true);
        pause.invoke(listener, new Object[0]);
        check(!P5092PlaybackAudio.internalPause(queue), "second pause suppressed");
        P5092PlaybackAudio.requestingRoute(owner, 201);
        P5092PlaybackAudio.routeReady(owner);
        check(!P5092PlaybackAudio.internalPause(queue), "pause after attach suppressed");
        P5092PlaybackAudio.requestingRoute(owner, 201);
        permitted = false;
        check(!P5092PlaybackAudio.internalPause(queue), "pause during call or Park loss suppressed");
        permitted = true;
        P5092PlaybackAudio.requestingRoute(owner, 201);
        focus(1);
        check(!P5092PlaybackAudio.internalPause(queue), "radio masked");
        audio.end(owner);
    }
    void runStockCallback() throws Exception {
        Object manager = blank(Class.forName("de.audi.app.terminalmode.audio.AudioManager"));
        field(manager, "logger", LOG); field(manager, "audioContextMutex", new Object());
        field(manager, "context", inert(Class.forName("de.audi.app.terminalmode.IContext")));
        field(manager, "audioFocusModel", inert(Class.forName("de.audi.atip.hmi.modelaccess.ChoiceModelApp")));
        field(manager, "audioFocusOnFront", inert(Class.forName("de.audi.atip.utils.reactive.properties.Property")));
        Class clientType = Class.forName("de.audi.app.terminalmode.audio.AudioManager$AudioFocusClient");
        Object rawClient = blank(clientType); field(rawClient, "this$0", manager);
        Object owner = new Object();
        Class focusManager = Class.forName("de.audi.atip.audio.IAudioFocusManager");
        field(manager, "audioFocusManager", proxy(focusManager, new InvocationHandler() {
            public Object invoke(Object o, Method m, Object[] a) {
                check("setActiveAudioApp".equals(m.getName()) && ((Integer)a[0]).intValue() == 0
                    && ((Integer)a[1]).intValue() == 48, "wrong stock focus request");
                requests++; return null;
            }
        }));
        stockFocus(rawClient, 1, false);
        P5092PlaybackAudio.Ticket ticket = audio.requestFromRadio(this);
        ticket.cancel(); queue.drain();
        check(requests == 0, "cancelled request executed");
        ticket = audio.requestFromRadio(this);
        permitted = false; queue.drain(); permitted = true;
        check(requests == 0, "revoked request executed"); ticket.cancel();
        ticket = audio.requestFromRadio(this);
        stockFocus(rawClient, 2, false); queue.drain();
        check(requests == 0 && !ticket.granted() && !ticket.waiting(), "foreign focus lost");
        check(audio.requestFromRadio(this) == null, "requested over Media");
        stockFocus(rawClient, 1, false);
        ticket = audio.requestFromRadio(this); queue.drain();
        check(requests == 1 && ticket.waiting() && !audio.begin(owner, this), "request fabricated grant");
        stockFocus(rawClient, 48, true);
        check(ticket.granted() && !ticket.waiting(), "missing stock grant");
        stockFocus(rawClient, 43, true);
        check(audio.begin(owner, this), "stock phone grant not seen"); P5092PlaybackAudio.activating(owner);
        stockFocus(rawClient, 2, true); check(audio.current(owner), "stock callback revoked native decoder");
        stockFocus(rawClient, 1, false); check(!audio.current(owner), "stock callback hid radio"); audio.end(owner);
        stockFocus(rawClient, 43, true);
        check(audio.begin(owner, this), "stock phone grant not seen"); P5092PlaybackAudio.activating(owner);
        stockFocus(rawClient, 2, true); audio.end(owner); queue.drain();
        check(!stockValue.booleanValue(), "stock callback failed to replay physical focus");
    }
    public static void main(String[] args) throws Exception {
        P5092PlaybackAudioTest test = new P5092PlaybackAudioTest();
        test.run(); test.runStockCallback();
        new P5092FilePlayerLifecycleTest().run(test);
        System.out.println("Playback audio: real stock activation, AC201 logical lease, foreign client/radio/Park/provider preemption and ordered focus replay PASS");
    }
}
