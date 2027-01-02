#!/usr/bin/env python3
"""Assemble and verify a complete local preview release; never install or publish."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import xml.etree.ElementTree as ET

from build_provenance import ROOT, digest, git, inventory, snapshot_hash
from macos_compatibility import inspect_bundle, require_compatible, version_tuple


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def validate_inputs(bundle, allow_dirty):
    dirty = bool(git('status', '--porcelain', '--untracked-files=all'))
    require(allow_dirty or not dirty, 'Commit product changes first, or use --allow-dirty for local QA only')
    # Even local QA must not silently omit new production files from the snapshot.
    require(not git('ls-files', '--others', '--exclude-standard').strip(),
            'Untracked files present; track intended product sources before building')
    resources = bundle / 'Contents/Resources'
    source = json.loads((resources / 'BuildSource.json').read_text())
    files = inventory()
    require(source.get('format_version') == 1 and source.get('files') == files and
            source.get('source_sha256') == snapshot_hash(files),
            'AU source snapshot differs from this checkout; rebuild the component')
    config = source['configuration']
    require(config['CMAKE_BUILD_TYPE'] == 'Release', 'Release assembly requires a Release build')
    for key in ['PETITORGUE_SANITIZE', 'PETITORGUE_THREAD_SANITIZE']:
        require(config.get(key, '').upper() in ('', 'OFF', 'FALSE', '0', 'NO'), 'Sanitized builds are not release inputs')
    run('/usr/bin/codesign', '--verify', '--deep', '--strict', bundle)
    compatibility = inspect_bundle(bundle)
    require_compatible(compatibility)
    require(compatibility['architectures'] == ['arm64'], 'Release assembly requires arm64')
    pinned = json.loads((ROOT / 'au/dependencies.json').read_text())
    require(json.loads((resources / 'DependencySources.json').read_text()) == pinned,
            'Bundle dependency sources differ from pinned recipes; use an isolated build')
    receipt = json.loads((resources / 'DependencyBuild.json').read_text())
    require(receipt.get('format_version') == 1 and receipt.get('complete') and
            receipt.get('manifest_sha256') == digest(ROOT / 'au/dependencies.json'),
            'Incomplete or stale dependency build receipt')
    require(receipt['architecture'] == 'arm64' and receipt['deployment_target'] == pinned['deployment_target'] and
            receipt['cpu_baseline'] == pinned['cpu_baseline'], 'Dependency build settings differ from recipes')
    expected = {dep['name']: dep for dep in pinned['dependencies']}
    require(set(receipt['dependencies']) == set(expected), 'Incomplete dependency source set')
    origins = {}
    for name, dep in expected.items():
        record = receipt['dependencies'][name]
        require(record['version'] == dep['version'] and record['archive_sha256'] == dep['sha256'] and
                record['patches'] == dep.get('patches', []), 'Dependency provenance mismatch: ' + name)
        for lib in record['libraries']:
            origins[(name, Path(lib['file']).name)] = lib['sha256']
        for notice in dep['licenses']:
            require((resources / 'ThirdPartyLicenses' / name / Path(notice).name).is_file(),
                    'Missing dependency license: ' + name + '/' + notice)
    libraries = json.loads((resources / 'BundledDependencies.json').read_text())
    require(set(libraries) == {p.name for p in (bundle / 'Contents/Frameworks').glob('*.dylib')},
            'Bundled library inventory mismatch')
    require({r.get('dependency') for r in libraries.values()} == set(expected), 'Bundled dependency set mismatch')
    for name, record in libraries.items():
        dep = expected[record['dependency']]
        require(record.get('source_sha256') == origins.get((dep['name'], name)) and
                record.get('dependency_version') == dep['version'] and
                record.get('source_archive_sha256') == dep['sha256'] and
                record.get('patches') == dep.get('patches', []) and
                record.get('bundled_sha256') == digest(bundle / 'Contents/Frameworks' / name),
                'Bundled library provenance/hash mismatch: ' + name)
    for notice in ['LICENSE', 'GRANDORGUE_LICENSE', 'UPSTREAM_AUTHORS', 'ZITACONVOLVER_LICENSE']:
        require((resources / notice).is_file(), 'Missing product license: ' + notice)
    return files, source, pinned, compatibility, dirty


def source_inputs(pinned, cache):
    result = {}
    for dep in pinned['dependencies']:
        for record in [dep, *dep.get('patches', [])]:
            name = record.get('archive', record.get('file'))
            require(Path(name).name == name, 'Unsafe source archive filename')
            path = cache / name
            require(path.is_file() and not path.is_symlink(), 'Missing source archive/patch: ' + name)
            require(digest(path) == record['sha256'], 'Source archive/patch checksum mismatch: ' + name)
            result[name] = (path, record['sha256'])
    return result


def verify_packages(output, work, binary_hash, minimum):
    unzip, expanded = work / 'unpacked', work / 'expanded'
    run('/usr/bin/ditto', '-x', '-k', next(output.glob('*.zip')), unzip)
    run('/usr/sbin/pkgutil', '--expand-full', next(output.glob('*.pkg')), expanded)
    distribution = ET.parse(expanded / 'Distribution').getroot()
    require(distribution.find('allowed-os-versions/os-version').get('min') == minimum,
            'Installer minimum differs from binary closure')
    require(distribution.find('options').get('hostArchitectures') == 'arm64', 'Installer architecture mismatch')
    bundles = list(unzip.rglob('PetitOrgue.component')) + list(expanded.rglob('PetitOrgue.component'))
    require(len(bundles) == 2, 'Expected exactly one component in each package')
    for bundle in bundles:
        run('/usr/bin/codesign', '--verify', '--deep', '--strict', bundle)
        require_compatible(inspect_bundle(bundle, minimum))
        require(digest(bundle / 'Contents/MacOS/PetitOrgue') == binary_hash, 'Packaged binary hash mismatch')
        records = json.loads((bundle / 'Contents/Resources/BundledDependencies.json').read_text())
        for name, record in records.items():
            require(digest(bundle / 'Contents/Frameworks' / name) == record['bundled_sha256'],
                    'Packaged library hash mismatch: ' + name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--source-cache', type=Path, required=True,
                        help='Dependency builder downloads directory, containing exact archives and patches')
    parser.add_argument('--output', type=Path, required=True, help='New directory; created only after all checks pass')
    parser.add_argument('--verified-macos', required=True,
                        help='Operator-declared runtime-tested version, e.g. 27.3; this command does not perform playback tests')
    parser.add_argument('--allow-dirty', action='store_true', help='Local QA only; output is explicitly marked unpublished')
    args = parser.parse_args()
    destination, bundle = args.output.resolve(), args.bundle.resolve()
    require(not destination.exists(), 'Output already exists; choose a new directory')
    require(not destination.is_relative_to(bundle), 'Output cannot be inside the component')
    require(not destination.is_relative_to(ROOT) or destination.relative_to(ROOT).parts[0] == 'build',
            'Put release output under ignored build/ or outside the checkout')
    files, source, pinned, compatibility, dirty = validate_inputs(bundle, args.allow_dirty)
    archives = source_inputs(pinned, args.source_cache.resolve())
    minimum = compatibility['minimum_macos']
    version_tuple(args.verified_macos)
    require(version_tuple(args.verified_macos) >= version_tuple(minimum),
            'The declared verified OS cannot run this binary deployment target')
    info = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
    version = info['CFBundleShortVersionString']
    # create_distribution validates the version before using it in filenames.
    commit = git('rev-parse', 'HEAD').decode().strip()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.petitorgue-release-', dir=destination.parent) as temporary:
        work = Path(temporary)
        output = work / 'artifacts'
        support = (f'Verified support: macOS {args.verified_macos} (operator-recorded runtime checks).\n'
                   f'Experimental, unverified support: macOS versions from {minimum} below {args.verified_macos}.\n'
                   'Other versions have not been independently qualified. Intel Macs are unsupported.\n'
                   'Release assembly verifies artifacts; it does not run Logic or playback tests.')
        notes = work / 'support.txt'
        notes.write_text(support + '\n')
        run(sys.executable, ROOT / 'au/create_distribution.py', bundle, '--output', output, '--support-notes', notes)
        metadata_file = next(output.glob('*-build.json'))
        metadata = json.loads(metadata_file.read_text())
        binary_hash = metadata['binary_sha256']
        verify_packages(output, work, binary_hash, minimum)
        source_name = f'PetitOrgue-{version}-source'
        tree = work / source_name
        product, dependencies = tree / 'PetitOrgue', tree / 'dependencies'
        dependencies.mkdir(parents=True)
        for name, record in files.items():
            target = product / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
            target.chmod(0o755 if record['mode'] == '100755' else 0o644)
            require(digest(target) == record['sha256'], 'Source changed during assembly: ' + name)
        for name, (path, expected_hash) in archives.items():
            shutil.copyfile(path, dependencies / name)
            require(digest(dependencies / name) == expected_hash, 'Source archive changed during copying: ' + name)
        resources = bundle / 'Contents/Resources'
        for name in ['BuildSource.json', 'DependencyBuild.json', 'DependencySources.json']:
            shutil.copyfile(resources / name, tree / name)
        # Permit rebuilding the source archive without requiring .git metadata.
        (tree / 'BuildSource.json').write_text(json.dumps(dict(source, release_commit=commit), indent=2) + '\n')
        build_notes = f'''Petit Orgue {version} — corresponding source

Release source commit: {commit}
Source snapshot SHA-256: {source['source_sha256']}
Build-time commit: {source['build_commit']}; dirty at build time: {source['build_working_tree_dirty']}
The archived source bytes match the snapshot embedded in the signed component.
Commit IDs can differ when unchanged source bytes were committed after building.

PetitOrgue/ contains the tracked product sources, vendored GrandOrgue and
ZitaConvolver, adapters, build/release scripts and license notices.
dependencies/ contains every pinned upstream archive and patch, checked against
PetitOrgue/au/dependencies.json. No organs, samples or local strategy are included.

Build on Apple Silicon with Apple command-line tools, CMake >=3.24, Python >=3.9
and pkgconf. From PetitOrgue/ run:
  python3 au/build_dependencies.py --work-dir /private/tmp/petitorgue-deps --source-cache ../dependencies
Then configure the AU with PETITORGUE_DEPENDENCY_PREFIX pointing to that prefix,
CMAKE_BUILD_TYPE=Release, CMAKE_OSX_ARCHITECTURES=arm64 and
CMAKE_OSX_DEPLOYMENT_TARGET={minimum}. See README.md and BuildSource.json for
the complete recipe and recorded compiler flags. Apple's SDK/system libraries
are supplied separately. Toolchains and signatures can affect binary hashes.

{support}

The AU is ad-hoc signed; the installer is unsigned and neither is notarized.
Each source retains its own license; product/dependency notices are also in the AU.
'''
        (tree / 'BUILD-SOURCE.txt').write_text(build_notes)
        source_archive = output / (source_name + '.tar.gz')
        with tarfile.open(source_archive, 'w:gz') as archive:
            archive.add(tree, arcname=source_name)
        # Re-read the produced archive; verify every product byte and dependency input.
        with tarfile.open(source_archive) as archive:
            for name, record in files.items():
                require(hashlib.sha256(archive.extractfile(source_name + '/PetitOrgue/' + name).read()).hexdigest() == record['sha256'],
                        'Archived product source mismatch: ' + name)
            for name, (_, expected_hash) in archives.items():
                require(hashlib.sha256(archive.extractfile(source_name + '/dependencies/' + name).read()).hexdigest() == expected_hash,
                        'Archived dependency source mismatch: ' + name)
        release_notes = output / 'RELEASE.md'
        release_notes.write_text(f'''# Petit Orgue {version} preview

{support}

Ad-hoc signed Audio Unit; unsigned installer; neither notarized.
No organ sample sets are included. ZIP/PKG installation notes are inside the packages.
Product and dependency source: {source_archive.name}
Source commit: {commit}
Source snapshot: {source['source_sha256']}
{'LOCAL QA ONLY — uncommitted source; do not publish these artifacts.' if dirty else 'Local release candidate; no upload or GitHub release was performed.'}

SHA256SUMS.txt covers every other artifact in this directory.
''')
        metadata.update(source_commit=commit, source_sha256=source['source_sha256'],
                        build_source=source, verified_macos=args.verified_macos,
                        verification_basis='Operator declaration; release assembly does not perform runtime tests',
                        publishable_source=not dirty, source_archive=source_archive.name)
        metadata['artifacts'].update({p.name: digest(p) for p in [source_archive, release_notes]})
        metadata_file.write_text(json.dumps(metadata, indent=2) + '\n')
        require(inventory() == files and git('rev-parse', 'HEAD').decode().strip() == commit and
                bool(git('status', '--porcelain', '--untracked-files=all')) == dirty,
                'Checkout changed during assembly; discard candidate and retry')
        require(digest(bundle / 'Contents/MacOS/PetitOrgue') == binary_hash, 'Input binary changed during assembly')
        require(validate_inputs(bundle, args.allow_dirty)[1] == source, 'Input bundle changed during assembly')
        (output / 'SHA256SUMS.txt').write_text(''.join(
            f'{digest(path)}  {path.name}\n' for path in sorted(output.iterdir()) if path.is_file()))
        require(not destination.exists(), 'Output appeared during assembly; refusing to replace it')
        output.rename(destination)
    print(f'Complete verified local candidate: {destination}')
    if dirty:
        print('LOCAL QA ONLY: source has uncommitted changes; do not publish.')


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, ValueError, OSError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
