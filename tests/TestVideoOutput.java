import com.luka.carplay.playback.P5092FilePlayer;
import de.audi.atip.interapp.media.IMediaFileSessionPlayer;

/** Output double for tests whose scope is native entry ownership. */
public final class TestVideoOutput implements P5092FilePlayer.VideoOutput {
    public boolean configure(Object owner, IMediaFileSessionPlayer player) { return true; }
    public boolean show(Object owner, int context) { return true; }
    public boolean confirmed(Object owner) { return true; }
    public boolean release(Object owner) { return true; }
}
