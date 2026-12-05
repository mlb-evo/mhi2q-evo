package com.luka.carplay.rgd;

/** BAP geometry conversion helpers. Geometry ownership and liveness belong to
 * the manager scene, independently of any graphics socket. */
final class HudMapGeometry {
    static final int ANGLE_SCALE=2;
    static final long EXPIRY_POLL_MS=100L;
    static final class Result {
        final int exitHalf;
        final int[] sidesHalf;
        Result(int exit,int[] sides) {exitHalf=exit;sidesHalf=sides;}
    }
    static int halfToDegrees(int angle) {
        return angle>=0?(angle+ANGLE_SCALE/2)/ANGLE_SCALE:(angle-ANGLE_SCALE/2)/ANGLE_SCALE;
    }
    static boolean equal(byte[] a,byte[] b) {
        if(a==b)return true;
        if(a==null||b==null||a.length!=b.length)return false;
        for(int i=0;i<a.length;i++)if(a[i]!=b[i])return false;
        return true;
    }
}
