package com.luka.carplay.rgd;

/** Per-connection owned semantic result. No BAP calls from the socket reader.
 * The input token identifies the entire sent native evidence, not an animation.
 * Lease deadline starts at enqueue, conservatively subtracting the complete RTT. */
final class HudMapGeometry {
    static final byte EVENT=(byte)0x84;
    static final int WITHDRAWN=0, VALID=1, MIN_SIDES=1, HEADER=2, TOKEN=0, ROUTE=4, MANEUVER=12,
        LEASE=20, COUNT=22, EXIT=24, SIDES=26, ANGLE_BYTES=2, MAX_SIDES=(NavigationSnapshot.PACKET_BYTES-HEADER-SIDES)/ANGLE_BYTES,
        USED=SIDES+MAX_SIDES*ANGLE_BYTES, MAX_LEASE_MS=2000,
        EVENT_BYTE=0, FLAGS_BYTE=NavigationSnapshot.HEADER_FLAGS,
        ANGLE_SCALE=2, HALF_TURN=180*ANGLE_SCALE, TEMPLATE_TOKEN=1;
    static final long EXPIRY_POLL_MS=100L;
    static final class Result {
        final int exitHalf;
        final int[] sidesHalf;
        Result(int exit,int[] sides) {exitHalf=exit;sidesHalf=sides;}
    }
    private byte[] input;
    private int token;
    private long sentAt, receivedAt, deadline, lastNow;
    private Result result;
    static boolean equal(byte[] a,byte[] b) {
        if(a==b) return true;
        if(a==null || b==null || a.length!=b.length) return false;
        for(int i=0;i<a.length;i++) if(a[i]!=b[i]) return false;
        return true;
    }
    void reset() {input=null;token=0;sentAt=receivedAt=deadline=lastNow=0L;result=null;}
    boolean sameInput(byte[] desired) {return equal(input,desired);}
    void sent(byte[] desired,int identity,long now) {
        input=desired;token=identity;sentAt=lastNow=now;receivedAt=deadline=0L;result=null;
    }
    private static int u16(byte[] p,int at) {return ((p[at]&255)<<8)|(p[at+1]&255);}
    static int halfToDegrees(int angle) {return angle>=0?(angle+ANGLE_SCALE/2)/ANGLE_SCALE:(angle-ANGLE_SCALE/2)/ANGLE_SCALE;}
    private static int angle(byte[] p,int at) {int a=u16(p,at);return (short)a;}
    private static int u32(byte[] p,int at) {
        return ((p[at]&255)<<24)|((p[at+1]&255)<<16)|((p[at+2]&255)<<8)|(p[at+3]&255);
    }
    private static long u64(byte[] p,int at) {return ((long)u32(p,at)<<32)|(u32(p,at+4)&0xffffffffL);}
    private boolean withdraw() {boolean changed=result!=null;result=null;return changed;}
    boolean receive(byte[] p,long now) {
        if(p==null || p.length!=NavigationSnapshot.PACKET_BYTES || p[EVENT_BYTE]!=EVENT) return false;
        int identity=u32(p,HEADER+TOKEN);
        if(p[FLAGS_BYTE]==WITHDRAWN) {
            if(identity==0 || identity==token) return withdraw();
            return false;
        }
        if(input==null || identity!=token) return false;
        if(p[FLAGS_BYTE]!=VALID || now<sentAt || now<lastNow) return withdraw();
        if(u64(p,HEADER+ROUTE)!=u64(input,NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.ROUTE) ||
           u64(p,HEADER+MANEUVER)!=u64(input,NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.MANEUVER)) return withdraw();
        int lease=u16(p,HEADER+LEASE),count=p[HEADER+COUNT]&255;
        int geometry=2*NavigationSnapshot.PACKET_BYTES+NavigationSnapshot.HEADER_BYTES;
        int required=NavigationSnapshot.ACTIVE|NavigationSnapshot.HAS_EXIT;
        if(((input[NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.FLAGS]&255)&required)!=required ||
           (input[geometry+NavigationSnapshot.COUNT]&255)>count) return withdraw();
        if(lease<=0 || lease>MAX_LEASE_MS || count<MIN_SIDES || count>MAX_SIDES || p[HEADER+COUNT+1]!=0) return withdraw();
        for(int i=HEADER+USED;i<p.length;i++) if(p[i]!=0) return withdraw();
        int exit=angle(p,HEADER+EXIT);if(exit<-HALF_TURN || exit>HALF_TURN) return withdraw();
        int[] sides=new int[count];
        for(int i=0;i<count;i++) {sides[i]=angle(p,HEADER+SIDES+i*ANGLE_BYTES);if(sides[i]<-HALF_TURN || sides[i]>HALF_TURN) return withdraw();}
        for(int i=count;i<MAX_SIDES;i++) if(u16(p,HEADER+SIDES+i*ANGLE_BYTES)!=0) return withdraw();
        long until=sentAt+lease;
        if(until<sentAt || now>=until) return withdraw();
        Result next=new Result(exit,sides);
        boolean changed=result==null || result.exitHalf!=exit || result.sidesHalf.length!=count;
        if(!changed) for(int i=0;i<count;i++) if(result.sidesHalf[i]!=sides[i]) changed=true;
        long previousDeadline=deadline;
        result=next;deadline=deadline==0L?until:Math.min(deadline,until);receivedAt=lastNow=now;
        return changed || (previousDeadline>0L && deadline<previousDeadline);
    }
    Result current(byte[] desired,long now) {
        if(result==null) return null;
        if(!sameInput(desired) || now<lastNow || now<sentAt || now<receivedAt || now>=deadline) {result=null;return null;}
        lastNow=now;return result;
    }
    long waitMillis(long now) {
        if(current(input,now)==null) return -1L;
        return Math.min(EXPIRY_POLL_MS,deadline-now);
    }
}
