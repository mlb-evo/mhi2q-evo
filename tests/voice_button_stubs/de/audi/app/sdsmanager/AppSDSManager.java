package de.audi.app.sdsmanager;
import de.audi.atip.interapp.ISDSServiceStatusListener;
import java.util.ArrayList;
import java.util.Iterator;
public class AppSDSManager {
    public volatile byte blocker;
    public volatile String events = "";
    public int aborts;
    public boolean abortSucceeds = true, endSynchronously;
    private final ArrayList listeners = new ArrayList();
    public byte getPTTBlocked() { return blocker; }
    public synchronized void notifyExternalSDSKeyListeners(int event) { events += event + ","; }
    public boolean abortSDSSession(boolean silent) {
        if (!silent) throw new AssertionError();
        aborts++;
        if (endSynchronously) endDialog();
        return abortSucceeds;
    }
    public void registerStatusListener(ISDSServiceStatusListener listener) {
        synchronized (listeners) { listeners.add(listener); }
    }
    public void unregisterStatusListener(ISDSServiceStatusListener listener) {
        synchronized (listeners) { listeners.remove(listener); }
    }
    public int listenerCount() { synchronized (listeners) { return listeners.size(); } }
    public void endDialog() {
        // Match firmware: iterate live listeners under the status mutex.
        synchronized (listeners) {
            for (Iterator it = listeners.iterator(); it.hasNext();) {
                ((ISDSServiceStatusListener)it.next()).notifySDSDialogEnded();
                if (listeners.size() != 1) throw new AssertionError("Listener removed in callback");
            }
        }
    }
}
