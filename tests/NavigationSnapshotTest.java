package com.luka.carplay.rgd;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.ByteArrayOutputStream;

public final class NavigationSnapshotTest {
    private static void check(boolean ok,String message) { if(!ok) throw new AssertionError(message); }
    public static void main(String[] args) throws Exception {
        NavigationSnapshot.Diagnostic diagnostic=new NavigationSnapshot.Diagnostic();
        check(diagnostic.changed("invalid",0L),"first diagnostic missing");
        check(!diagnostic.changed("invalid",6000L),"diagnostic heartbeat");
        check(!diagnostic.changed("valid",4999L),"diagnostic not throttled");
        check(diagnostic.changed("valid",5000L),"suppressed change not retried");
        check(!diagnostic.changed("invalid",9999L),"second diagnostic not throttled");
        check(diagnostic.changed("invalid",10000L),"persistent change missing");
        check(diagnostic.changed("valid",9000L),"clock rollback suppressed diagnostic");
        NavigationSnapshot n=new NavigationSnapshot();
        check(n.diagnosticSummary().equals("valid=false epoch=missing fix-time=missing distance-time=missing"),"missing fix summary");
        n.distanceAt=n.fixAt=9000L; n.fixEpoch=7L; n.valid=1;
        n.latitudeE7=481173000; n.longitudeE7=115166667; n.courseMdeg=84400; n.speedMmS=11524;
        check(n.diagnosticSummary().equals("valid=true epoch=present fix-time=present distance-time=present"),"summary exposed or lost evidence");
        long route=0x0102030405060708L, maneuver=0x1112131415161718L;
        byte[] batch=NavigationSnapshot.encode(0x11223344,route,maneuver,40,true,2,true,-90,new int[]{0},n);
        FileInputStream input=new FileInputStream(args[0]);
        ByteArrayOutputStream hex=new ByteArrayOutputStream(); int value;
        while((value=input.read())>=0) if(value>' ') hex.write(value);
        input.close(); String literal=new String(hex.toByteArray(),"US-ASCII");
        check(literal.length()==batch.length*2,"fixture length");
        for(int i=0;i<batch.length;++i) check((batch[i]&255)==Integer.parseInt(literal.substring(2*i,2*i+2),16),"wire byte "+i);
        byte[] owner=NavigationSnapshot.ownManeuver(RendererServer.maneuverSnapshot(2,0,-180,0,
            new int[]{0},16,1,true,false,false,1,40,100),route,maneuver);
        check((owner[49]&255)==0xe0,"distance owner flag");
        byte[] expectedRoute={1,2,3,4,5,6,7,8};
        for(int i=0;i<8;++i) check(owner[61+i]==expectedRoute[i],"owner route byte");
        FileOutputStream out=new FileOutputStream(args[1]); out.write(owner);out.write(batch);out.close();
        byte[] missing=NavigationSnapshot.encode(1,route,maneuver,40,true,2,false,1000,null,n);
        check(missing[34]==1,"absent original geometry was invented");
        byte[] explicit=NavigationSnapshot.encode(1,route,maneuver,40,true,2,true,1000,null,n);
        check(explicit[34]==3,"explicit sentinel lost wire presence");
        explicit=NavigationSnapshot.encode(1,route,maneuver,40,true,2,true,0,null,n);
        check(explicit[34]==3 && explicit[104]==0 && explicit[105]==0,"explicit straight angle lost presence");
        int[] excessive=new int[19];
        missing=NavigationSnapshot.encode(1,route,maneuver,40,true,2,true,90,excessive,n);
        check(missing[34]==3 && missing[103]==0,"truncated shape was marked complete");
        n.reset(); check(n.distanceAt==0 && n.fixAt==0 && n.valid==0,"reset retained evidence");
        System.out.println("NavigationSnapshotTest passed");
    }
}
