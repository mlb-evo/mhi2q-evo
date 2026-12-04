package com.luka.carplay.core;
import java.net.ServerSocket;
import java.net.Socket;
import java.io.InputStream;
import java.io.DataOutputStream;

/** Real TCP: changes during reply wait and heartbeat wait must both wake IPC. */
public final class MapConnectionTest {
    private static String read(Socket s) throws Exception {
        StringBuffer line=new StringBuffer(); InputStream in=s.getInputStream();
        int b;
        while((b=in.read())!=-1 && b!='\n') line.append((char)b);
        if(b<0) throw new AssertionError("unexpected EOF");
        return line.toString();
    }
    private static void expect(Socket s,String suffix) throws Exception { expect(s,suffix,1); }
    /** Record: CPMAP6 token connected view menu cluster epoch steps. */
    private static void expect(Socket s,String suffix,int cluster) throws Exception {
        String line=read(s);
        String state=line.substring(0,line.lastIndexOf(' '));
        state=state.substring(0,state.lastIndexOf(' '));
        String map=state.substring(state.lastIndexOf(' ')+1);
        state=state.substring(0,state.lastIndexOf(' '));
        if(state.endsWith(" 0")) state=state.substring(0,state.length()-2);
        if(!line.startsWith("CPMAP6 ") || !state.endsWith(suffix) || !map.equals(String.valueOf(cluster)))
            throw new AssertionError(line+" expected "+suffix+" cluster="+cluster);
    }
    private static void reply(Socket s, int status) throws Exception {
        DataOutputStream out=new DataOutputStream(s.getOutputStream());
        out.write(status); out.writeLong(status=='V' || status=='M' ? 42 : 0); out.flush();
    }
    private static void video(MapConnection c,boolean active) throws Exception {
        long deadline=System.currentTimeMillis()+1000;
        while(c.isVideoActive()!=active && System.currentTimeMillis()<deadline) Thread.sleep(10);
        if(c.isVideoActive()!=active) throw new AssertionError("common video state");
    }
    public static void main(String[] args) throws Exception {
        ServerSocket server=new ServerSocket(19802);
        MapConnection connection=new MapConnection();
        connection.update(true,1,0,true);
        Socket client=server.accept(); client.setSoTimeout(1500);
        try {
            expect(client,"-1 1 0");
            // Change while the worker is blocked on the previous readiness reply.
            connection.update(true,1,1,true);
            client.setSoTimeout(180);
            reply(client,'A');
            expect(client,"-1 1 1");
            if(!connection.isServiceAlive()) throw new AssertionError("answered heartbeat not live");
            reply(client,'A');
            Thread.sleep(60); // Enter the unchanged-state heartbeat wait.
            connection.update(true,1,0,true);
            expect(client,"-1 1 0");
            reply(client,'A');
            Thread.sleep(60);
            connection.update(true,1,2,true);
            expect(client,"-1 1 2"); reply(client,'A');
            Thread.sleep(60);
            connection.update(false,1,0,true);
            expect(client,"-1 0 0");
            reply(client,'A');
            client.setSoTimeout(1000);
            connection.toggleServiceMenu(); // disconnected: ignored
            expect(client,"-1 0 0");
            // Reconnect generation and final View win over intermediate changes.
            connection.update(true,2,1,true);
            connection.update(true,2,0,true);
            reply(client,'A');
            expect(client,"-2 1 0");
            reply(client,'A');
            client.setSoTimeout(1000);
            expect(client,"-2 1 0"); // Unchanged heartbeat still refreshes the lease.
            connection.toggleServiceMenu();
            reply(client,'A');
            expect(client,"-2 1 0 1");
            connection.update(true,2,0,false); // VC stock-map selection wakes the IPC.
            reply(client,'A');
            expect(client,"-2 1 0 1",0);
            connection.update(true,2,0,true);
            reply(client,'A');
            expect(client,"-2 1 0 1");
            connection.update(true,3,0,true); // New phone session closes the menu.
            reply(client,'A');
            expect(client,"-3 1 0");
            connection.update(false,3,0,true);
            reply(client,'P');
            long deadline=System.currentTimeMillis()+1000;
            while(!connection.isPresentationActive() && System.currentTimeMillis()<deadline) Thread.sleep(10);
            if(!connection.isPresentationActive() || connection.isVideoActive())
                throw new AssertionError("pairing splash waited for video");
            expect(client,"-3 0 0");
            reply(client,'V');
            video(connection,true);
            expect(client,"-3 0 0"); // Native wireless status never feeds stock connection intent.
            reply(client,'A');
            video(connection,false);
            expect(client,"-3 0 0");
            reply(client,'M');
            video(connection,true);
            if(!connection.isMainActive()) throw new AssertionError("wireless main status");
            expect(client,"-3 0 0");
            reply(client,'O');
            video(connection,false);
            if(!connection.isMainActive() || connection.isPresentationActive())
                throw new AssertionError("main-only must not invent cluster presentation");
            expect(client,"-3 0 0");
            reply(client,'N');
            long mainDeadline=System.currentTimeMillis()+1000;
            while(!connection.isPresentationActive() && System.currentTimeMillis()<mainDeadline) Thread.sleep(10);
            if(!connection.isMainActive() || !connection.isPresentationActive() || connection.isVideoActive())
                throw new AssertionError("main plus cluster splash");
            // Establish a current lease, then queue both directions while a reply is held.
            connection.update(true,4,0,true);
            reply(client,'V');
            expect(client,"-4 1 0");
            reply(client,'V');
            video(connection,true);
            expect(client,"-4 1 0");
            if(!connection.zoom(-2) || !connection.zoom(3)) throw new AssertionError("zoom enqueue");
            reply(client,'V');
            String zoom=read(client);
            if(!zoom.endsWith(" 42 -2")) throw new AssertionError("zoom in: "+zoom);
            reply(client,'V');
            zoom=read(client);
            if(!zoom.endsWith(" 42 3")) throw new AssertionError("zoom out order: "+zoom);
            if(!connection.zoom(Integer.MIN_VALUE) || connection.zoom(1)) throw new AssertionError("bounded queue");
            reply(client,'V');
            zoom=read(client);
            if(!zoom.endsWith(" 42 -32")) throw new AssertionError("zoom bound: "+zoom);
            connection.zoom(5);
            connection.update(false,5,0,true); // Retire queued detents before another phone.
            if(connection.zoom(1)) throw new AssertionError("retired epoch accepts zoom");
            reply(client,'V');
            zoom=read(client);
            if(!zoom.endsWith(" 0 0")) throw new AssertionError("retired queue: "+zoom);
            reply(client,'A');
            video(connection,false);
            if(connection.zoom(1) || connection.zoom(0)) throw new AssertionError("idle zoom");
            client.shutdownOutput();
            long lostDeadline=System.currentTimeMillis()+1000;
            while(connection.isMainActive() && System.currentTimeMillis()<lostDeadline) Thread.sleep(10);
            video(connection,false);
            if(connection.isMainActive()) throw new AssertionError("lost IPC retained main owner");
            long aliveDeadline=System.currentTimeMillis()+3000;
            while(connection.isServiceAlive() && System.currentTimeMillis()<aliveDeadline) Thread.sleep(10);
            if(connection.isServiceAlive()) throw new AssertionError("lost IPC retained service liveness");
        } finally { client.close(); server.close(); }
        System.out.println("MapConnection: wake on change, pending reply, coalescing, disconnect and heartbeat passed");
    }
}
