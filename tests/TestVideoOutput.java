import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;

/** Output double for tests whose scope is native entry ownership. */
public final class TestVideoOutput implements P5092FilePlayer.VideoOutput, P5092FilePlayer.AudioOwnership {
    public boolean failAudioEnd;
    private Object audioOwner;
    private P5092FilePlayer.Permission permission;
    public boolean begin(Object owner, P5092FilePlayer.Permission value) {
        if (audioOwner != null || !value.allowed()) return false;
        audioOwner = owner; permission = value; return true;
    }
    public boolean current(Object owner) { return owner == audioOwner && permission.allowed(); }
    public void end(Object owner) {
        if (owner == audioOwner) {
            audioOwner = null;
            if (failAudioEnd) throw new IllegalStateException("focus replay fixture");
        }
    }
    public boolean configure(Object owner, IMediaFileSessionPlayer player) { return true; }
    public boolean show(Object owner, int context) { return true; }
    public boolean confirmed(Object owner) { return true; }
    public boolean release(Object owner) { return true; }
}
