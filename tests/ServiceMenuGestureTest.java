package com.luka.carplay.core;
public final class ServiceMenuGestureTest {
    private static void expect(int actual,int wanted) {
        if (actual != wanted) throw new AssertionError("gesture="+actual+" wanted="+wanted);
    }
    public static void main(String[] args) {
        ServiceMenuGesture g=new ServiceMenuGesture();
        expect(g.update(false,true,10),0);
        expect(g.update(true,true,100),0);
        expect(g.update(false,true,2099),1);
        expect(g.update(true,true,3000),0);
        expect(g.update(true,true,4000),0); // hardware repeat
        expect(g.update(false,true,5000),2);
        expect(g.update(false,true,5001),0); // duplicate release
        g.update(true,true,6000);
        expect(g.update(false,false,9000),0); // tab changed/disconnected
        expect(g.update(false,true,9001),0);
        g.update(true,true,10000); g.reset();
        expect(g.update(false,true,13000),0);
        g.update(true,true,14000);
        expect(g.update(false,true,13000),0); // clock moved backwards
        g.update(true,true,15000);
        expect(g.update(false,true,50000),0); // stale press
        System.out.println("Service menu: short/hold threshold, repeats, release and reset passed");
    }
}
