/*
 * StockClusterMap - parks the stock kombi (VC) map while the CarPlay cluster map is presented.
 *
 * ClusterService#showKombiMap is the single stock entry that shows/hides the kombi map
 * instance: showing selects a shown context, hiding selects CtxHidden, whose prologue calls
 * MapViewerControl viewSetVisible(false) and freezes the view.  The patched ClusterService
 * consults isSuppressed() there, so later stock show requests (VC visibility, kombi-map ready,
 * operation state) keep the map hidden until the CarPlay presentation ends.  The kombi map
 * instance itself stays initialized for an immediate stock fallback.
 */
package com.luka.carplay.core;

import com.luka.carplay.framework.Log;

import de.audi.tghu.navi.app.Navigation;
import de.audi.tghu.navi.app.cluster.ClusterService;

public final class StockClusterMap {
    private static volatile boolean suppressed;

    private StockClusterMap() { }

    public static boolean isSuppressed() { return suppressed; }

    /** Called only by the ScreenModule worker; the stock refresh runs on NavigationJobs. */
    public static void setSuppressed(boolean value) {
        if (suppressed == value) return;
        suppressed = value;
        Log.w("MapProbe", value ? "stock cluster map hidden (CarPlay map presented)"
            : "stock cluster map restored");
        Navigation navigation = Navigation.getInstance();
        if (navigation == null || navigation.getDispatcher() == null) return; // gate applies on next show
        try {
            navigation.getDispatcher().execute(new Runnable() {
                public void run() {
                    Navigation current = Navigation.getInstance();
                    ClusterService cs = current != null ? current.getClusterService() : null;
                    if (cs != null) cs.refreshKombiMapVisibility();
                }
            });
        } catch (Throwable t) {
            Log.w("MapProbe", "stock cluster map refresh failed: " + t);
        }
    }
}
