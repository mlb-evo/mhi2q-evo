package com.luka.carplay.core;

import com.luka.carplay.bus.CarplayBus;
import com.luka.carplay.playback.NativeEntrySource;
import com.luka.carplay.playback.PlaybackEndpoint;
import com.luka.carplay.playback.P5092VideoDisplay;
import com.luka.carplay.playback.P5092PlaybackAudio;
import de.audi.atip.hmi.view.IDisplayManager;
import de.audi.atip.hmi.HMIService;
import de.audi.atip.interapp.media.IMediaFilePlayerService;
import de.esolutions.fw.util.commons.job.DispatcherBase;

/** Resolves the stock service and releases that exact reference after native close. */
final class PlaybackModule implements Module {
    private PlaybackEndpoint endpoint;
    public String name() { return "playback"; }
    public synchronized boolean start(FrameworkRef framework) {
        if (framework == null || !framework.isReady()) return false;
        if (endpoint != null) {
            if (!endpoint.isClosed()) return !endpoint.isClosing();
            endpoint = null;
        }
        final FrameworkRef.ServiceHandle handle = framework.getServiceHandle(IMediaFilePlayerService.class);
        if (handle == null) return false;
        Object service = handle.service();
        if (!(service instanceof IMediaFilePlayerService) || !(service instanceof NativeEntrySource.MediaOwner)) {
            handle.release(); return false;
        }
        final DispatcherBase dispatcher = ((NativeEntrySource.MediaOwner) service).carplayDispatcher();
        if (dispatcher == null || dispatcher.getTimeSource() == null) { handle.release(); return false; }
        final IDisplayManager display;
        try {
            HMIService hmi = framework.framework().getHMIService();
            display = hmi == null ? null : hmi.getDisplayManager();
        } catch (RuntimeException unavailable) { handle.release(); return false; }
        if (display == null) { handle.release(); return false; }
        final CarplayBus bus = CarplayBus.getInstance();
        final PlaybackEndpoint actor = new PlaybackEndpoint((IMediaFilePlayerService) service,
            dispatcher, new NativeEntrySource(), new P5092VideoDisplay(display, new P5092VideoDisplay.Clock() {
                public long now() { return dispatcher.getTimeSource().getCurrentTime(); }
            }), P5092PlaybackAudio.INSTANCE, new PlaybackEndpoint.Peer() {
                public boolean callActive() { return com.luka.carplay.telephony.GatedPhoneService.hasActiveCalls(); }
                public int generation() { return bus.currentGeneration(); }
                public boolean event(int generation, byte[] data) {
                    return bus.sendScoped(CarplayBus.CMD_PLAYBACK_EVENT, CarplayBus.FLAG_BINARY,
                        data, data.length, generation);
                }
                public boolean reply(int generation, byte[] data) {
                    return bus.sendScoped(CarplayBus.CMD_PLAYBACK_REPLY, CarplayBus.FLAG_BINARY,
                        data, data.length, generation);
                }
            }, new PlaybackEndpoint.Clock() {
                public long now() { return dispatcher.getTimeSource().getCurrentTime(); }
            });
        endpoint = actor;
        bus.on(CarplayBus.EVT_PLAYBACK, actor);
        Thread monitor = new Thread(new Runnable() {
            public void run() {
                try {
                    while (!actor.isClosed()) {
                        actor.pulse();
                        try { Thread.sleep(100); } catch (InterruptedException stopped) { }
                    }
                } finally { handle.release(); }
            }
        }, "carplay-playback-lease");
        monitor.setDaemon(true);
        monitor.start();
        return true;
    }
    public synchronized void stop() {
        CarplayBus.getInstance().off(CarplayBus.EVT_PLAYBACK);
        if (endpoint != null) endpoint.close();
    }
}
