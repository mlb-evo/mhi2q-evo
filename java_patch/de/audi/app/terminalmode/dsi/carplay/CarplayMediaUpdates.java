package de.audi.app.terminalmode.dsi.carplay;

import de.audi.app.terminalmode.events.PlaybackInfoChangedEvent;
import org.dsi.ifc.carplay.DSICarplay;
import org.dsi.ifc.carplay.PlaybackInfo;
import org.dsi.ifc.carplay.TrackData;

/** Normalize DSI music withdrawal and preserve the verified playback enums. */
public final class CarplayMediaUpdates {
    private static final int DSI_VALID = 1;
    private static final int DSI_CONFIRM = 0x80;
    public static final int MILLISECONDS_PER_SECOND = 1000;
    public static final int UNKNOWN_POSITION_SECONDS = de.audi.app.terminalmode.events.TrackPlayPositionEvent.INVALID;
    private CarplayMediaUpdates() { }
    public static boolean valid(int validity) {
        return (validity & ~DSI_CONFIRM) == DSI_VALID;
    }
    public static TrackData track(TrackData state, int validity) {
        if (!valid(validity) || state == null) {
            return new TrackData("", 0, "", "", "", "");
        }
        return new TrackData(state.getTitle(), state.getDuration(), state.getAlbum(),
            state.getArtist(), state.getGenre(), state.getComposer());
    }
    public static PlaybackInfoChangedEvent.PlaybackState playback(PlaybackInfo state, int validity) {
        if (!valid(validity) || state == null) return PlaybackInfoChangedEvent.PlaybackState.INVALID;
        switch (state.getStatus()) {
            case DSICarplay.PLAYBACKSTATE_STOPPED: return PlaybackInfoChangedEvent.PlaybackState.STOPPED;
            case DSICarplay.PLAYBACKSTATE_PLAYING: return PlaybackInfoChangedEvent.PlaybackState.PLAYING;
            case DSICarplay.PLAYBACKSTATE_PAUSED: return PlaybackInfoChangedEvent.PlaybackState.PAUSED;
            case DSICarplay.PLAYBACKSTATE_SEEKFORWARD: return PlaybackInfoChangedEvent.PlaybackState.SEEKFORWARD;
            case DSICarplay.PLAYBACKSTATE_SEEKBACKWARD: return PlaybackInfoChangedEvent.PlaybackState.SEEKBACKWARD;
            default: return PlaybackInfoChangedEvent.PlaybackState.INVALID;
        }
    }
}
