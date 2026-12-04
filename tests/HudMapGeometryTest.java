package com.luka.carplay.rgd;
public final class HudMapGeometryTest {
    static void check(boolean value,String message) {if(!value) throw new AssertionError(message);}
    static byte[] packet() {
        byte[] p=new byte[48];
        int[] literal={0x84,1,1,2,3,4,1,2,3,4,5,6,7,8,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x05,0xdc,1,0,0,0x5a,0xff,0x4c};
        for(int i=0;i<literal.length;i++) p[i]=(byte)literal[i];return p;
    }
    static byte[] input() {
        NavigationSnapshot fix=new NavigationSnapshot();fix.fixEpoch=9;fix.fixAt=9000;fix.distanceAt=9100;
        fix.valid=1;fix.latitudeE7=569499905;fix.longitudeE7=241002608;fix.courseMdeg=330642;fix.speedMmS=10000;
        return NavigationSnapshot.encode(1,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90},fix);
    }
    public static void main(String[] args) {
        HudMapGeometry map=new HudMapGeometry();byte[] source=input(),p=packet();
        map.sent(source,0x01020304,10000);
        check(map.receive(p,10100),"independent native vector");
        HudMapGeometry.Result r=map.current(source,10100);
        check(r!=null && r.exitHalf==90 && r.sidesHalf[0]==-180,"signed angle decoding");
        check(map.waitMillis(10100)<=100,"independent bounded expiry wake");
        check(!map.receive(p,11000),"same result must not republish");
        check(map.current(source,11500)==null,"receipt replay cannot extend original lease");
        map.sent(source,0x01020304,20000);check(map.receive(p,20100),"new input acquisition");
        byte[] old=packet();old[5]=5;check(!map.receive(old,20101),"old token ignored");
        check(map.current(source,20101)!=null,"old token cannot revoke current");
        byte[] bad=packet();bad[47]=1;check(map.receive(bad,20102),"malformed current reply withdraws");
        check(map.current(source,20102)==null,"no partially decoded result");
        map.sent(source,0x01020304,30000);map.receive(p,30100);
        check(map.current(source,30099)==null,"backward receipt clock revokes");
        map.sent(source,0x01020304,40000);map.receive(p,40100);
        byte[] changed=input();changed[NavigationSnapshot.PACKET_BYTES+2+NavigationSnapshot.LAT]++;
        check(map.current(changed,40101)==null,"different fix cannot borrow geometry");
        map.sent(source,0x01020304,50000);map.receive(p,50100);
        byte[] revoke=new byte[48];revoke[0]=(byte)0x84;check(map.receive(revoke,50101),"unowned clear barrier");
        check(map.current(source,50101)==null,"withdrawal restores phone");
        map.reset();check(!map.receive(p,50102) && map.current(source,50102)==null,"connection reset rejects old input");
        check(HudMapGeometry.halfToDegrees(-3)==-2 && HudMapGeometry.halfToDegrees(3)==2,"signed half-degree conversion");
        byte[] simplified=input();
        simplified[NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.FLAGS]=
            (byte)(NavigationSnapshot.ACTIVE|NavigationSnapshot.HAS_EXIT);
        simplified[2*NavigationSnapshot.PACKET_BYTES+NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.COUNT]=0;
        byte[] richer=packet();
        richer[HudMapGeometry.HEADER+HudMapGeometry.COUNT]=3;
        richer[32]=0; richer[33]=(byte)180;
        map.sent(simplified,0x01020304,60000);
        check(map.receive(richer,60100),"map can supply omitted side branches");
        check(map.current(simplified,60100).sidesHalf.length==3,"all map branches reach HUD");
        System.out.println("HudMapGeometryTest passed");
    }
}
