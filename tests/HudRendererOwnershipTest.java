package com.luka.carplay.rgd;
import java.lang.reflect.*;
import java.io.ByteArrayOutputStream;
import java.net.Socket;
public final class HudRendererOwnershipTest {
    static void check(boolean ok,String m) {if(!ok) throw new AssertionError(m);}
    static void set(Object object,String name,Object value) throws Exception {Field f=RendererServer.class.getDeclaredField(name);f.setAccessible(true);f.set(object,value);}
    static Object get(Object object,String name) throws Exception {Field f=RendererServer.class.getDeclaredField(name);f.setAccessible(true);return f.get(object);}
    public static void main(String[] args) throws Exception {
        RendererServer server=new RendererServer(0);Socket owned=new Socket();
        set(server,"running",Boolean.TRUE);set(server,"sock",owned);set(server,"out",new ByteArrayOutputStream());
        set(server,"navigationToken",new Integer(0x01020303));
        NavigationSnapshot n=new NavigationSnapshot();n.fixEpoch=9;n.fixAt=9000;n.distanceAt=9100;n.valid=1;
        n.latitudeE7=569499905;n.longitudeE7=241002608;n.courseMdeg=330642;n.speedMmS=10000;
        check(server.sendNavigation(n,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90}),"enqueue");
        check(server.sendNavigation(n,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90}),"same snapshot");
        check(((Integer)get(server,"writeCount")).intValue()==1 && ((Integer)get(server,"navigationToken")).intValue()==0x01020304,"feedback replay must not churn native tokens");
        Method event=RendererServer.class.getDeclaredMethod("handleHudGeometryEvent",new Class[]{Socket.class,byte[].class});event.setAccessible(true);
        event.invoke(server,new Object[]{new Socket(),HudMapGeometryTest.packet()});
        check(server.hudGeometry(n,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90})==null,"old peer rejected");
        event.invoke(server,new Object[]{owned,HudMapGeometryTest.packet()});
        check(server.hudGeometry(n,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90})!=null,"current peer accepted");
        server.disconnectClient();
        check(server.hudGeometry(n,0x0102030405060708L,0x1112131415161718L,30,true,2,true,45,new int[]{-90})==null,"disconnect revokes");
        System.out.println("HudRendererOwnershipTest passed");
    }
}
