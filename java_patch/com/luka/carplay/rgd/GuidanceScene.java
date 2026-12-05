package com.luka.carplay.rgd;

import com.luka.carplay.bus.CarplayBus;

/** Manager-owned semantic scene. Java validates/forwards bytes and encodes HUD
 * descriptors; it does not read maps or infer lane connectivity. Liveness is
 * the manager publication heartbeat, independently of GPS sample freshness. */
final class GuidanceScene {
    static final int MAGIC=0x43505343, VERSION=7, WORD_BYTES=4,
        MAX_LANES=8, MAX_DIAGRAM_SIDES=18, DIAGRAM_EXIT=196, DIAGRAM_COUNT=200, DIAGRAM_SIDES=204,
        EXIT_SECONDARY=DIAGRAM_SIDES+MAX_DIAGRAM_SIDES*WORD_BYTES,
        /* Stock ExitView identifiers (exit_identifier.h): ASCII, NUL-terminated,
         * zero-padded to whole words; empty unless the view is EXIT. */
        EXIT_ID_HEADER_CHARS=2, EXIT_ID_RECORD_CHARS=4, EXIT_ID_RECORDS=32, EXIT_ID_EXTRAS=16,
        EXIT_ID_CAPACITY=EXIT_ID_HEADER_CHARS+(EXIT_ID_RECORDS+EXIT_ID_EXTRAS)*(EXIT_ID_RECORD_CHARS+1)+1,
        EXIT_ID_BYTES=(EXIT_ID_CAPACITY+WORD_BYTES-1)/WORD_BYTES*WORD_BYTES,
        EXIT_GENERAL=EXIT_SECONDARY+MAX_LANES*WORD_BYTES, EXIT_REDUCED=EXIT_GENERAL+EXIT_ID_BYTES,
        HEADER=EXIT_REDUCED+EXIT_ID_BYTES,
        ROAD_CLASS=0, ROAD_LANES=ROAD_CLASS+WORD_BYTES, ROAD_POINTS=ROAD_LANES+WORD_BYTES,
        ROAD_HEADER=ROAD_POINTS+WORD_BYTES, POINT_BYTES=3*WORD_BYTES,
        STYLE_CLASS=40, ROAD_CLASSES=7, ICON_COUNT=10,
        MAX_VIEW=8, MAX_ROADS=20, MAX_POINTS=128,
        MAX_LANE_ANGLES=16,
        LANE_POSSIBLE=1, LANE_RECOMMENDED=2,
        LANE_POSITION=0, LANE_STATUS=4, LANE_PRIMARY=8, LANE_ANGLES=12, LANE_VALUES=16,
        LANE_BYTES=LANE_VALUES+MAX_LANE_ANGLES*WORD_BYTES,
        LANE_COUNT=136, LANE_SHOWING=140, LANE_COMPLETE=144, AVAILABLE=152,
        MAX_BYTES=HEADER+MAX_LANES*LANE_BYTES+MAX_ROADS*(ROAD_HEADER+MAX_POINTS*POINT_BYTES),
        ROUTE=8, MANEUVER=16, MAP_KEY=24, VIEW=32, FLAGS=36,
        MAP=1, STYLE=2, ACTIVE=4, HUD=8, DIAGRAM=16, HUD_PHONE=32,
        ALL_FLAGS=MAP|STYLE|ACTIVE|HUD|DIAGRAM|HUD_PHONE,
        ROAD_COUNT=56, ENTRY=60, EXIT=64, HUD_EXIT=84, HUD_COUNT=88, HUD_SIDES=92,
        MAP_ICON=132, EXIT_RECOMMENDED=156, EXIT_DIRECTION=160, EXIT_DIRECTIONS=164,
        DEGREES_HALF_TURN=180, EXIT_DIRECTION_COUNT=16, EXIT_STRAIGHT=8,
        MAX_EXIT_BRANCHES=3, EXIT_SIDE_FIRST=6, EXIT_SIDE_LAST=10,
        HUD_ANGLE_SCALE=2, ROUTE_ENDS=2,
        EXIT_VIEW=3, MAX_HUD_SIDES=10, HALF_TURN=DEGREES_HALF_TURN*HUD_ANGLE_SCALE,
        BEGIN=0x13, DATA=0x14, COMMIT=0x15,
        TOKEN=0, SIZE=4, DATA_START=8,
        CHUNK_BYTES=NavigationSnapshot.PACKET_BYTES-NavigationSnapshot.HEADER_BYTES-DATA_START;
    /* Manager signals an unchanged live scene every 1000 ms (carplay_rgd.c
     * GUIDANCE_HEARTBEAT_MS); two lost signals are tolerated. */
    static final char EXIT_ID_TOKEN_SEPARATOR='-', EXIT_ID_SECTION_SEPARATOR='+';
    static final long LIVE_MS=3000L;
    private byte[] bytes;
    private long receivedAt;
    private int sequence;
    private static int u32(byte[] p,int at) {
        return ((p[at]&255)<<24)|((p[at+1]&255)<<16)|((p[at+2]&255)<<8)|(p[at+3]&255);
    }
    private static long u64(byte[] p,int at) {return ((long)u32(p,at)<<32)|(u32(p,at+4)&0xffffffffL);}
    private static boolean valid(byte[] p) {
        if(p.length<HEADER||p.length>MAX_BYTES||u32(p,0)!=MAGIC||u32(p,4)!=VERSION)return false;
        int flags=u32(p,FLAGS),count=u32(p,ROAD_COUNT),view=u32(p,VIEW);
        if((flags&~ALL_FLAGS)!=0||count<0||count>MAX_ROADS||view<0||view>MAX_VIEW)return false;
        if((flags&ACTIVE)!=0 && (u64(p,ROUTE)<=0L||u64(p,MANEUVER)<=0L))return false;
        if((flags&(MAP|STYLE|HUD))!=0 && (flags&ACTIVE)==0)return false;
        if(u32(p,MAP_ICON)<0||u32(p,MAP_ICON)>=ICON_COUNT)return false;

        if((flags&MAP)!=0) {
            if(u64(p,MAP_KEY)==0L||count<2||u32(p,ENTRY)<0||u32(p,ENTRY)>=count||
               u32(p,EXIT)<0||u32(p,EXIT)>=count||u32(p,ENTRY)==u32(p,EXIT))return false;
        } else if(count!=0||u64(p,MAP_KEY)!=0L||p.length!=HEADER+u32(p,LANE_COUNT)*LANE_BYTES)return false;
        if((flags&STYLE)!=0 && (u32(p,STYLE_CLASS)<0||u32(p,STYLE_CLASS)>=ROAD_CLASSES))return false;
        int lanes=u32(p,LANE_COUNT),available=u32(p,AVAILABLE);
        if(lanes<0||lanes>MAX_LANES||u32(p,LANE_SHOWING)<0||u32(p,LANE_SHOWING)>1||u32(p,LANE_COMPLETE)<0||u32(p,LANE_COMPLETE)>1||
            (available & ~((1<<(MAX_VIEW+1))-2))!=0 || (view!=0 && (available&(1<<view))==0))return false;
        int recommended=u32(p,EXIT_RECOMMENDED),direction=u32(p,EXIT_DIRECTION);
        if(view==EXIT_VIEW) {
            if((flags&ACTIVE)==0||direction<=0||direction>=EXIT_DIRECTION_COUNT||lanes==0||recommended==0||(recommended>>>lanes)!=0||u32(p,LANE_SHOWING)!=1||u32(p,LANE_COMPLETE)!=1)return false;
        } else if(recommended!=0||direction!=0)return false;
        int laneEnd=HEADER+lanes*LANE_BYTES;
        if(p.length<laneEnd)return false;
        int previous=0,mask=0;
        for(int i=0;i<MAX_LANES;i++) {
            int d=u32(p,EXIT_DIRECTIONS+i*WORD_BYTES),e=u32(p,EXIT_SECONDARY+i*WORD_BYTES);
            if(view==EXIT_VIEW&&i<lanes) {
                int status=u32(p,HEADER+i*LANE_BYTES+LANE_STATUS);
                if((status!=LANE_POSSIBLE&&status!=LANE_RECOMMENDED)||
                    (((recommended&(1<<i))!=0)!=(status==LANE_RECOMMENDED)))return false;
                if(d<=0||d>=EXIT_DIRECTION_COUNT||e<0||e>=EXIT_DIRECTION_COUNT||e==d||
                    ((recommended&(1<<i))!=0&&d!=direction&&e!=direction))return false;
                int low=e!=0&&e<d?e:d,high=e>d?e:d;
                if((i>0&&low<previous)||(e!=0&&d!=EXIT_STRAIGHT&&e!=EXIT_STRAIGHT))return false;
                previous=high;
                mask|=1<<d;
                if(e!=0)mask|=1<<e;
            } else if(d!=0||e!=0)return false;
        }
        int branches=0,left=0,right=0;
        for(int d=1;d<EXIT_DIRECTION_COUNT;d++)if((mask&(1<<d))!=0) {
            branches++;if(d<EXIT_STRAIGHT)left++;else if(d>EXIT_STRAIGHT)right++;
        }
        int sideMask=((1<<(EXIT_SIDE_LAST+1))-1)^((1<<EXIT_SIDE_FIRST)-1);
        if(branches>MAX_EXIT_BRANCHES||(branches>1&&((mask&(1<<EXIT_STRAIGHT))==0||left>1||right>1||(mask&~sideMask)!=0)))return false;
        int general=identifierLength(p,EXIT_GENERAL),reduced=identifierLength(p,EXIT_REDUCED);
        if(general<0||reduced<0||(view!=EXIT_VIEW&&(general!=0||reduced!=0)))return false;
        int diagramCount=u32(p,DIAGRAM_COUNT),diagramExit=u32(p,DIAGRAM_EXIT);
        if((flags&DIAGRAM)!=0) {
            if((flags&ACTIVE)==0||diagramCount<0||diagramCount>MAX_DIAGRAM_SIDES||diagramExit<=-DEGREES_HALF_TURN||diagramExit>=DEGREES_HALF_TURN)return false;
        } else if(diagramCount!=0||diagramExit!=0)return false;
        for(int i=0;i<MAX_DIAGRAM_SIDES;i++) {
            int a=u32(p,DIAGRAM_SIDES+i*WORD_BYTES);
            if(i<diagramCount) {
                if(a<=-DEGREES_HALF_TURN||a>=DEGREES_HALF_TURN||a==diagramExit||
                    (i>0&&a<=u32(p,DIAGRAM_SIDES+(i-1)*WORD_BYTES)))return false;
            } else if(a!=0)return false;
        }
        if((flags&HUD_PHONE)!=0&&(flags&HUD)==0)return false;
        int sides=u32(p,HUD_COUNT);
        if((flags&HUD)!=0) {
            boolean phone=(flags&HUD_PHONE)!=0;
            if(sides<1||sides>MAX_HUD_SIDES)return false;
            if(phone) {if((flags&DIAGRAM)==0||sides!=diagramCount||u32(p,HUD_EXIT)!=diagramExit*HUD_ANGLE_SCALE)return false;}
            else if((flags&MAP)==0||sides!=count-ROUTE_ENDS)return false;
            if(u32(p,HUD_EXIT)<-HALF_TURN||u32(p,HUD_EXIT)>HALF_TURN)return false;
            for(int i=0;i<sides;i++) {
                int a=u32(p,HUD_SIDES+i*WORD_BYTES);
                if(a<-HALF_TURN||a>HALF_TURN||(phone&&a!=u32(p,DIAGRAM_SIDES+i*WORD_BYTES)*HUD_ANGLE_SCALE))return false;
            }
        } else if(sides!=0)return false;
        int at=laneEnd;
        if(p.length<at)return false;
        for(int i=0;i<lanes;i++) {
            int l=HEADER+i*LANE_BYTES,pos=u32(p,l+LANE_POSITION),status=u32(p,l+LANE_STATUS),primary=u32(p,l+LANE_PRIMARY),angles=u32(p,l+LANE_ANGLES);
            if(pos<0||pos>65535||status<0||status>255||primary<-32768||primary>32767||angles<0||angles>MAX_LANE_ANGLES)return false;
            for(int j=0;j<MAX_LANE_ANGLES;j++){int a=u32(p,l+LANE_VALUES+j*WORD_BYTES);if(a<-32768||a>32767||(j>=angles&&a!=0))return false;}
        }
        for(int i=0;i<count;i++) {
            if(p.length-at<ROAD_HEADER)return false;
            int points=u32(p,at+ROAD_POINTS),roadClass=u32(p,at+ROAD_CLASS);
            if(points<2||points>MAX_POINTS||roadClass<0||roadClass>=ROAD_CLASSES)return false;
            at+=ROAD_HEADER;
            if(p.length-at<points*POINT_BYTES)return false;
            for(int j=0;j<points*POINT_BYTES;j+=WORD_BYTES) {
                float f=Float.intBitsToFloat(u32(p,at+j));
                if(Float.isNaN(f)||Float.isInfinite(f))return false;
            }
            at+=points*POINT_BYTES;
        }
        return at==p.length;
    }
    /** Identifier length, or -1 unless identifier characters are followed by
     * zeros to the end of the field. */
    private static int identifierLength(byte[] p,int at) {
        int n=0;
        while(n<EXIT_ID_BYTES&&p[at+n]!=0) {
            int c=p[at+n++]&255;
            if(!(c>='0'&&c<='9')&&!(c>='A'&&c<='F')&&c!=EXIT_ID_TOKEN_SEPARATOR&&c!=EXIT_ID_SECTION_SEPARATOR)return -1;
        }
        if(n>=EXIT_ID_CAPACITY)return -1;
        for(int i=n;i<EXIT_ID_BYTES;i++)if(p[at+i]!=0)return -1;
        return n;
    }
    void reset() {bytes=null;receivedAt=0L;sequence=0;}
    /** CarplayBus EVT_GUIDANCE_SCENE: u32 sequence + complete scene. An
     * invalid frame withdraws the previous scene. Returns true on change. */
    boolean accept(byte[] frame,int len,long now) {
        byte[] next=null;
        int body=len-CarplayBus.GUIDANCE_SCENE_OFFSET;
        if(frame!=null && len<=frame.length && body>=HEADER && body<=MAX_BYTES) {
            next=new byte[body];
            System.arraycopy(frame,CarplayBus.GUIDANCE_SCENE_OFFSET,next,0,body);
            if(!valid(next))next=null;
        }
        boolean changed=!HudMapGeometry.equal(bytes,next);
        if(changed)bytes=next; /* a sticky replay keeps the same scene instance */
        receivedAt=now;
        sequence=next==null?0:u32(frame,CarplayBus.GUIDANCE_SEQUENCE_OFFSET);
        return changed;
    }
    /** CarplayBus EVT_GUIDANCE_ALIVE: extends only the scene with the same
     * sequence; never revives a withdrawn or replaced scene. */
    void alive(byte[] frame,int len,long now) {
        if(bytes==null||frame==null||len!=CarplayBus.GUIDANCE_ALIVE_BYTES||len>frame.length||
           sequence==0||u32(frame,CarplayBus.GUIDANCE_SEQUENCE_OFFSET)!=sequence)return;
        receivedAt=now;
    }
    byte[] current(long route,long maneuver,long now) {
        if(bytes==null || now<receivedAt || now-receivedAt>=LIVE_MS ||
           (u32(bytes,FLAGS)&ACTIVE)==0 || u64(bytes,ROUTE)!=route || u64(bytes,MANEUVER)!=maneuver)return null;
        return bytes;
    }
    /** Milliseconds until the live scene expires, or -1 when none is live. */
    long expiresIn(long route,long maneuver,long now) {
        if(current(route,maneuver,now)==null)return -1L;
        return Math.max(0L,receivedAt+LIVE_MS-now);
    }
    HudMapGeometry.Result hud(long route,long maneuver,long now) {
        byte[] p=current(route,maneuver,now);
        if(p==null||(u32(p,FLAGS)&HUD)==0)return null;
        int[] sides=new int[u32(p,HUD_COUNT)];
        for(int i=0;i<sides.length;i++)sides[i]=u32(p,HUD_SIDES+i*WORD_BYTES);
        return new HudMapGeometry.Result(u32(p,HUD_EXIT),sides);
    }
    static byte[] withdrawn() {
        byte[] p=new byte[HEADER];put32(p,0,MAGIC);put32(p,4,VERSION);return p;
    }
    static void put32(byte[] p,int at,int v) {
        p[at]=(byte)(v>>>24);p[at+1]=(byte)(v>>>16);p[at+2]=(byte)(v>>>8);p[at+3]=(byte)v;
    }
    static byte[] packets(byte[] scene,int token) {
        int chunks=(scene.length+CHUNK_BYTES-1)/CHUNK_BYTES;
        byte[] out=new byte[(chunks+2)*NavigationSnapshot.PACKET_BYTES];
        out[0]=(byte)BEGIN;put32(out,NavigationSnapshot.HEADER_BYTES+TOKEN,token);
        put32(out,NavigationSnapshot.HEADER_BYTES+SIZE,scene.length);
        for(int i=0;i<chunks;i++) {
            int at=(i+1)*NavigationSnapshot.PACKET_BYTES,offset=i*CHUNK_BYTES;
            out[at]=(byte)DATA;put32(out,at+NavigationSnapshot.HEADER_BYTES+TOKEN,token);
            put32(out,at+NavigationSnapshot.HEADER_BYTES+SIZE,offset);
            System.arraycopy(scene,offset,out,at+NavigationSnapshot.HEADER_BYTES+DATA_START,
                Math.min(CHUNK_BYTES,scene.length-offset));
        }
        int at=(chunks+1)*NavigationSnapshot.PACKET_BYTES;out[at]=(byte)COMMIT;
        put32(out,at+NavigationSnapshot.HEADER_BYTES+TOKEN,token);return out;
    }
}
