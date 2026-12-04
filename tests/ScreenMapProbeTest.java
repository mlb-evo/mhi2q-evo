package com.luka.carplay.core;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileInputStream;
import java.io.InputStream;
import java.net.ServerSocket;
import java.net.Socket;
import de.audi.atip.hmi.view.IDisplayManager;

public final class ScreenMapProbeTest {
    private static final File frame = new File("/tmp/carplay-map-probe.frame");
    private static final class ViewSource implements ScreenModule.ViewSizeSource {
        volatile int raw = 2, reads;
        volatile boolean fail;
        public int getViewSize() {
            check(ScreenModule.isClusterContextWriterThread(), "model read outside worker");
            reads++;
            if (fail) throw new IllegalStateException("model unavailable");
            return raw;
        }
    }
    private static void expectRead(ViewSource source, int before) throws Exception {
        long until = System.currentTimeMillis() + 1000;
        while (source.reads == before && System.currentTimeMillis() < until) Thread.sleep(10);
        check(source.reads > before, "model was not polled");
    }
    private static final class DM implements IDisplayManager {
        volatile int context = 74, writes, probeWrites;
        volatile boolean cancelStartupDuringBounce;
        private void writer(int terminal) {
            if (terminal != 1 || !ScreenModule.isClusterContextWriterThread())
                throw new AssertionError("wrong context writer/terminal");
        }
        public void switchContext(int ctx, int terminal, Object listener) {
            writer(terminal); context = ctx; writes++;
            if (ctx == 81) probeWrites++;
            if (ctx == 72 && cancelStartupDuringBounce) {
                cancelStartupDuringBounce = false;
                ScreenModule.setConnectionStarting(false);
            }
        }
        public void setUpdateRate(int terminal, int fps) { writer(terminal); }
        public int getCurrentContextID(int terminal) { return context; }
        public void setCropping(int id, int t, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh) {
            writer(t);
            if ((id != 3 && id != 99) || sw != 1440 || sh != 455 || dw != 1440 || dh != 455)
                throw new AssertionError("wrong diagnostic geometry");
        }
        public void setOpacity(int id, int terminal, int opacity) {
            writer(terminal); if ((id != 3 && id != 99) || opacity != 100) throw new AssertionError("wrong opacity");
        }
    }
    private static void check(boolean value, String reason) { if (!value) throw new AssertionError(reason); }
    private static void publish(String token, int count) throws Exception {
        FileOutputStream out = new FileOutputStream(frame);
        out.write(("CPMAP1 " + token + " " + count + " 3 1440 455\n").getBytes("US-ASCII"));
        out.close();
    }
    private static void expect(DM dm, int ctx) throws Exception {
        long until = System.currentTimeMillis() + 4000;
        while (dm.context != ctx && System.currentTimeMillis() < until) Thread.sleep(20);
        check(dm.context == ctx, "expected ctx " + ctx + ", actual " + dm.context);
    }
    private static void startLease(String token) throws Exception {
        publish(token, 1); Thread.sleep(400); publish(token, 4);
    }
    private static String view() throws Exception {
        File f = new File("/tmp/carplay-map-probe.view");
        if (!f.exists()) return "";
        FileInputStream in = new FileInputStream(f);
        byte[] data = new byte[160];
        int n = in.read(data); in.close();
        return n > 0 ? new String(data, 0, n, "US-ASCII") : "";
    }
    private static void expectView(String expected) throws Exception {
        long until = System.currentTimeMillis() + 1000;
        while (!expected.equals(view()) && System.currentTimeMillis() < until) Thread.sleep(10);
        check(expected.equals(view()), "expected View " + expected + ", got " + view());
    }
    private static final class Background implements Runnable {
        private final ServerSocket listener;
        volatile boolean serviceSilent, video, splash;
        volatile String cluster = "";
        Background() throws Exception {
            listener=new ServerSocket(19802);
            Thread t=new Thread(this,"test-background"); t.setDaemon(true); t.start();
        }
        public void run() {
            while(true) {
                Socket client=null;
                try {
                    client=listener.accept();
                    InputStream in=client.getInputStream();
                    int b; StringBuffer record=new StringBuffer();
                    while((b=in.read())!=-1) {
                        if(b!='\n') record.append((char)b);
                        if(b=='\n') {
                            String[] fields=record.toString().split(" ");
                            boolean connected=fields.length>=3 && fields[2].equals("1");
                            if(fields.length==8 && fields[0].equals("CPMAP6")) cluster=fields[5];
                            record.setLength(0);
                            if(serviceSilent) continue;
                            client.getOutputStream().write(video ? 'V' : (splash || connected) ? 'P' : 'A');
                            new java.io.DataOutputStream(client.getOutputStream()).writeLong(video ? 42 : 0);
                            client.getOutputStream().flush();
                        }
                    }
                } catch(Exception e) {
                } finally { if(client!=null) try { client.close(); } catch(Exception e) { } }
            }
        }
    }
    private static void hold(DM dm, int ctx, int writes, String reason) throws Exception {
        Thread.sleep(600);
        check(dm.context==ctx && dm.writes==writes, reason+" (ctx "+dm.context+", writes "+dm.writes+"/"+writes+")");
    }
    public static void main(String[] args) throws Exception {
        frame.delete(); new File("/tmp/carplay-map-probe.restored").delete(); new File("/tmp/carplay-map-probe.view").delete();
        new File("/tmp/carplay-video.intent").delete();
        DM dm=new DM(); ViewSource source=new ViewSource();
        ScreenModule.bindDiagnosticDisplayManager(dm,true,source);
        Thread.sleep(400); check(dm.writes==0,"boot changed stock context");
        ScreenModule module=new ScreenModule();
        Background background=new Background();
        Thread.sleep(500); check(dm.context==74 && dm.writes==0,"service startup activated map");

        // 1. No VC MapView yet / stock map selected: a phone never takes the cluster.
        check(!ScreenModule.isCarPlayMapSelected(),"CarPlay map selected before VC MapView");
        ScreenModule.setConnectionStarting(true);
        check(module.start(new FrameworkRef(dm)),"stock-map connect failed");
        background.video=true;
        hold(dm,74,0,"stock map selection presented CarPlay");
        check(!ScreenModule.isClusterContextOwned(),"stock map selection blocked stock screen controllers");
        check("0".equals(background.cluster),"service not told the stock map is selected: "+background.cluster);
        check(!StockClusterMap.suppressed && !ScreenModule.isCarPlayVideoVisible(),"stock map hidden or zoom routed");
        ScreenModule.setNavActive(true); expect(dm,82);
        check(ScreenModule.isClusterContextOwned(),"stock-map guidance composition not owned");
        ScreenModule.setNavActive(false); expect(dm,74);
        Thread.sleep(300);
        // First entry from an unknown context bounces through ctx72: 72, 82, then the 74 restore.
        check(dm.writes==3 && !ScreenModule.isClusterContextOwned(),"stock-map guidance edges writes="+dm.writes);
        ScreenModule.onVcMapView(ScreenModule.NAVSD_MAP_VIEW_GOOGLE_EARTH);
        hold(dm,74,3,"Google Earth presented CarPlay");

        // 2. Traffic ("Движение") with a phone: CarPlay video replaces the stock map.
        ScreenModule.onVcMapView(ScreenModule.NAVSD_MAP_VIEW_TRAFFIC); expect(dm,81);
        check(StockClusterMap.suppressed && ScreenModule.isClusterContextOwned(),"CarPlay map did not replace the stock map");
        Thread.sleep(400);
        check("1".equals(background.cluster),"service not told the CarPlay map is selected");
        check(ScreenModule.isCarPlayVideoVisible(),"video did not enable cluster zoom");
        ScreenModule.setConnectionStarting(false); // ACTIVE with real video keeps the map.
        Thread.sleep(400);
        int writes=dm.writes;
        int frameEdges=ScreenNavStatusGate.presentationChanges;
        ScreenModule.setNavActive(true); Thread.sleep(300);
        check(dm.context==80,"guidance did not compose the maneuver over video");
        check(ScreenNavStatusGate.presentationChanges==frameEdges+1,"full-view KDK frame not re-evaluated on start");
        ScreenModule.setNavActive(true);
        check(ScreenNavStatusGate.presentationChanges==frameEdges+1,"repeated presentation re-evaluated frame");
        ScreenModule.setNavActive(false); Thread.sleep(300);
        check(ScreenNavStatusGate.presentationChanges==frameEdges+2,"full-view KDK frame not re-evaluated on end");
        check(dm.context==81 && dm.writes==writes+2,"guidance edges bounced through the stock context");
        background.video=false; expect(dm,74); Thread.sleep(500);
        check(!ScreenModule.isCarPlayVideoVisible(),"video loss retained zoom");
        check(!StockClusterMap.suppressed && !ScreenModule.isClusterContextOwned(),
            "ACTIVE without video retained the loading screen");
        background.video=true; expect(dm,81); Thread.sleep(400);
        check(ScreenModule.isCarPlayVideoVisible(),"video recovery did not restore the map");
        writes=dm.writes;
        source.raw=1; Thread.sleep(500);
        final String[] skin={"x.LayoutMIB2HighB9"};
        ScreenModule.setClusterLayoutSource(new ScreenModule.ClusterLayoutSource() {
            public String getLayoutName() { return skin[0]; }
        });
        java.lang.reflect.Field selected=ScreenModule.class.getDeclaredField("lastVideoProfile");
        selected.setAccessible(true); Thread.sleep(500);
        check(selected.getInt(null)==2,"Classic small missing");
        skin[0]="x.LayoutMIB2HighB9Sport"; Thread.sleep(500);
        check(selected.getInt(null)==1,"skin change retained Classic");
        skin[0]="x.LayoutMIB2HighB9"; source.raw=2; Thread.sleep(500);
        check(selected.getInt(null)==0,"Classic full misclassified");
        ScreenModule.setClusterLayoutSource(null); Thread.sleep(500);
        check(dm.writes==writes,"view changes bounced context");

        // 3. Traffic is a selection, not a permanent placeholder or an ownership lease.
        ScreenModule.setConnectionStarting(false);
        module.stop(); expect(dm,74); Thread.sleep(400);
        writes=dm.writes;
        hold(dm,74,writes,"disconnect retained a Traffic placeholder");
        check(!StockClusterMap.suppressed && !ScreenModule.isClusterContextOwned() && !ScreenModule.isConnected(),
            "idle Traffic still owns the stock map");
        int reads=source.reads;
        hold(dm,74,writes,"idle service heartbeat took the cluster");
        check(source.reads==reads,"idle polled the CarPlay View source");
        background.video=false; background.splash=true;
        hold(dm,74,writes,"paired BT splash without startup took the cluster");
        background.video=true;
        hold(dm,74,writes,"unowned native video took the cluster");
        background.video=false; background.splash=false;

        // Cancellation during the physical bounce cannot apply a stale ctx81 afterward.
        int probeWrites=dm.probeWrites;
        dm.cancelStartupDuringBounce=true;
        ScreenModule.setConnectionStarting(true);
        long cancelledBy=System.currentTimeMillis()+2000;
        while(dm.cancelStartupDuringBounce && System.currentTimeMillis()<cancelledBy) Thread.sleep(10);
        check(!dm.cancelStartupDuringBounce,"startup never reached the bounce");
        expect(dm,74); Thread.sleep(400);
        check(dm.probeWrites==probeWrites,"cancelled bounce applied the loading context");

        // Startup owns the background before asynchronous module start or video SETUP.
        ScreenModule.setConnectionStarting(true); expect(dm,81);
        check(!ScreenModule.isConnected() && ScreenModule.isClusterContextOwned(),
            "startup did not own the early loading screen");
        ScreenModule.setConnectionStarting(false); expect(dm,74); Thread.sleep(400);
        check(!StockClusterMap.suppressed,"cancelled startup kept the stock map frozen");
        check(module.start(new FrameworkRef(dm)),"reconnect failed");
        Thread.sleep(400); writes=dm.writes;
        hold(dm,74,writes,"ACTIVE alone showed the background");
        background.video=true; expect(dm,81);
        module.stop(); expect(dm,74);
        background.video=false;

        // 4. Service loss/recovery during startup, then idle recovery with no takeover.
        ScreenModule.setConnectionStarting(true); expect(dm,81);
        background.serviceSilent=true;
        expect(dm,74); Thread.sleep(300);
        check(!StockClusterMap.suppressed,"stock map stayed hidden without the service");
        background.serviceSilent=false;
        expect(dm,81);
        check(StockClusterMap.suppressed,"startup recovery did not hide the stock map");
        ScreenModule.setConnectionStarting(false); expect(dm,74); Thread.sleep(400);
        writes=dm.writes;
        hold(dm,74,writes,"idle service recovery showed the loading screen");

        // 5. Standard returns the stock map without a phone.
        ScreenModule.onVcMapView(ScreenModule.NAVSD_MAP_VIEW_STANDARD); expect(dm,74);
        Thread.sleep(300);
        check(!StockClusterMap.suppressed && !ScreenModule.isClusterContextOwned(),"Standard did not return the stock map");
        check(!frame.exists() && !new File("/tmp/carplay-map-probe.view").exists() && !new File("/tmp/carplay-video.intent").exists(),"legacy IPC files created");
        System.out.println("ScreenMapProbeTest: VC map selection, startup-only splash, no idle/BT takeover, video loss/recovery, service fallback, route/view and reconnect passed");
    }
}
