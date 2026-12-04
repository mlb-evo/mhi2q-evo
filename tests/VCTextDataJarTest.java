package com.luka.carplay.rgd;

/** Loads VCTextData exactly as on the HU: as a resource of the built hook JAR.
 * A missing or unreadable vc-text.bin made every RGD bus frame throw
 * ExceptionInInitializerError (2026-11-07 HU capture). */
public final class VCTextDataJarTest {
    public static void main(String[] args) {
        VCTextData data = VCTextData.get();
        if (data.advances.length == 0 || data.properties.length == 0)
            throw new AssertionError("empty VC text tables");
        if (data.advance('A') <= 0 || !data.covered('A'))
            throw new AssertionError("Latin metrics missing");
        System.out.println("VCTextData: embedded vc-text.bin loads from the hook JAR");
    }
}
