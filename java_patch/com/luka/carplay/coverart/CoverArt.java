/* Receiver-owned artwork delivered through stock DSICarplay.updateCoverArtUrl. */
package com.luka.carplay.coverart;

import com.luka.carplay.framework.Log;
import org.dsi.ifc.global.ResourceLocator;

public class CoverArt {
    private static final String TAG = "CoverArt";
    private static CoverArt instance;
    private volatile boolean running;
    private volatile boolean available;
    private volatile int artId;
    private volatile String currentPath;
    private Callback callback;
    public interface Callback { void onNewCoverArt(String path, int artId); }
    public static synchronized CoverArt getInstance() {
        if (instance == null) instance = new CoverArt();
        return instance;
    }
    private CoverArt() { }
    public synchronized void start(Callback cb) { callback = cb; running = true; }
    public synchronized void stop(Callback owner) {
        if (owner != null && callback != owner) return;
        callback = null;
        running = false;
        resetSession();
    }
    public boolean isRunning() { return running; }
    public synchronized void resetSession() {
        available = false;
        artId = 0;
        currentPath = null;
    }
    public boolean hasCoverArt() { return available; }
    public String getPath() { return currentPath; }
    public int getArtId() { return artId; }
    /** Called by the stock DSI listener; the BAP callback marshals to its dispatcher.
     * Picture IDs retain all signed int32 bits, including zero. */
    public void update(ResourceLocator resource, boolean valid) {
        Callback cb;
        String path = valid && resource != null ? resource.getUrl() : null;
        int id = resource != null ? resource.getId() : 0;
        valid = valid && path != null && path.length() > 0;
        synchronized (this) {
            if (!running) return;
            if (valid == available && (!valid || (id == artId && path.equals(currentPath)))) return;
            currentPath = valid ? path : null;
            artId = valid ? id : 0;
            available = valid;
            cb = callback;
        }
        if (cb != null) {
            try { cb.onNewCoverArt(valid ? path : null, valid ? id : 0); }
            catch (Exception e) { Log.e(TAG, "Callback error", e); }
        }
    }
}
