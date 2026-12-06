package com.luka.carplay.rgd;
import java.io.*;
import java.lang.reflect.*;
import java.net.Socket;
public final class GuidanceSceneTest {
    private static void check(boolean v,String message){if(!v)throw new AssertionError(message);}
    private static void set(Object o,String name,Object value)throws Exception {
        Field f=RendererServer.class.getDeclaredField(name);f.setAccessible(true);f.set(o,value);
    }
    private static int queued(RendererServer s)throws Exception {
        Field f=RendererServer.class.getDeclaredField("writeCount");f.setAccessible(true);return f.getInt(s);
    }
    static byte[] sceneFrame(String hex,int sequence) {
        int body=hex.length()/2;byte[] out=new byte[com.luka.carplay.bus.CarplayBus.GUIDANCE_SCENE_OFFSET+body];
        GuidanceScene.put32(out,com.luka.carplay.bus.CarplayBus.GUIDANCE_SEQUENCE_OFFSET,sequence);
        for(int i=0;i<body;i++)out[com.luka.carplay.bus.CarplayBus.GUIDANCE_SCENE_OFFSET+i]=(byte)Integer.parseInt(hex.substring(i*2,i*2+2),16);
        return out;
    }
    static boolean accept(GuidanceScene s,String hex,long now) {
        byte[] frame=sceneFrame(hex,1);return s.accept(frame,frame.length,now);
    }
    public static void main(String[] args)throws Exception {
        BufferedReader in=new BufferedReader(new InputStreamReader(new FileInputStream(args[0]),"US-ASCII"));
        String hex=in.readLine();in.close();GuidanceScene s=new GuidanceScene();
        check(accept(s,hex,1000L),"initial native scene with two owned lanes");
        int[] offsets={32,136,140,144,152,156,724,728,732,736,748};
        int[] invalid={-1,9,2,2,2,1,65536,256,32768,17,1};
        for(int i=0;i<offsets.length;i++){
            String value=Integer.toHexString(invalid[i]);while(value.length()<8)value="0"+value;
            String bad=hex.substring(0,offsets[i]*2)+value+hex.substring(offsets[i]*2+8);
            GuidanceScene rejected=new GuidanceScene();accept(rejected,bad,1000L);
            check(rejected.current(1L,2L,1000L)==null,"invalid lane/view word "+offsets[i]);
        }
        byte[] original=s.current(1L,2L,1000L);check(original!=null,"owner accepted");
        HudMapGeometry.Result hud=s.hud(1L,2L,1000L);
        check(hud!=null&&hud.exitHalf==-180&&hud.sidesHalf.length==1&&hud.sidesHalf[0]==180,"native HUD angles, no renderer");
        check(s.current(1L,3L,1000L)==null&&s.current(2L,2L,1000L)==null,"no owner crossover");
        check(!accept(s,hex,1000L),"unchanged scene is not a change");
        byte[] wrong=new byte[com.luka.carplay.bus.CarplayBus.GUIDANCE_ALIVE_BYTES];GuidanceScene.put32(wrong,0,2);
        GuidanceScene other=new GuidanceScene();accept(other,hex,1000L);other.alive(wrong,wrong.length,3000L);
        check(other.hud(1L,2L,4500L)==null,"alive for another scene sequence does not extend");
        byte[] alive=new byte[com.luka.carplay.bus.CarplayBus.GUIDANCE_ALIVE_BYTES];GuidanceScene.put32(alive,0,1);
        s.alive(alive,alive.length,3000L);
        check(s.current(1L,2L,3000L)==original,"alive preserves scene identity");
        check(s.hud(1L,2L,5000L)!=null,"manager live; no GPS lease involved");
        check(s.hud(1L,2L,6000L)==null,"manager liveness expires");
        check(s.current(1L,2L,2999L)==null,"backward clock does not extend lease");
        check(accept(s,"00",7000L)&&s.current(1L,2L,7000L)==null,"malformed scene withdraws");
        accept(s,hex,8000L);byte[] bytes=s.current(1L,2L,8000L);
        byte[] packets=GuidanceScene.packets(bytes,0x01020304);
        check(packets[0]==0x13&&packets[2]==1&&packets[3]==2&&packets[4]==3&&packets[5]==4,"independent BEGIN command/token vector");
        FileOutputStream out=new FileOutputStream(args[1]);out.write(packets);out.close();
        BufferedReader exitIn=new BufferedReader(new InputStreamReader(new FileInputStream(args[2]),"US-ASCII"));
        String exitHex=exitIn.readLine();exitIn.close();
        GuidanceScene exitScene=new GuidanceScene();accept(exitScene,exitHex,8000L);
        check(exitScene.current(1L,2L,8000L)!=null&&exitScene.hud(1L,2L,8000L)==null,"manager-resolved ExitView without invented HUD geometry");
        /* ExitView lane panel: the second lane (status at 808) is the only
         * recommended one; possible or recommended lanes only. */
        for(int status=0;status<=3;status++) {
            String value=Integer.toHexString(status);while(value.length()<8)value="0"+value;
            GuidanceScene candidate=new GuidanceScene();
            accept(candidate,exitHex.substring(0,1616)+value+exitHex.substring(1624),8000L);
            check((candidate.current(1L,2L,8000L)!=null)==(status==2),"ExitView lane status "+status);
        }
        /* Identifier fields: general at 236, reduced at 480, 244 bytes each. */
        check(exitHex.substring(472,496).equals("38302d303830332d31383131"),"general identifier 80-0803-1811");
        StringBuilder empty=new StringBuilder();for(int j=0;j<244;j++)empty.append("00");
        GuidanceScene missing=new GuidanceScene();
        accept(missing,exitHex.substring(0,472)+empty+exitHex.substring(960),8000L);
        check(missing.current(1L,2L,8000L)==null,"ExitView requires the general identifier");
        int[] idAt={236,480,249,723,239};String[] idBad={"78","67","41","41","61"};
        for(int j=0;j<idAt.length;j++) {
            GuidanceScene rejected=new GuidanceScene();
            accept(rejected,exitHex.substring(0,idAt[j]*2)+idBad[j]+exitHex.substring(idAt[j]*2+2),8000L);
            check(rejected.current(1L,2L,8000L)==null,"invalid identifier byte "+idAt[j]);
        }
        GuidanceScene section=new GuidanceScene();
        accept(section,exitHex.substring(0,496)+"2b30413031"+exitHex.substring(506),8000L);
        check(section.current(1L,2L,8000L)!=null,"additional-lane section accepted");
        GuidanceScene foreign=new GuidanceScene();
        accept(foreign,hex.substring(0,472)+"38"+hex.substring(474),8000L);
        check(foreign.current(1L,2L,8000L)==null,"identifier outside the exit view");
        for(int i=3;i<args.length;i++) {
            BufferedReader extra=new BufferedReader(new InputStreamReader(new FileInputStream(args[i]),"US-ASCII"));
            String extraHex=extra.readLine();extra.close();
            GuidanceScene resolved=new GuidanceScene();accept(resolved,extraHex,8000L);
            HudMapGeometry.Result result=resolved.hud(1L,2L,8000L);
            check(result!=null&&result.exitHalf==(i==4?-180:i==6?90:-90)&&result.sidesHalf.length==1&&result.sidesHalf[0]==0,
                "phone-owned continuation and same HUD maneuver "+args[i]);
        }
        RendererServer renderer=new RendererServer(0);
        set(renderer,"running",Boolean.TRUE);set(renderer,"sock",new Socket());set(renderer,"out",new ByteArrayOutputStream());
        check(renderer.sendScene(bytes)&&renderer.sendScene(bytes)&&queued(renderer)==1,"one atomic deduplicated write");
        check(renderer.sendClear()&&renderer.sendScene(bytes)&&queued(renderer)==2,"CLEAR forces scene replay");
        renderer.disconnectClient();
        check(s.hud(1L,2L,8001L)!=null,"renderer death cannot revoke manager HUD data");
        System.out.println("GuidanceSceneTest: owner/liveness, HUD independence, atomic queue/replay passed");
    }
}
