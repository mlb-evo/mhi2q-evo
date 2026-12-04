/*
 * ScreenModule — instrument-cluster (LVDS2 / terminal 1) CONTEXT MANAGER.
 *
 * The VC "Map display" choice selects the cluster map source: its Traffic item (RU "Движение",
 * NavSD MapView 2) selects the CarPlay map, Standard/Google Earth keep the stock map. With the
 * CarPlay map selected, ctx81 = {3 zero-copy video, 99 initialization background} is used only
 * during an authoritative CarPlay startup or while this session has confirmed video. Selecting
 * Traffic, attaching a phone or connecting Bluetooth alone cannot show the background. Idle,
 * failed startup and lost video return stock ctx74 (or ctx82 for active guidance).
 * The native service owns background99; the decoder exposes video3 after its first presentation.
 * Connection and View state travel through MapConnection's dedicated IPC worker.
 *
 * There is exactly ONE persistent worker for the module lifetime and it is the SOLE
 * caller of DisplayManager.switchContext/setUpdateRate.  Single writer => two
 * switches can never race the bounce+settle, and no stale per-session worker can
 * exist.  start()/stop() only publish the desired context; the worker converges the
 * cluster to it.
 */
package com.luka.carplay.core;

import com.luka.carplay.framework.Log;

import de.audi.atip.hmi.view.IDisplayManager;
import de.audi.tghu.fwhmi.IDisplayManagerKombiControl;

public final class ScreenModule implements Module {

    private static final String TAG = "Screen";

    public static final int TERMINAL_CLUSTER  = 1;    /* LVDS2 */
    public static final int CTX_STOCK_CLUSTER = 74;
    public static final int CTX_CLUSTER_NAV = 80;   /* {98 maneuver, 101/102 backing, 3 video, 99 background} */
    public static final int CTX_MAP_PROBE = 81;     /* {3 video, 99 background} */
    public static final int CTX_STOCK_MAP_NAV = 82; /* {98 maneuver, 101/102 backing, 33 stock map} */
    private static final int CTX_BOUNCE       = 72;   /* kombi map — never ours; forces a real ctx change */
    private static final int BOUNCE_SLEEP_MS  = 180;  /* preContextSwitchHook settle (proven driver) */
    private static final long CONTEXT_RECONCILE_MS = 250L;
    private static final int CLUSTER_FPS      = 30;   /* cluster encoder rate; MOST/encoder may cap below this */
    private static final int KOMBI_TYPE_G24   = 4;

    /* NavSD MapViewAndOrientation.MapView wire values (VC Options > Map display). */
    public static final int NAVSD_MAP_VIEW_STANDARD     = 0;
    public static final int NAVSD_MAP_VIEW_GOOGLE_EARTH = 1;
    public static final int NAVSD_MAP_VIEW_TRAFFIC      = 2;
    /* Policy: the stock Traffic item ("Движение") is the CarPlay cluster map selector. */
    public static final int CARPLAY_CLUSTER_MAP_VIEW = NAVSD_MAP_VIEW_TRAFFIC;

    private static final Object LOCK = new Object();
    private static IDisplayManager dm;           /* shared by boot diagnostic binding and CarPlay lifecycle */
    private static Thread worker;               /* the ONE persistent switch worker (guarded by LOCK) */
    private static volatile Thread contextWriterThread;
    private static final MapConnection mapConnection = new MapConnection();
    private static volatile boolean probeActive;
    private static volatile boolean probeApplied;
    /* Terminal 1 is (or may be, after a failed write/bounce) on one of our contexts: the worker
     * still owes a stock restore. Cleared only after a successful ctx74 restore. */
    private static volatile boolean contextApplied;
    /* VC map selection, published by the NavSD MapView Status echo (SetGet or setup restore). */
    private static volatile boolean carPlayMapSelected;
    private static boolean mapViewKnown;
    private static volatile ViewSizeSource probeViewSource;
    private static int lastProbeViewRaw = Integer.MIN_VALUE;
    private static boolean probeViewReadFailed;

    /** Read the app-side model independently of GUI callback delivery. */
    public interface ViewSizeSource { int getViewSize(); }
    public interface ClusterLayoutSource { String getLayoutName(); }
    private static volatile ClusterLayoutSource clusterLayoutSource;
    private static volatile int lastVideoProfile = -1;
    public static void setClusterLayoutSource(ClusterLayoutSource source) {
        clusterLayoutSource = source;
        synchronized (LOCK) { LOCK.notifyAll(); }
    }

    /* true while the cluster is on OUR context (set AFTER the physical switch completes). */
    private static volatile boolean clusterActive = false;
    private static volatile boolean platformSupported = true;
    private boolean enabled;

    /**
     * Startup intent pins the selected CarPlay context before the first physical switch.
     * The persistent worker rechecks it after the bounce, so cancellation cannot apply
     * a stale loading context. Once startup ends, a session without confirmed video
     * releases stock screen controllers; applied contexts retain ownership only until
     * stock is restored. Generation changes invalidate the IPC session. */
    private static long videoSessionGeneration;
    private static volatile boolean connectionStarting;

    /** Stock ACTIVATING edge: field publication only, before BAP work and module startup.
     * ATTACHED/ACTIVE are not startup intent. Cancellation clears the background immediately. */
    public static void setConnectionStarting(boolean starting) {
        synchronized (LOCK) {
            if (connectionStarting == starting) return;
            connectionStarting = starting;
            if (starting && !connected) videoSessionGeneration++;
            LOCK.notifyAll();
        }
    }

    private static boolean pollVideoConnection() {
        boolean wanted; long generation; boolean selected, starting;
        synchronized (LOCK) {
            starting = connectionStarting;
            wanted = platformSupported && (connected || starting);
            generation = videoSessionGeneration;
            selected = carPlayMapSelected;
        }
        mapConnection.update(wanted, generation, pollProbeViewMode(), selected);
        /* P means the background exists, not that idle/BT ownership may take the VC.
         * Once startup ends, only validated video for this session owns ctx81. */
        return wanted && selected && mapConnection.isServiceAlive()
            && (starting || mapConnection.isVideoActive());
    }

    /** NavSD MapView as echoed to the VC (CombiBAPListener#updateMapView). */
    public static void onVcMapView(int mapView) {
        boolean selected = mapView == CARPLAY_CLUSTER_MAP_VIEW;
        synchronized (LOCK) {
            if (mapViewKnown && carPlayMapSelected == selected) return;
            mapViewKnown = true;
            carPlayMapSelected = selected;
            LOCK.notifyAll();
        }
        Log.w("MapProbe", "VC map view=" + mapView + " -> "
            + (selected ? "CarPlay" : "stock") + " cluster map");
    }

    public static boolean isCarPlayMapSelected() { return carPlayMapSelected; }

    public static boolean isConnected() { return platformSupported && connected; }
    /** The connected, applied CarPlay context routes wheel zoom to the phone. */
    public static boolean isCarPlayVideoVisible() {
        return platformSupported && connected && mapConnection.isVideoActive() && probeActive && probeApplied;
    }
    public static boolean zoomMap(int steps) {
        return isCarPlayVideoVisible() && mapConnection.zoom(steps);
    }
    /** Intent-based while the CarPlay map is selected; with the stock map selected the stock
     * screen controllers keep terminal 1 unless guidance composes ctx82 or a restore is owed. */
    public static boolean isClusterContextOwned() {
        return platformSupported && ((carPlayMapSelected && connectionStarting)
            || probeActive || probeApplied || contextApplied || (connected && navActive));
    }

    /** Bind at the END of DM construction. The worker stays passive until CarPlay
     * starts; no Navigation singleton is used. */
    public static void bindDiagnosticDisplayManager(IDisplayManager displayManager, boolean supported,
                                                     ViewSizeSource viewSizeSource) {
        if (!supported || displayManager == null) return;
        synchronized (LOCK) {
            if (dm != displayManager) { dm = displayManager; currentCtx = -1; }
            probeViewSource = viewSizeSource;
            ensureWorkerLocked();
            LOCK.notifyAll();
        }
        Log.w("MapProbe", "monitor bound: ctx81={3,99}, View source=app-model, connection-owned composition, background=99 video=3");
    }

    private static void ensureWorkerLocked() {
        if (worker != null && worker.isAlive()) return;
        Thread w = new Thread(new Runnable() { public void run() { switchLoop(); } }, "carplay-cluster-switch");
        w.setDaemon(true);
        w.start();
        worker = w;
    }

    /** DisplayManagerMIB2High uses this to distinguish our serialized 72/80/81/82/74
     * writes from stock screen-controller requests while CarPlay owns terminal 1. */
    public static boolean isClusterContextWriterThread() {
        return Thread.currentThread() == contextWriterThread;
    }

    static boolean isPlatformSupported(FrameworkRef fw) {
        try { return fw != null && fw.framework() != null
            && fw.framework().getKombiType() != KOMBI_TYPE_G24; }
        catch (Throwable t) { return true; }  /* only an explicit G24 value disables the feature */
    }

    /* desiredCtx = target published by start()/stop()/the worker; currentCtx = what the worker last
     * applied.  Both guarded by LOCK; the single worker switches whenever they differ:
     *   CarPlay map presentation, guidance -> 80 (maneuver 98 + backings over video 3 / background 99)
     *   CarPlay map presentation           -> 81 (video 3 over background 99)
     *   connected, stock map, guidance     -> 82 (maneuver 98 + backings over stock map 33)
     *   otherwise                          -> 74 (stock; written only to restore one of ours).
     * probeActive already includes the VC CarPlay map selection. */
    private static int desiredCtx = CTX_STOCK_CLUSTER;
    private static int currentCtx = -1;
    private static volatile boolean connected = false;
    /* RouteGuidance's confirmed presentation (BAP published + renderer frame). On route end the
     * composition is kept until the VC withdraws KDK visibility (FctID 44), without a timer. */
    private static volatile boolean navActive = false;
    private static boolean navHidePending;

    /* Caller holds LOCK. */
    private static int desiredContextLocked() {
        if (probeActive) return navActive ? CTX_CLUSTER_NAV : CTX_MAP_PROBE;
        return connected && navActive ? CTX_STOCK_MAP_NAV : CTX_STOCK_CLUSTER;
    }

    static boolean isVideoContext(int ctx) { return ctx == CTX_CLUSTER_NAV || ctx == CTX_MAP_PROBE; }

    /** Recompute desiredCtx and wake the worker. Caller must NOT hold LOCK. */
    private static void republish() {
        synchronized (LOCK) {
            desiredCtx = desiredContextLocked();
            LOCK.notifyAll();
        }
    }

    /** Navigation owns the maneuver composition; the VC alone controls KDK opacity. */
    public static void setNavActive(boolean active) {
        boolean changed;
        synchronized (LOCK) {
            boolean before = navActive;
            navHidePending = !active && navActive
                && com.luka.carplay.cluster.ClusterLayerController.isKdkVisible();
            navActive = active || navHidePending;
            changed = before != navActive;
        }
        republish();
        if (changed) ScreenNavStatusGate.onCarPlayPresentationChanged();
    }

    /** Called after the layer controller applied the VC's FctID 44 visibility. */
    public static void onVcKdkVisibility(boolean visible) {
        boolean release = false;
        synchronized (LOCK) {
            if (!visible && navHidePending) {
                navHidePending = false;
                navActive = false;
                release = true;
            }
        }
        if (release) {
            republish();
            ScreenNavStatusGate.onCarPlayPresentationChanged();
        }
    }

    public static boolean isNavActive() { return navActive; }

    /* ------------------------------------------------------------
     * Cluster map view size (Audi View button / NAV_VIEW_SIZE_CHOICE).
     * The flag drives LOCAL geometry (which stock KDK backing stage and native map plane 33/58
     * apply) and the CarPlay video safe-area profile.
     * ------------------------------------------------------------ */
    public static final int VIEWAREA_FULLSCREEN  = 0;
    public static final int VIEWAREA_SMALLSCREEN = 1;
    private static volatile boolean smallScreenViewArea = false;
    private static volatile boolean viewAreaModeKnown;
    private static volatile ViewAreaModeListener viewAreaModeListener;
    private static volatile int lastGuiViewRaw = -1;

    /** Lightweight notification for consumers whose cluster presentation differs by view area. */
    public interface ViewAreaModeListener {
        void onViewAreaModeChanged(int mode);
    }

    public static boolean isSmallScreenViewArea() { return smallScreenViewArea; }

    public static void setViewAreaModeListener(ViewAreaModeListener listener) {
        viewAreaModeListener = listener;
    }

    public static void clearViewAreaModeListener(ViewAreaModeListener listener) {
        if (viewAreaModeListener == listener) viewAreaModeListener = null;
    }

    /** P5092 MapManager forwards IViewSizeManager values unchanged to model 402521:
     * 1=small, 2=large. They are NOT our internal 0=full, 1=small enum. */
    public static void onNaviViewSizeChanged(int rawSize) {
        lastGuiViewRaw = rawSize;
        if (rawSize != 1 && rawSize != 2) return; // 0=no change/unknown, not full
        int mode = rawSize == 1 ? VIEWAREA_SMALLSCREEN : VIEWAREA_FULLSCREEN;
        // Keep raw enum transitions visible in diagnostic logs without a verbose marker.
        if (!viewAreaModeKnown || smallScreenViewArea != (mode == VIEWAREA_SMALLSCREEN))
            Log.w("MapProbe", "NAV_VIEW_SIZE_CHOICE raw=" + rawSize
                + " -> " + (mode == VIEWAREA_SMALLSCREEN ? "small" : "full")
                + " wall-ms=" + System.currentTimeMillis());
        setViewAreaMode(mode);
    }

    /** Only the persistent worker reads the live model, and only during an active probe.
     * A cached GUI value is not evidence of the current cluster View. */
    private static int pollProbeViewMode() {
        if (!probeActive) {
            lastProbeViewRaw = Integer.MIN_VALUE;
            probeViewReadFailed = false;
            return -1;
        }
        int raw = -1;
        try {
            ViewSizeSource source = probeViewSource;
            if (source != null) raw = source.getViewSize();
            probeViewReadFailed = false;
        } catch (Throwable t) {
            if (!probeViewReadFailed) Log.w("MapProbe", "View app-model read failed: " + t);
            probeViewReadFailed = true;
        }
        int mode = raw == 1 ? VIEWAREA_SMALLSCREEN : raw == 2 ? VIEWAREA_FULLSCREEN : -1;
        if (raw != lastProbeViewRaw) {
            Log.w("MapProbe", "View source=app-model raw=" + raw + " gui-raw=" + lastGuiViewRaw
                + " -> " + (mode < 0 ? "unknown" : mode == VIEWAREA_SMALLSCREEN ? "small" : "full")
                + " wall-ms=" + System.currentTimeMillis());
            lastProbeViewRaw = raw;
        }
        if (mode >= 0) setViewAreaMode(mode);
        String layout = null;
        try {
            ClusterLayoutSource source = clusterLayoutSource;
            if (source != null) layout = source.getLayoutName();
        } catch (Throwable t) { /* Unknown layout retains the existing profile. */ }
        int profile = ClusterViewProfile.select(mode, layout);
        if (profile != lastVideoProfile) {
            Log.w("MapProbe", "Video profile=" + profile + " layout=" + layout + " raw=" + raw);
            lastVideoProfile = profile;
        }
        return profile; // KDK state remains small/full; video has a third safe area.
    }

    /** Internal normalized state: 0=full, 1=small. Firmware values enter above. */
    public static void setViewAreaMode(int mode) {
        if (mode != VIEWAREA_FULLSCREEN && mode != VIEWAREA_SMALLSCREEN) return;
        boolean small = (mode == VIEWAREA_SMALLSCREEN);
        if (viewAreaModeKnown && smallScreenViewArea == small) return;
        smallScreenViewArea = small;
        viewAreaModeKnown = true;
        synchronized (LOCK) { LOCK.notifyAll(); }
        Log.i("MapProbe", "View mode=" + (small ? "small" : "full"));
        /* Re-apply the stock KDK backing stage for the new view size. */
        com.luka.carplay.cluster.ClusterLayerController.reapply();
        ScreenNavStatusGate.onViewAreaModeChanged();
        ViewAreaModeListener listener = viewAreaModeListener;
        if (listener != null) {
            try { listener.onViewAreaModeChanged(small ? VIEWAREA_SMALLSCREEN : VIEWAREA_FULLSCREEN); }
            catch (Throwable t) { Log.w(TAG, "viewArea listener failed: " + t); }
        }
    }

    /* ------------------------------------------------------------
     * Route-info toggle (steering-wheel OK press).
     * Flips the cluster route-info text line between the next turn-to street and the
     * trip summary (ETA / arrival clock + remaining).  Driven by SteeringWheelInputModule.
     * ------------------------------------------------------------ */

    /** Route-info toggle seam driven by the raw MFW left-roller press listener. */
    public interface InfoModeListener {
        void onInfoModeToggle();
    }
    private static volatile InfoModeListener infoModeListener;

    public static void setInfoModeListener(InfoModeListener listener) {
        infoModeListener = listener;
    }

    public static void clearInfoModeListener(InfoModeListener listener) {
        if (infoModeListener == listener) infoModeListener = null;
    }

    /** Raw DSI key 40 (left steering-wheel roller press).  SteeringWheelInputModule already gates
     *  this callback to the confirmed VC map tab; the toggle is meaningful only with active RGI. */
    public static void onSteeringWheelOkPressed() {
        if (!isConnected()) return;   /* RouteGuidance ignores the toggle without active RGI */
        InfoModeListener listener = infoModeListener;
        if (listener == null) return;
        listener.onInfoModeToggle();
    }

    public static void onSteeringWheelOkHeld() {
        if (isConnected()) mapConnection.toggleServiceMenu();
    }

    public String name() { return "screen"; }

    public boolean start(FrameworkRef fw) {
        if (fw == null || !fw.isReady() || fw.framework() == null) return false;
        if (!isPlatformSupported(fw)) {
            platformSupported = false;
            enabled = false;
            Log.w(TAG, "disabled: G24 cluster has no CarPlay cluster composition");
            return true;
        }
        platformSupported = true;
        enabled = true;

        IDisplayManager d = null;
        try {
            if (fw.framework().getHMIService() != null) {
                d = fw.framework().getHMIService().getDisplayManager();
            }
        } catch (Throwable t) {
        }
        if (d == null) return false;                 /* DM not up yet → retry */
        if (d instanceof IDisplayManagerKombiControl) {
            com.luka.carplay.cluster.ClusterLayerController.bind(
                (IDisplayManagerKombiControl)d, TERMINAL_CLUSTER);
        }

        /* Publish the new session target before a new worker can observe currentCtx=-1. */
        synchronized (LOCK) {
            /* A replaced DisplayManager invalidates the cached currentCtx — reset so the worker
             * re-applies the desired ctx to the new one.  (In practice the same object each session.) */
            if (dm != d) { dm = d; currentCtx = -1; }
            connected = true;
            if (!connectionStarting) videoSessionGeneration++;
            navActive = false;
            navHidePending = false;
            desiredCtx = desiredContextLocked();
        }
        synchronized (LOCK) {
            /* Create the single persistent worker once; recreate only if it never started or died.
             * Assign the field ONLY after start() succeeds so a throw leaves worker==null for retry. */
            ensureWorkerLocked();
            LOCK.notifyAll();
        }
        Log.i(TAG, "ready (DisplayManager acquired, CarPlay session reset)");
        return true;
    }

    public void stop() {
        if (!enabled) return;
        enabled = false;
        /* Disconnect: publish stock (74); the single persistent worker restores it.  We deliberately
         * do NOT kill the worker or null dm — the worker being the sole always-live DM writer is what
         * makes stale-worker races impossible (no per-session worker to outlive its session). */
        synchronized (LOCK) {
            connected = false;
            if (!connectionStarting) videoSessionGeneration++;
            navActive = false;
            navHidePending = false;
        }
        republish();
    }

    /* ============================================================
     * Switch worker — the single serialized DM writer.
     * ============================================================ */

    private static void switchLoop() {
        contextWriterThread = Thread.currentThread();
        while (true) {
            boolean ready = pollVideoConnection();
            if (probeActive != ready) {
                probeActive = ready;
                republish();
                Log.w("MapProbe", ready ? "CarPlay cluster map active -> request ctx81"
                    : "CarPlay cluster map inactive -> restore stock");
            }
            /* Freeze stock only while startup/video actually owns the CarPlay context. */
            StockClusterMap.setSuppressed(ready);
            int target; IDisplayManager d; boolean reconcileOnly;
            synchronized (LOCK) {
                if (dm == null || (desiredCtx == CTX_STOCK_CLUSTER && !contextApplied)) {
                    /* Bound at boot, but idle diagnostics must not take over stock screens. */
                    try { LOCK.wait(CONTEXT_RECONCILE_MS); }
                    catch (InterruptedException e) { /* persistent worker */ }
                    continue;
                }
                reconcileOnly = desiredCtx == currentCtx;
                target = desiredCtx; d = dm;
            }
            if (reconcileOnly) {
                int actual;
                try { actual = d.getCurrentContextID(TERMINAL_CLUSTER); }
                catch (Throwable t) {
                    Log.w(TAG, "context reconcile read failed: " + t);
                    try { Thread.sleep(CONTEXT_RECONCILE_MS); }
                    catch (InterruptedException e) { /* persistent worker */ }
                    continue;
                }
                if (actual != target) {
                    boolean retry = false;
                    synchronized (LOCK) {
                        if (dm == d && desiredCtx == target && currentCtx == target) {
                            currentCtx = -1;
                            retry = true;
                            LOCK.notifyAll();
                        }
                    }
                    if (retry)
                        Log.w(TAG, "physical context drift actual=" + actual
                            + " desired=" + target + " -> reconcile");
                }
                synchronized (LOCK) {
                    try { LOCK.wait(CONTEXT_RECONCILE_MS); }
                    catch (InterruptedException e) { /* persistent worker */ }
                }
                continue;
            }
            applySwitch(target, d);
        }
    }

    /** Perform ONE context switch (bounce + settle + select).  Only this thread ever writes the DM,
     *  so there is no cross-worker race; the loop re-runs if desiredCtx changed during the settle.
     *  Note: a stop()/start() landing in the tiny window between the post-sleep recheck and the
     *  switchContext write can still cause ONE transient physical write before the next loop restores
     *  the newly-desired ctx — it is self-healing.  Closing it fully needs LOCK held across a DSI IPC
     *  call → deadlock risk, not worth it for a cosmetic transient on connect/disconnect. */
    private static void applySwitch(int ctx, IDisplayManager d) {
        try {
            if (ctx != CTX_STOCK_CLUSTER) {
                contextApplied = true; // the bounce below already leaves the stock context
                boolean video = isVideoContext(ctx);
                if (video) probeApplied = true; // retain ownership through bounce/rollback
                int from;
                synchronized (LOCK) { from = currentCtx; }
                /* Coming from stock (74) or an unknown state (-1): the MOST encoder is off, so the grab
                 * of the cluster needs a real context change via a throwaway ctx (72) + settle before
                 * switchContext will re-point the encoder.  80<->81 and 74<->82 keep the encoder. */
                boolean sameGroup = video ? isVideoContext(from) : from == CTX_STOCK_CLUSTER;
                if (!sameGroup) {
                    int bounce = (ctx != CTX_BOUNCE) ? CTX_BOUNCE : CTX_STOCK_CLUSTER;
                    d.switchContext(bounce, TERMINAL_CLUSTER, null);
                    try { Thread.sleep(BOUNCE_SLEEP_MS); }
                    catch (InterruptedException ie) { Thread.currentThread().interrupt(); }
                }
                if (video) {
                    probeActive = pollVideoConnection();
                    republish(); // revalidate after the bounce before selecting the connected context
                }
                /* Coalesce: if the desired target or the DM changed during the settle, abandon THIS
                 * switch (cluster is on the bounce ctx) and let the loop apply the latest desired. */
                synchronized (LOCK) {
                    if (dm != d || desiredCtx != ctx) {
                        currentCtx = -1;
                        Log.i(TAG, "switch(" + ctx + ") superseded during bounce → " + desiredCtx);
                        return;
                    }
                }
                if (video) {
                    d.setCropping(99, TERMINAL_CLUSTER, 0, 0, 1440, 455, 0, 0, 1440, 455);
                    d.setOpacity(99, TERMINAL_CLUSTER, 100);
                    d.setCropping(3, TERMINAL_CLUSTER, 0, 0, 1440, 455, 0, 0, 1440, 455);
                    d.setOpacity(3, TERMINAL_CLUSTER, 100);
                }
                d.switchContext(ctx, TERMINAL_CLUSTER, null);
                d.setUpdateRate(TERMINAL_CLUSTER, CLUSTER_FPS);   /* (idempotent when already running) */
                clusterActive = true;
            } else {
                /* Preserve the stop-before-switch ordering, but never leave terminal 1
                 * parked at 0 FPS. On this A5/MHI2Q the stock
                 * KOMBI_KDK_VIA_DISPLAYABLES branch bypasses CombiMapController's
                 * optional 10/1/0 updateFrameRate() path, so 10 is not an authoritative
                 * restore value here. Return the terminal to the same full 30 Hz rate
                 * used by the live cluster encoder; stock may change it later if it has
                 * an applicable producer. */
                d.setUpdateRate(TERMINAL_CLUSTER, 0);
                try {
                    d.switchContext(CTX_STOCK_CLUSTER, TERMINAL_CLUSTER, null);
                } finally {
                    d.setUpdateRate(TERMINAL_CLUSTER, CLUSTER_FPS);
                }
                clusterActive = false;
            }
            probeApplied = isVideoContext(ctx);
            contextApplied = ctx != CTX_STOCK_CLUSTER;
            synchronized (LOCK) {
                if (dm == d) currentCtx = (!connected && ctx == CTX_STOCK_CLUSTER) ? -1 : ctx;
            }
            /* Context composition is now final: replay KDK geometry/opacity so a navActive or
             * connect/disconnect edge cannot leave planes 98/101/102 at a stale opacity. */
            com.luka.carplay.cluster.ClusterLayerController.reapply();
            if (isVideoContext(ctx) || !probeActive)
                Log.w("MapProbe", "context applied=" + ctx + " wall-ms=" + System.currentTimeMillis());
            Log.i(TAG, "cluster -> ctx " + ctx + " (active=" + clusterActive + ")");
        } catch (Throwable t) {
            Log.w(TAG, "switch(" + ctx + ") failed: " + t);
            synchronized (LOCK) { currentCtx = -1; }
            /* Throttle the retry: the bounce write and the stock path have no settle sleep, so a
             * persistently-throwing switchContext would otherwise hot-spin (busy loop + log flood). */
            try { Thread.sleep(BOUNCE_SLEEP_MS); } catch (InterruptedException ie) { Thread.currentThread().interrupt(); }
        }
    }
}
