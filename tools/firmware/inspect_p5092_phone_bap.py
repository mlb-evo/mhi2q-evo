#!/usr/bin/env python3
"""Read-only javap inventory of the pinned P5092 stock phone/BAP path (Docker)."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import zipfile

SHA256 = '2a275c1c7f089eec21183a783792f408ef251bdaf94f56c48ed0be3b12ca5cf8'
GROUPS = {
    'de.audi.app.combi.bap.app.phone.': [
        'CombiModulePhone', 'AppConnectorPhone', 'BAPIndicationHandlerPhone',
        'list.ListManagerPhone', 'list.CombinedNumbersListHandler',
        'list.CombinedNumbersListAdapterBAP', 'list.CombinedNumbersListAdapterFastList'],
    'de.audi.app.phone.core.bap.': [
        'AbstractTel1EnqueuedBAPPropertyHandler',
        'telephone.BAPPropertyTelCombinedNumbers', 'telephone.BAPPropertyTelMobileServiceSupport',
        'telephone.BAPPropertyTelFSGSetup', 'telephone.BAPPropertyTelFSGOperationState',
        'telephone.TelBAPManagerTel1', 'telephone.TelBAPMethodDialNumberHandler',
        'telephone.TelBAPMethodDialNumberFromAdbEntryHandler'],
    'de.audi.app.phone.core.': [
        'dsi.TelDSIMobileEquipmentAccessImpl', 'callstacks.TelCallStacksUtils',
        'callstacks.TelCallStacksUtils$1'],
    'de.audi.atip.interapp.combi.bap.phone.': [
        'CombiBAPServicePhone', 'CombiBAPServicePhoneListener', 'data.CombiBAPCallStackEntry'],
    'de.vw.mib.bap.generated.telephone.serializer.': [
        'CombinedNumbers_Data', 'CombinedNumbers_GetArray', 'CombinedNumbers_StatusArray',
        'CombinedNumbers_ChangedArray', 'DialNumber_StartResult', 'MobileServiceSupport_Status'],
    'de.audi.app.bap.fw.arrays.': ['AbstractManagedListHandler', 'AbstractListAdapterBAP'],
    'de.vw.mib.bap.datatypes.': ['BAPString'],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('jar', type=Path)
    args = parser.parse_args()
    jar = args.jar.resolve(strict=True)
    digest = hashlib.sha256(jar.read_bytes()).hexdigest()
    if digest != SHA256:
        parser.error('Unsupported firmware JAR SHA-256: ' + digest)
    classes = [prefix + name for prefix, names in GROUPS.items() for name in names]
    with zipfile.ZipFile(jar) as archive:
        for name in classes:
            archive.getinfo(name.replace('.', '/') + '.class')
    print('P5092 stock BAP bytecode; SHA-256=' + digest, flush=True)
    subprocess.run([
        'docker', 'run', '--rm', '--network', 'none',
        '--mount', 'type=bind,source=' + str(jar) + ',target=/stock.jar,readonly',
        'eclipse-temurin:8-jdk-jammy', 'javap', '-classpath', '/stock.jar',
        '-p', '-c', '-constants', *classes,
    ], check=True)


if __name__ == '__main__':
    main()
