#!/usr/bin/env python3
"""Package a built Apple Silicon AU as a ZIP and an unsigned macOS installer.

Run on macOS after building PetitOrgueAU. Publish corresponding source and
dependency sources alongside these binaries; this script does not publish.
"""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def output(*args):
    return subprocess.check_output([str(arg) for arg in args], text=True).strip()


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    bundle, destination = args.bundle.resolve(), args.output.resolve()
    info = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
    version = info['CFBundleShortVersionString']
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        raise RuntimeError('Expected a three-part release version')
    run('/usr/bin/codesign', '--verify', '--deep', '--strict', bundle)
    binary = bundle / 'Contents/MacOS/PetitOrgue'
    libraries = sorted((bundle / 'Contents/Frameworks').glob('*.dylib'))
    minimum_versions = []
    for executable in [binary, *libraries]:
        if output('/usr/bin/lipo', '-archs', executable) != 'arm64':
            raise RuntimeError(f'Expected an arm64-only binary: {executable}')
        build = output('/usr/bin/xcrun', 'vtool', '-show-build', executable)
        match = re.search(r'\bminos\s+([\d.]+)', build)
        if not match:
            raise RuntimeError(f'Missing deployment version: {executable}')
        minimum_versions.append(match[1])
        for line in output('/usr/bin/otool', '-L', executable).splitlines()[1:]:
            link = line.strip().split(' (', 1)[0]
            if link.startswith(('/System/Library/', '/usr/lib/')):
                continue
            if not link.startswith('@loader_path/'):
                raise RuntimeError(f'External runtime dependency: {link}')
            resolved = (executable.parent / link.removeprefix('@loader_path/')).resolve()
            if not resolved.is_relative_to(bundle) or not resolved.is_file():
                raise RuntimeError(f'Unresolved bundled dependency: {link}')
    minimum = max(minimum_versions, key=lambda value: tuple(map(int, value.split('.'))))
    destination.mkdir(parents=True, exist_ok=True)
    stem = f'PetitOrgue-{version}-macOS-arm64'
    archive, installer = destination / f'{stem}.zip', destination / f'{stem}.pkg'
    metadata = destination / f'PetitOrgue-{version}-build.json'
    if any(path.exists() for path in [archive, installer, metadata]):
        raise RuntimeError('Use a fresh output folder; existing artifacts are not replaced')
    instructions = f'''Petit Orgue {version} — preview

Requires Apple Silicon (arm64) and macOS {minimum} or later. AUv2 stereo instrument.
The component is ad-hoc signed. The installer is unsigned. Neither is notarized.
macOS may block downloaded software; approve it only if you trust this release.

Quit Logic and other audio hosts before installing. Choose ONE installation method:

ZIP: copy PetitOrgue.component into ~/Library/Audio/Plug-Ins/Components/.
Create that folder if necessary, then reopen Logic.

PKG: run the installer for an all-users installation into
/Library/Audio/Plug-Ins/Components/. Administrator authorization is required.
If you already installed a user copy, remove that copy before using the PKG;
keep only one PetitOrgue.component installed to avoid duplicate registrations.

In Logic: AU Instruments → Petit Orgue → Petit Orgue → Stereo.
Select a GrandOrgue .organ file, click Load, then play from the MIDI track.
Settings contains channel/CC11 routing, expression, panel selection and About.
No organ sample sets are included. Keep sample folders beside their .organ file.

GPL-3.0-or-later. GrandOrgue and third-party notices are inside the component.
The release includes a corresponding-source archive with dependency sources.
Source and release notes: https://github.com/perkelekbder/PetitOrgue/releases/tag/v{version}
Issues: https://github.com/perkelekbder/PetitOrgue/issues

Uninstall by removing the component from the location you chose, with hosts closed.
This does not remove your organs or Logic projects.
'''
    with tempfile.TemporaryDirectory(prefix='petitorgue-distribution-') as temporary:
        work = Path(temporary)
        portable = work / stem
        portable.mkdir()
        shutil.copytree(bundle, portable / 'PetitOrgue.component', symlinks=True)
        (portable / 'INSTALL.txt').write_text(instructions)
        shutil.copy2(ROOT / 'LICENSE', portable / 'LICENSE')
        run('/usr/bin/ditto', '-c', '-k', '--sequesterRsrc', '--keepParent', portable, archive)

        payload = work / 'payload'
        payload.mkdir()
        shutil.copytree(bundle, payload / 'PetitOrgue.component', symlinks=True)
        components = work / 'components.plist'
        run('/usr/bin/pkgbuild', '--analyze', '--root', payload, components)
        entries = plistlib.loads(components.read_bytes())
        for entry in entries:
            entry.update(BundleIsRelocatable=False, BundleIsVersionChecked=True,
                         BundleHasStrictIdentifier=True, BundleOverwriteAction='upgrade')
        components.write_bytes(plistlib.dumps(entries))
        package_id = 'org.petitorgue.au.pkg'
        component_package = work / 'PetitOrgue-component.pkg'
        run('/usr/bin/pkgbuild', '--root', payload, '--component-plist', components,
            '--identifier', package_id, '--version', version,
            '--install-location', '/Library/Audio/Plug-Ins/Components', component_package)
        resources = work / 'resources'
        resources.mkdir()
        (resources / 'ReadMe.txt').write_text(instructions)
        shutil.copy2(ROOT / 'LICENSE', resources / 'License.txt')
        distribution = work / 'Distribution.xml'
        distribution.write_text(f'''<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
  <title>Petit Orgue {escape(version)} Preview</title>
  <options customize="never" require-scripts="false" hostArchitectures="arm64"/>
  <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
  <allowed-os-versions><os-version min="{escape(minimum)}"/></allowed-os-versions>
  <readme file="ReadMe.txt" mime-type="text/plain"/>
  <license file="License.txt" mime-type="text/plain"/>
  <choices-outline><line choice="au"/></choices-outline>
  <choice id="au" title="Petit Orgue Audio Unit"><pkg-ref id="{package_id}"/></choice>
  <pkg-ref id="{package_id}" version="{escape(version)}" onConclusion="none">PetitOrgue-component.pkg</pkg-ref>
</installer-gui-script>
''')
        run('/usr/bin/productbuild', '--distribution', distribution, '--resources', resources,
            '--package-path', work, installer)
    metadata.write_text(json.dumps({
        'version': version, 'architecture': 'arm64', 'minimum_macos': minimum,
        'commit': output('git', '-C', ROOT, 'rev-parse', 'HEAD'),
        'working_tree_dirty': bool(output('git', '-C', ROOT, 'status', '--porcelain')),
        'component_signing': 'ad-hoc', 'installer_signing': 'unsigned', 'notarized': False,
        'binary_sha256': sha256(binary),
        'dependencies': json.loads((bundle / 'Contents/Resources/BundledDependencies.json').read_text()),
        'artifacts': {path.name: sha256(path) for path in [archive, installer]},
    }, indent=2) + '\n')
    print(f'Created {archive.name} and {installer.name}; minimum macOS {minimum}')


if __name__ == '__main__':
    main()
