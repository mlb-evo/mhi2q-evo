package com.luka.carplay.core;
public class ClusterViewProfileTest {
    private static void check(int mode,String layout,int expected) {
        if(ClusterViewProfile.select(mode,layout)!=expected) throw new AssertionError(layout);
    }
    public static void main(String[] args) {
        check(1,"x.LayoutMIB2HighB9",2); check(1,"x.LayoutMIB2HighQ7",2);
        check(1,"x.LayoutMIB2HighB9Sport",1); check(0,"x.LayoutMIB2HighB9",0);
        check(-1,"x.LayoutMIB2HighB9",-1); check(1,null,1); check(1,"x.Unknown",1);
        System.out.println("Classic video profile: layout and small/full selection passed");
    }
}
