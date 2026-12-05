package com.luka.carplay.rgd;
import java.lang.reflect.*;
import java.io.*;
import com.luka.carplay.bus.CarplayBus;
import de.audi.atip.interapp.combi.bap.navi.CombiBAPServiceNavi;
import de.audi.atip.interapp.combi.bap.navi.data.CombiBAPNaviManeuverDescriptor;

/** Actual BAP descriptor construction; the service boundary collects fields.
 * The route worker's update callback is controlled to inspect HUD-only dirtiness. */
public final class HudBapGeometryTest {
    static CombiBAPNaviManeuverDescriptor sent;
    static int sends;
    static Method publish;
    static void check(boolean ok,String message) {if(!ok) throw new AssertionError(message);}
    static void set(Object object,String name,Object value) throws Exception {
        Field f=BAPBridge.class.getDeclaredField(name);f.setAccessible(true);f.set(object,value);
    }
    static final class Bridge extends BAPBridge {
        int dirty;
        boolean fail;
        public boolean update(RouteGuidance.State s) {
            dirty=s.dirtyMask;
            try {publish.invoke(this,new Object[]{s,ManeuverPresentation.resolve(s,true)});}
            catch(Exception e) {throw new RuntimeException(e);}
            return !fail;
        }
    }
    static void parse(RouteGuidance rg,String text) throws Exception {
        Method method=RouteGuidance.class.getDeclaredMethod("parse",new Class[]{CarplayBus.Data.class});
        method.setAccessible(true);byte[] bytes=text.getBytes("UTF-8");
        method.invoke(rg,new Object[]{CarplayBus.parseText(bytes,bytes.length)});
    }
    static void missingAnglePresentation() throws Exception {
        RouteGuidance rg=new RouteGuidance();
        Field field=RouteGuidance.class.getDeclaredField("state");field.setAccessible(true);
        RouteGuidance.State s=(RouteGuidance.State)field.get(rg);
        parse(rg,"route_state:n:1\nmaneuver_list:s:0\nm0_full:n:1\nm0_ver:n:2\nm0_type:n:2\nm0_exit_angle:n:68\n");
        check(s.mTurnAnglePresent[0] && s.mExitAngle[0]==68,"explicit angle not received");
        parse(rg,"m0_full:n:1\nm0_ver:n:2\nm0_type:n:2\n");
        check(!s.mTurnAnglePresent[0] && s.mTurnAngle[0]==-1 && s.mExitAngle[0]==1000,"full omission retained explicit angle");
        ManeuverPresentation p=ManeuverPresentation.resolve(s,true);
        check(p.main==ManeuverMapper.TURN && p.direction==ManeuverMapper.DIR_RIGHT,"missing angle lost right turn fallback");
        RendererMapper.Mapping missing=RendererMapper.map(p.main,p.direction,s.mDrivingSide[0],s.mType[0],
            s.mTurnAngle[0],s.mTurnAnglePresent[0],s.mJunctionAngles[0]);
        RendererMapper.Mapping previous=RendererMapper.map(p.main,p.direction,s.mDrivingSide[0],s.mType[0],
            1000,true,s.mJunctionAngles[0]);
        check(missing.icon==previous.icon && missing.direction==previous.direction && missing.exitAngle==previous.exitAngle,
            "wire absence changed renderer fallback geometry");
        byte[] evidence=NavigationSnapshot.encode(1,1,2,30,true,missing.icon,s.mTurnAnglePresent[0],
            s.mExitAngle[0],s.mJunctionAngles[0],s.navigation);
        check((evidence[NavigationSnapshot.HEADER_BYTES+NavigationSnapshot.FLAGS]&NavigationSnapshot.HAS_EXIT)==0,
            "presentation fallback leaked into map evidence");
        parse(rg,"m0_full:n:1\nm0_ver:n:2\nm0_type:n:1\n");
        p=ManeuverPresentation.resolve(s,true);
        check(p.main==ManeuverMapper.TURN && p.direction==ManeuverMapper.DIR_LEFT,"missing angle lost left turn fallback");
        parse(rg,"m0_full:n:1\nm0_ver:n:2\nm0_type:n:2\nm0_exit_angle:n:0\n");
        check(s.mTurnAnglePresent[0] && s.mExitAngle[0]==0,"explicit zero lost presence");
        parse(rg,"m0_full:n:1\nm0_ver:n:2\nm0_type:n:2\nm0_exit_angle:n:1000\n");
        check(s.mTurnAnglePresent[0] && s.mExitAngle[0]==1000,"explicit sentinel lost presence");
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
    static String managerHex(String path,int exit,int side) throws Exception {
        BufferedReader in=new BufferedReader(new InputStreamReader(new FileInputStream(path),"US-ASCII"));
        String hex=in.readLine();in.close();byte[] bytes=new byte[hex.length()/2];
        for(int i=0;i<bytes.length;i++)bytes[i]=(byte)Integer.parseInt(hex.substring(i*2,i*2+2),16);
        GuidanceScene.put32(bytes,GuidanceScene.ROUTE+4,7);
        GuidanceScene.put32(bytes,GuidanceScene.MANEUVER+4,8);
        GuidanceScene.put32(bytes,GuidanceScene.HUD_EXIT,exit);
        GuidanceScene.put32(bytes,GuidanceScene.HUD_SIDES,side);
        StringBuffer out=new StringBuffer();
        for(int i=0;i<bytes.length;i++){int v=bytes[i]&255;if(v<16)out.append('0');out.append(Integer.toHexString(v));}
        return out.toString();
    }
    public static void main(String[] args) throws Exception {
        missingAnglePresentation();
        publish=BAPBridge.class.getDeclaredMethod("sendManeuvers",new Class[]{RouteGuidance.State.class,ManeuverPresentation.class});
        publish.setAccessible(true);
        Bridge bridge=new Bridge();String scene=managerHex(args[0],132,-132);
        CombiBAPServiceNavi service=(CombiBAPServiceNavi)Proxy.newProxyInstance(HudBapGeometryTest.class.getClassLoader(),
            new Class[]{CombiBAPServiceNavi.class},new InvocationHandler() {
                public Object invoke(Object proxy,Method method,Object[] values) {
                    if(method.getName().equals("updateManeuverDescriptor")) {
                        sent=((CombiBAPNaviManeuverDescriptor[])values[0])[0];sends++;
                    }
                    return null;
                }
            });
        set(bridge,"appConnectorNavi",service);set(bridge,"rendererClient",null);
        set(bridge,"initialized",Boolean.TRUE);set(bridge,"bapSessionStarted",Boolean.TRUE);
        set(bridge,"lastCrIcon",new Integer(2));
        RouteGuidance.State s=new RouteGuidance.State();s.routeGeneration=7;s.routeState=1;
        s.maneuverOrder=new int[]{0};s.maneuverCount=1;s.mVer[0]=8;
        s.mType[0]=ManeuverMapper.MT_RIGHT_TURN_AT_END;s.mJunctionType[0]=0;s.mDrivingSide[0]=0;
        s.mTurnAngle[0]=s.mExitAngle[0]=68;s.mTurnAnglePresent[0]=true;s.mJunctionAngles[0]=new int[]{-68};
        s.mZLevel[0]=2;s.distManeuverM=30;
        publish.invoke(bridge,new Object[]{s,ManeuverPresentation.resolve(s,true)});
        check(sent.mainElement==13 && sent.direction==192 && sent.sideStreets.length==1 && (sent.sideStreets[0]&255)==64,"phone BAP vector");
        accept(s.managerScene,scene,System.currentTimeMillis());
        bridge.refreshHudGeometry(s);
        check(sent.mainElement==13 && sent.direction==224 && (sent.sideStreets[0]&255)==32,"manager refinement via stock mapper without renderer");
        check(sent.zLevelGuidance==2 && s.mTurnAngle[0]==68 && s.mJunctionAngles[0][0]==-68 && s.distManeuverM==30,"raw phone state unchanged");
        check(bridge.dirty==RouteGuidance.State.DIRTY_HUD_GEOMETRY,"HUD update must not send a new renderer maneuver");
        int previous=sends;bridge.refreshHudGeometry(s);check(sends==previous,"same BAP geometry is not republished");
        s.managerScene.reset();bridge.refreshHudGeometry(s);
        check(sends==previous+1 && sent.direction==192 && (sent.sideStreets[0]&255)==64,"manager withdrawal restores CarPlay without another delta");
        accept(s.managerScene,scene,System.currentTimeMillis());bridge.fail=true;
        check(bridge.refreshHudGeometry(s)==100L && (s.dirtyMask & RouteGuidance.State.DIRTY_HUD_GEOMETRY)!=0,"failed publication remains pending");
        previous=sends;bridge.fail=false;bridge.refreshHudGeometry(s);
        check(sends==previous+1 && s.dirtyMask==0,"retry completes unchanged descriptor transaction");
        s.managerScene.reset();bridge.refreshHudGeometry(s);
        String same=managerHex(args[0],136,-136);
        accept(s.managerScene,same,System.currentTimeMillis());bridge.refreshHudGeometry(s);
        check(bridge.dirty==RouteGuidance.State.DIRTY_NAVIGATION,"same BAP still adopts graphics scene liveness");
        s.managerScene.reset();bridge.refreshHudGeometry(s);
        check(bridge.dirty==RouteGuidance.State.DIRTY_NAVIGATION,"same BAP still withdraws stale graphics scene");
        if(args.length>1) {
            RouteGuidance.State photo=new RouteGuidance.State();photo.routeGeneration=7;photo.routeState=1;
            photo.maneuverOrder=new int[]{0};photo.maneuverCount=1;photo.mVer[0]=8;
            photo.mType[0]=ManeuverMapper.MT_LEFT_TURN;photo.mJunctionType[0]=0;
            photo.mTurnAngle[0]=photo.mExitAngle[0]=-90;photo.mTurnAnglePresent[0]=true;
            photo.mJunctionAngles[0]=new int[0];
            publish.invoke(bridge,new Object[]{photo,ManeuverPresentation.resolve(photo,true)});
            check(sent.direction==64&&sent.sideStreets.length==0,"photo raw left turn");
            accept(photo.managerScene,managerHex(args[1],-180,0),System.currentTimeMillis());
            bridge.refreshHudGeometry(photo);
            check(sent.mainElement==13&&sent.direction==64&&sent.sideStreets.length==1&&
                (sent.sideStreets[0]&255)==0,"manager retains left turn and adds straight continuation to HUD");
            check(photo.mJunctionAngles[0].length==0&&photo.mExitAngle[0]==-90,"phone inputs are unchanged");
            photo.managerScene.reset();bridge.refreshHudGeometry(photo);
            check(sent.direction==64&&sent.sideStreets.length==0,"manager withdrawal clears the phone-derived continuation");
        }
        System.out.println("HudBapGeometryTest passed");
    }
}
