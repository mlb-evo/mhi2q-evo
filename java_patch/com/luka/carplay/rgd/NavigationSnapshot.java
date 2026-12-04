package com.luka.carplay.rgd;

import com.luka.carplay.framework.Log;

/** Native monotonic acquisition times, not Java wall-clock receipts.
 * This evidence never changes the phone maneuver. A separately validated map
 * result may refine HUD geometry without mutating the phone snapshot. */
public final class NavigationSnapshot {
    static final int PACKET_BYTES=48, HEADER_BYTES=2, HEADER_FLAGS=1, RECORDS=4;
    static final byte BEGIN=0x0f, FIX=0x10, GEOMETRY=0x11, COMMIT=0x12;
    static final int OWNER_FLAG=0x80, OWNER_ROUTE=11, OWNER_MANEUVER=19;
    static final int TOKEN=0, ROUTE=4, MANEUVER=12, DISTANCE_AT=20, DISTANCE=28, FLAGS=32;
    static final int FIX_EPOCH=4, FIX_AT=12, LAT=20, LON=24, COURSE=28, SPEED=32, VALID=36;
    static final int ICON=4, COUNT=5, EXIT=6, ANGLES=8, ANGLE_BYTES=2, MAX_ANGLES=18;
    static final int ACTIVE=1, HAS_EXIT=2, HAS_SIDES=4, ROUTE_SET=1;
    static final String KEY_DISTANCE_AT="nav_distance_at";
    static final String KEY_FIX_VALID="nav_fix_valid";
    static final String KEY_FIX_EPOCH="nav_fix_epoch";
    static final String KEY_FIX_AT="nav_fix_at";
    static final String KEY_LAT_E7="nav_lat_e7";
    static final String KEY_LON_E7="nav_lon_e7";
    static final String KEY_COURSE_MDEG="nav_course_mdeg";
    static final String KEY_SPEED_MM_S="nav_speed_mm_s";
    static final String[] EVIDENCE_KEYS={KEY_FIX_VALID,KEY_FIX_EPOCH,KEY_FIX_AT,
        KEY_LAT_E7,KEY_LON_E7,KEY_COURSE_MDEG,KEY_SPEED_MM_S,KEY_DISTANCE_AT};
    /** Wall time limits diagnostics only. Native acquisition time is never
     * compared with the Java wall clock or replaced by receive time. */
    static final class Diagnostic {
        private static final long INTERVAL_MS=5000L;
        private String previous;
        private long loggedAt;
        boolean changed(String value,long now) {
            if(previous!=null && (previous.equals(value) ||
                (now>=loggedAt && now-loggedAt<INTERVAL_MS))) return false;
            previous=value; loggedAt=now; return true;
        }
        void report(String stage,String value) {
            if(changed(value,System.currentTimeMillis())) Log.w("NavigationEvidence",stage+" "+value);
        }
    }
    String diagnosticSummary() {
        return "valid="+(valid!=0)+" epoch="+(fixEpoch!=0L?"present":"missing")+
            " fix-time="+(fixAt!=0L?"present":"missing")+
            " distance-time="+(distanceAt!=0L?"present":"missing");
    }
    long distanceAt, fixAt, fixEpoch;
    int valid, latitudeE7, longitudeE7, courseMdeg, speedMmS;
    void reset() {
        distanceAt=fixAt=fixEpoch=0L;
        valid=latitudeE7=longitudeE7=courseMdeg=speedMmS=0;
    }
    static void putLong(byte[] p,int at,long value) {
        for(int i=7;i>=0;--i) { p[at+i]=(byte)value; value>>>=8; }
    }
    static void putInt(byte[] p,int at,int value) {
        for(int i=3;i>=0;--i) { p[at+i]=(byte)value; value>>>=8; }
    }
    private static void putShort(byte[] p,int at,int value) { p[at]=(byte)(value>>>8); p[at+1]=(byte)value; }
    static byte[] encode(int token,long route,long maneuver,int distance,boolean active,int icon,
                         boolean hasExit,int exit,int[] sides,NavigationSnapshot fix) {
        byte[] batch=new byte[PACKET_BYTES*RECORDS];
        byte[] commands={BEGIN,FIX,GEOMETRY,COMMIT};
        for(int record=0;record<RECORDS;++record) {
            batch[record*PACKET_BYTES]=commands[record];
            putInt(batch,record*PACKET_BYTES+HEADER_BYTES+TOKEN,token);
        }
        int base=HEADER_BYTES;
        putLong(batch,base+ROUTE,route); putLong(batch,base+MANEUVER,maneuver);
        putLong(batch,base+DISTANCE_AT,fix.distanceAt); putInt(batch,base+DISTANCE,distance);
        boolean bounded=sides!=null && sides.length<=MAX_ANGLES;
        batch[base+FLAGS]=(byte)((active?ACTIVE:0)|(hasExit?HAS_EXIT:0)|(bounded?HAS_SIDES:0));
        base=PACKET_BYTES+HEADER_BYTES;
        putLong(batch,base+FIX_EPOCH,fix.fixEpoch); putLong(batch,base+FIX_AT,fix.fixAt);
        putInt(batch,base+LAT,fix.latitudeE7); putInt(batch,base+LON,fix.longitudeE7);
        putInt(batch,base+COURSE,fix.courseMdeg); putInt(batch,base+SPEED,fix.speedMmS);
        batch[base+VALID]=(byte)fix.valid;
        base=2*PACKET_BYTES+HEADER_BYTES;
        batch[base+ICON]=(byte)icon; batch[base+COUNT]=(byte)(bounded?sides.length:0);
        putShort(batch,base+EXIT,exit);
        if(bounded) for(int i=0;i<sides.length;++i) putShort(batch,base+ANGLES+i*ANGLE_BYTES,sides[i]);
        return batch;
    }
    static byte[] ownManeuver(byte[] batch,long route,long maneuver) {
        int progress=PACKET_BYTES;
        batch[progress+HEADER_FLAGS]|=(byte)OWNER_FLAG;
        putLong(batch,progress+HEADER_BYTES+OWNER_ROUTE,route);
        putLong(batch,progress+HEADER_BYTES+OWNER_MANEUVER,maneuver);
        return batch;
    }
}
