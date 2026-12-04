package com.luka.carplay.core;
import java.net.Socket;
import java.io.OutputStream;
import java.io.DataInputStream;
import java.io.IOException;
/** Connection/view IPC only; never waits on the ScreenModule/DM worker. */
public final class MapConnection implements Runnable {
    private final String boot = Long.toString(System.currentTimeMillis());
    private boolean connected, started, serviceMenu, carPlayMap;
    private volatile boolean videoActive;
    private volatile boolean mainActive;
    private volatile boolean presentationActive;
    /* The service answered the latest heartbeat: its background99 window exists. */
    private volatile boolean serviceAlive;
    private long generation;
    private int view;
    // Local burst policy mirrors CV_MAP_ZOOM_MAX_STEPS. Never replay detents.
    private static final int ZOOM_QUEUE_CAPACITY = 32;
    private final int[] zoomQueue = new int[ZOOM_QUEUE_CAPACITY];
    private int zoomHead, zoomCount;
    private long zoomEpoch;
    private static final String STATE_PREFIX = "CPMAP6"; // CV_MAP_SELECTION_PREFIX
    private static final int CLUSTER_MAP_STOCK = 0;   // CV_MAP_CLUSTER_STOCK
    private static final int CLUSTER_MAP_CARPLAY = 1; // CV_MAP_CLUSTER_CARPLAY
    private static final int SERVICE_PORT = 19802;
    private static final int SERVICE_REPLY_TIMEOUT_MS = 1500;
    private static final int STATE_HEARTBEAT_MS = 250;
    private static final int RETRY_MS = 500;
    private static final int SERVICE_ACK = 'A'; // CV_MAP_ACK; transport acknowledgement only.
    private static final int SERVICE_VIDEO_ACTIVE = 'V'; // CV_MAP_VIDEO_ACTIVE.
    private static final int SERVICE_MAIN_VIDEO = 'M'; // CV_MAP_MAIN_VIDEO.
    private static final int SERVICE_MAIN_PRESENTATION = 'N'; // CV_MAP_MAIN_PRESENTATION.
    private static final int SERVICE_MAIN_ONLY = 'O'; // CV_MAP_MAIN_ONLY.
    private static final int SERVICE_PRESENTATION = 'P'; // CV_MAP_PRESENTATION.
    public boolean isMainActive() { return mainActive; }
    public boolean isVideoActive() { return videoActive; }
    public boolean isPresentationActive() { return presentationActive; }
    public boolean isServiceAlive() { return serviceAlive; }
    private synchronized void presentation(int reply) {
        boolean main=reply==SERVICE_MAIN_VIDEO || reply==SERVICE_MAIN_PRESENTATION || reply==SERVICE_MAIN_ONLY;
        boolean video=reply==SERVICE_VIDEO_ACTIVE || reply==SERVICE_MAIN_VIDEO;
        boolean active=reply==SERVICE_PRESENTATION || reply==SERVICE_MAIN_PRESENTATION || video;
        mainActive=main;
        if(video!=videoActive || active!=presentationActive)
            com.luka.carplay.framework.Log.w("MapProbe", "CarPlay presentation active="+active+" video="+video+" wall-ms="+System.currentTimeMillis());
        videoActive=video; presentationActive=active;
        if(!video) { zoomEpoch=0; zoomCount=0; }
    }
    /** carPlayClusterMap: the VC map selection lets the service decode type111. */
    public synchronized void update(boolean active, long session, int mode, boolean carPlayClusterMap) {
        boolean changed=connected!=active || generation!=session || ((mode>=0 && mode<=2) && view!=mode)
            || carPlayMap!=carPlayClusterMap;
        carPlayMap=carPlayClusterMap;
        if(!active || generation!=session) {
            serviceMenu=false;
            if(connected!=active || generation!=session) { zoomEpoch=0; zoomCount=0; }
        }
        connected=active; generation=session; if(mode>=0 && mode<=2) view=mode;
        if(!started) { started=true; Thread t=new Thread(this,"carplay-map-ipc"); t.setDaemon(true); t.start(); }
        if(changed) notifyAll();
    }
    public synchronized void toggleServiceMenu() {
        if(!connected) return;
        serviceMenu=!serviceMenu;
        notifyAll();
    }
    /** Called from the BAP callback; socket work belongs only to this worker. */
    public synchronized boolean zoom(int steps) {
        if(!videoActive || zoomEpoch==0 || steps==0) return false;
        int bounded=Math.max(-ZOOM_QUEUE_CAPACITY, Math.min(ZOOM_QUEUE_CAPACITY, steps));
        int count=Math.abs(bounded);
        int direction=steps<0 ? -1 : 1;
        int accepted=0;
        while(accepted<count && zoomCount<ZOOM_QUEUE_CAPACITY) {
            zoomQueue[(zoomHead+zoomCount)%ZOOM_QUEUE_CAPACITY]=direction;
            zoomCount++; accepted++;
        }
        notifyAll();
        return accepted!=0;
    }
    private int takeZoom() {
        int steps=0;
        while(zoomCount>0 && (steps==0 || (steps<0)==(zoomQueue[zoomHead]<0))) {
            steps+=zoomQueue[zoomHead];
            zoomHead=(zoomHead+1)%ZOOM_QUEUE_CAPACITY; zoomCount--;
        }
        return steps;
    }
    private synchronized String record() {
        return STATE_PREFIX + " " + boot + "-" + generation + " " + (connected?1:0) + " " + view + (serviceMenu?" 1":" 0")
            + " " + (carPlayMap ? CLUSTER_MAP_CARPLAY : CLUSTER_MAP_STOCK);
    }
    public void run() {
        while(true) {
            Socket socket=null;
            try {
                socket=new Socket("127.0.0.1",SERVICE_PORT); socket.setTcpNoDelay(true); socket.setSoTimeout(SERVICE_REPLY_TIMEOUT_MS);
                OutputStream out=socket.getOutputStream();
                DataInputStream in=new DataInputStream(socket.getInputStream());
                String lastSent=null;
                while(true) {
                    String state, sent; long sentGeneration;
                    synchronized(this) {
                        state=record(); sentGeneration=generation;
                        sent=state+" "+zoomEpoch+" "+takeZoom()+"\n";
                    }
                    if(!state.equals(lastSent))
                        com.luka.carplay.framework.Log.w("MapProbe", "View IPC send wall-ms="
                            + System.currentTimeMillis() + " state=" + sent.trim());
                    out.write(sent.getBytes("US-ASCII")); out.flush(); lastSent=state;
                    // P/V own presentation for either transport; V additionally reports valid video.
                    int reply=in.read();
                    if(reply!=SERVICE_ACK && reply!=SERVICE_VIDEO_ACTIVE && reply!=SERVICE_PRESENTATION && reply!=SERVICE_MAIN_VIDEO
                            && reply!=SERVICE_MAIN_PRESENTATION && reply!=SERVICE_MAIN_ONLY) throw new IOException("map state acknowledgement");
                    long epoch=in.readLong(); // CV_MAP_ZOOM_REPLY_BYTES: status + BE64 epoch.
                    serviceAlive=true;
                    synchronized(this) {
                        presentation(reply);
                        if(epoch!=zoomEpoch || generation!=sentGeneration) zoomCount=0;
                        zoomEpoch=videoActive && generation==sentGeneration ? epoch : 0;
                        // Do not lose a View change received while awaiting the reply.
                        // Unchanged state retains the existing state heartbeat.
                        if(zoomCount==0 && state.equals(record())) wait(STATE_HEARTBEAT_MS);
                    }
                }
            } catch(Exception e) {
                serviceAlive=false;
                presentation(SERVICE_ACK);
                try { Thread.sleep(RETRY_MS); } catch(InterruptedException ignored) { }
            } finally { if(socket!=null) try { socket.close(); } catch(Exception ignored) { } }
        }
    }
}
