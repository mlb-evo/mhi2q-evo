#!/usr/bin/env python3
"""Recheck SDIS static anchors in locally extracted P5092 firmware.

No network access, target execution or deployment. The input directory is the
image-relative `files` directory produced by inspect_audi_connect_image.py.
Hashes and instruction checks establish selected anchors, not interoperability.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import zipfile

from inspect_p5092_wireless_path import SavedELF


LIBRARIES = {
    "component_protection": (
        "eso/lib/libsdiscomp.so",
        "3f3dc54cf1c0250ba7e719149f67b7d6b48fb0c7304b8e4721d29682fdc52af9",
    ),
    "config_provider": (
        "eso/lib/libsdisconfigprovider.so",
        "668a14f09ce7106bcaf3fce60e4c5f027e656963ef74a74c52e61d1fa928a038",
    ),
    "sdis_plugin": (
        "eso/bin/apps/librdiserver_sdis_plugin.so",
        "c54e46e37e6f3883b44d3034a62968dfe1c3338ca0382d910e6e250e431cdf50",
    ),
    "ssl_transport": (
        "eso/lib/transports/libssl_transport.so",
        "5ac7d01239f01343d612d56c050a76de0034e5ed195d78a4987bc4f52df94122",
    ),
}
INSTRUCTIONS = {
    "component_protection": {
        0xDF88: (0xEBFFE2EE, "compare returned passwords"),
        0xDF8C: (0xE2507000, "compare result with zero"),
        0xDF90: (0x1A00002B, "unequal goes to failure path"),
        0xDFEC: (0xEBFFE287, "notify authentication success"),
        0xE948: (0xEBFFDFA6, "generateChallenge call"),
        0xEB0C: (0xEBFFDF83, "callFecAuthString call"),
    },
    "ssl_transport": {
        0x9278: (0xE3A01001, "client verify mode 1"),
        0x9280: (0xEBFFEAFF, "client SSL_set_verify call"),
        0x94F0: (0xE3A01007, "server verify mode 7"),
        0x94F8: (0xEBFFEA61, "server SSL_set_verify call"),
        0x8BAC: (0xE24A2009, "verify callback subtracts X509 error 9"),
        0x8BB0: (0xE3520001, "compare unsigned error delta with 1"),
        0x8BB4: (0x9A00000C, "errors 9 and 10 enter exception path"),
        0x8BF8: (0xE3A01000, "clear X509 verification error"),
        0x8BFC: (0xEBFFEB4A, "X509_STORE_CTX_set_error call"),
        0x8C04: (0xE3A06001, "accept date exception"),
        0x8BE0: (0xE1A00006, "return preserved or overridden preverify result"),
    },
}
REQUIRED_STRINGS = {
    "component_protection": [
        "asi.fec.ComponentProtection",
        "asi.connectivity.networking.SdisAuthentication",
        "asi.sdisComponentProtection.SdisComponentProtection",
    ],
    "config_provider": ["asi.sdisConfigProvider.SdisConfigProvider"],
    "sdis_plugin": ["rdi2hmi", "asi.sdis.version.SDISVersion", "RDI_VERSION=122"],
    "ssl_transport": ["SSL_set_verify", "SSL_accept", "SSL_connect"],
}
JAVA_ANCHORS = [
    "de/esolutions/fw/comm/asi/hmisync/audio/ASIHMISyncAudio$RequestIDs.class",
    "de/esolutions/fw/comm/asi/hmisync/media/ASIHMISyncMedia$RequestIDs.class",
    "de/esolutions/fw/comm/asi/hmisync/instance/ASIHMISyncInstanceC.class",
    "de/esolutions/fw/comm/asi/hmisync/mastercontrol/ASIHMISyncMasterControl$Consts.class",
]


def inspect(folder, java_jar=None):
    verified = {}
    for name, (relative, digest) in LIBRARIES.items():
        elf = SavedELF(folder / relative, digest)
        for address, (word, label) in INSTRUCTIONS.get(name, {}).items():
            if elf.word(address) != word:
                raise ValueError("Instruction mismatch at %#x: %s" % (address, label))
        for value in REQUIRED_STRINGS[name]:
            if not re.search(re.escape(value.encode("ascii")) + rb"[\x00\n]", elf.raw):
                raise ValueError("Missing anchor string: " + value)
        verified[name] = {
            "sha256": elf.sha256,
            "instruction_count": len(INSTRUCTIONS.get(name, {})),
            "strings": REQUIRED_STRINGS[name],
        }
    report = {"elf_executed": False, "network_access": False,
              "runtime_interoperability_verified": False, "libraries": verified}
    if java_jar:
        with zipfile.ZipFile(java_jar) as jar:
            for name in JAVA_ANCHORS:
                if name not in jar.namelist():
                    raise ValueError("Missing Java class: " + name)
            # Presence checks only; method IDs are independently inspected with javap.
            names = [name for name in jar.namelist()
                     if name.startswith("de/esolutions/fw/comm/asi/hmisync/")
                     and name.endswith(".class")]
        report["java"] = {"sha256": hashlib.sha256(java_jar.read_bytes()).hexdigest(),
                          "hmisync_class_count": len(names),
                          "verified_class_presence": JAVA_ANCHORS}
    return report


def inspect_admission(path):
    elf = SavedELF(path, "c99c05531fb122146d0066b71864fa1775be27e5ef19700183ec4bc1f0e31126")
    anchors = {
        0x160E44: 0xE3520011,  # MAC string length is 17
        0x161094: 0xEBFFF029,  # PF process wrapper
        0x1612BC: 0xEBFEBAD1,  # append authenticated MAC
        0x1612C4: 0xE3530002,  # list capacity policy
        0x1612C8: 0x9A00002F,  # skip eviction for <=2
        0x161394: 0xEBFFF2CD,  # regenerate dnsmasq SDIS config
        0x1613A4: 0xEBFF140D,  # persist updated model
        0x121B8C: 0xE2800F7D,  # restore targets authenticated list at model +0x1f4
        0x121B98: 0xEBFFB6DB,  # clear list before restoring SDISDevices
        0x122BF4: 0xEBFFB483,  # append restored MAC string
        0x1261D0: 0xEBFFA42D,  # Dictionary.add SDISDevices array
        0x1263FC: 0xEBFFF499,  # build full persistence object
        0x1264F0: 0xE12FFF33,  # virtual serialization of full object
        0x126550: 0xEB014E9D,  # enqueue persistence write, not a named JSON file
        0x15DFF8: 0x1A000002,  # force parameter selects restart branch
        0x15E004: 0x0A00006F,  # empty list without force skips restart
        0x15E108: 0xEBFFFC0C,  # invoke restart_dnsmasq through process wrapper
    }
    for address, expected in anchors.items():
        if elf.word(address) != expected:
            raise ValueError("SDIS admission instruction mismatch at %#x" % address)
    # Resolve PC-relative string operands in the already-known MAC branch.
    got_base = 0x160DE8 + 8 + elf.word(0x161580)
    expected_strings = {
        0x1615B4: "-tsdis", 0x1615B8: "-Tadd",
        0x1615BC: "10.173.189.101", 0x1615C4: "/armle/sbin/pfctl",
        0x1615E8: "10.173.189.100",
    }
    for literal, expected in expected_strings.items():
        if elf.string((got_base + elf.word(literal)) & 0xFFFFFFFF) != expected:
            raise ValueError("SDIS admission operand mismatch")
    persistence_strings = {0x121734: "SDISDevices", 0x121788: "MAC",
                           0x1263D0: "SDISDevices", 0x126378: "MAC",
                           0x15E45C: "/eso/telephone/restart_dnsmasq.sh", 0x15E464: "/bin/sh"}
    for literal, expected in persistence_strings.items():
        if elf.string((got_base + elf.word(literal)) & 0xFFFFFFFF) != expected:
            raise ValueError("SDIS persistence/restart operand mismatch")
    return {"sha256": elf.sha256, "handler_va": "0x160dd4",
            "instruction_count": len(anchors), "pf_operands": list(expected_strings.values()),
            "list_capacity": 2, "executed": False,
            "persistence_fragment": {"SDISDevices": [{"MAC": "normalized string"}]},
            "persistence_storage": "serialized full model via persistence service; no file path established",
            "dhcp_restart_script": "/eso/telephone/restart_dnsmasq.sh"}


def inspect_system(system):
    production = system / "etc/eso/production"
    # Firmware configuration permits full-line hash comments; retain all other bytes.
    text = (production / "framework.json").read_text()
    config = json.loads(re.sub(r"(?m)^\s*#.*$", "", text))
    services = []
    for proc in config["procs"]:
        transports = proc.get("transport", {})
        comm = transports.get("comm", {}).get("sdis", {})
        if comm:
            services.append({"process": proc["name"], "transport": comm})
        if "rdi2hmi" in transports:
            services.append({"process": proc["name"],
                             "rdi2hmi": transports["rdi2hmi"]})
    pf = (system / "etc/pf.mlan0.conf").read_text()
    begin = pf.index("### SDIS-related rules")
    end = pf.find("###", begin + len("### SDIS-related rules"))
    rules = pf[begin:end if end >= 0 else len(pf)]
    return {"comm_transport": config["nodes"]["mmx"]["transport"]["comm"]["sdis"],
            "services": services, "sdis_firewall_rules": rules}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", type=Path)
    parser.add_argument("--system", type=Path, help="Saved MU1329-system directory")
    parser.add_argument("--java-jar", type=Path, help="Locally reconstructed P5092 JAR")
    parser.add_argument("--connection-manager", type=Path, help="Saved P5092 connectionmanager binary")
    args = parser.parse_args()
    report = inspect(args.files, args.java_jar)
    if args.system:
        report["configuration"] = inspect_system(args.system)
    if args.connection_manager:
        report["admission"] = inspect_admission(args.connection_manager)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
