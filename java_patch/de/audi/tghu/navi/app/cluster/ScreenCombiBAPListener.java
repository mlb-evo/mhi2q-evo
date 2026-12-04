package de.audi.tghu.navi.app.cluster;

import com.luka.carplay.core.ScreenModule;
import com.luka.carplay.core.ClusterAppearance;
import com.luka.carplay.framework.Log;
import de.audi.atip.log.LogChannel;
import de.audi.atip.mmicombi.IViewSizeManager;
import de.audi.tghu.command.ICommandListFactory;
import de.audi.tghu.navi.app.NavigationEnv;
import de.audi.tghu.navi.app.OperationManager;
import de.audi.tghu.navi.app.SpeechManager;
import de.audi.tghu.navi.app.audio.AudioStateMachine;
import de.audi.tghu.navi.app.map.MapManager;

/**
 * Steering-wheel roller and VC map-presentation listener.
 *
 * Feeds the VC's KDK visibility (FctID 44) and stage (FctID 54) to the CarPlay layer
 * controller. Retains stock scale handling and its BAP acknowledgement. While the cluster
 * video lease is applied, also forwards steps to the phone's cluster map.
 */
public final class ScreenCombiBAPListener extends CombiBAPListener {
    /** Apply the accepted VC state before its Status acknowledgement. This boundary also
     * covers internal supplementary visibility changes and the initial Status replay. */
    protected void updateMapVisibility() {
        com.luka.carplay.cluster.ClusterLayerController.onVcVisibility(this.supplementaryMapViewVisible);
        super.updateMapVisibility();
    }

    /** Every NavSD MapView Status (VC SetGet and setup restore at startup) passes here: the
     * VC Traffic item ("Движение") selects the CarPlay cluster map. Stock keeps persisting the
     * kombi map representation, so the choice survives restarts and the Traffic map remains
     * the fallback without a phone. */
    protected void updateMapView() {
        ScreenModule.onVcMapView(this.mapView);
        super.updateMapView();
    }

    /** Stock setMapView switches the kombi map representation; keep a hidden map hidden. */
    public void setMapView(int mapView, int supplementaryMapView) {
        super.setMapView(mapView, supplementaryMapView);
        if (com.luka.carplay.core.StockClusterMap.isSuppressed())
            this.clusterservice.refreshKombiMapVisibility();
    }

    /** VC FctID 54: the large map view selects the popup KDK stage. */
    public void setMapPresentation(boolean largeMapView, boolean leftMenu, boolean rightMenu) {
        com.luka.carplay.cluster.ClusterLayerController.onVcPresentation(largeMapView);
        super.setMapPresentation(largeMapView, leftMenu, rightMenu);
    }

    public void setMapScale(int steps) {
        if (steps != 0 && ScreenModule.isCarPlayVideoVisible()) {
            boolean sent = ScreenModule.zoomMap(steps);
            Log.i("MfwZoom", "cluster steps=" + steps + " queued=" + sent);
        }
        super.setMapScale(steps);
    }

    public ScreenCombiBAPListener(
        ClusterService service,
        LogChannel logChannel,
        NavigationEnv env,
        SpeechManager speechManager,
        OperationManager operationManager,
        AudioStateMachine audioStateMachine,
        MapManager mapManager,
        ICommandListFactory commandListFactory,
        IViewSizeManager viewSizeManager
    ) {
        super(
            service,
            logChannel,
            env,
            speechManager,
            operationManager,
            audioStateMachine,
            mapManager,
            commandListFactory,
            viewSizeManager
        );
        ClusterAppearance.bind(new ClusterAppearance.Source() {
            public int getMode() {
                de.audi.tghu.navi.app.map.handler.ISetupHandler setup =
                    ScreenCombiBAPListener.this.mapManager.getSetupKombi();
                return setup != null && setup.isInitializationPhasefinished()
                    ? setup.getDayNightView() : -1;
            }
        });
    }
}
