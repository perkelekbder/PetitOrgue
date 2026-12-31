#!/usr/bin/env python3
"""Inspect Mach-O deployment requirements without modifying binary metadata."""
import argparse
import json
from pathlib import Path
import re
import subprocess


def output(*args):
    return subprocess.check_output([str(arg) for arg in args], text=True).strip()


def version_tuple(value):
    if not re.fullmatch(r'\d+(?:\.\d+){0,2}', value):
        raise ValueError(f'Invalid macOS version: {value!r}')
    parts = tuple(map(int, value.split('.')))
    return parts + (0,) * (3 - len(parts))


def minimum_from_build_commands(commands):
    platforms = re.findall(r'\bplatform\s+(\S+)', commands)
    if platforms and platforms != ['MACOS']:
        raise RuntimeError('Expected one macOS Mach-O platform')
    if platforms == ['MACOS']:
        match = re.search(r'\bminos\s+([\d.]+)', commands)
    elif 'LC_VERSION_MIN_MACOSX' in commands:
        match = re.search(r'\bversion\s+([\d.]+)', commands)
    else:
        raise RuntimeError('Expected a macOS Mach-O platform')
    if not match:
        raise RuntimeError('Missing macOS deployment version')
    version_tuple(match[1])
    return match[1]


def inspect_binary(path):
    path = Path(path)
    architectures = output('/usr/bin/lipo', '-archs', path).split()
    if not architectures:
        raise RuntimeError(f'No Mach-O architecture: {path.name}')
    minimums = {}
    for arch in architectures:
        commands = output('/usr/bin/xcrun', 'vtool', '-arch', arch, '-show-build', path)
        minimums[arch] = minimum_from_build_commands(commands)
    return {'name': path.name, 'architectures': architectures, 'minimum_macos_by_arch': minimums}


def audit_binaries(binary, libraries, deployment_target=None):
    if deployment_target:
        version_tuple(deployment_target)
    component = inspect_binary(binary)
    dependencies = [inspect_binary(path) for path in libraries]
    blockers = []
    required = {}
    for arch, component_minimum in component['minimum_macos_by_arch'].items():
        limit = deployment_target or component_minimum
        # A component must never advertise an earlier deployment version than
        # one of its required libraries, even if an outer installer is stricter.
        library_limit = min((limit, component_minimum), key=version_tuple)
        versions = [component_minimum]
        if version_tuple(component_minimum) > version_tuple(limit):
            blockers.append(f'{component["name"]} ({arch}) requires macOS {component_minimum}; target is {limit}')
        for dependency in dependencies:
            minimum = dependency['minimum_macos_by_arch'].get(arch)
            if minimum is None:
                blockers.append(f'{dependency["name"]} is missing the required {arch} architecture')
                continue
            versions.append(minimum)
            if version_tuple(minimum) > version_tuple(library_limit):
                blockers.append(f'{dependency["name"]} ({arch}) requires macOS {minimum}; component/selected target is {library_limit}')
        required[arch] = max(versions, key=version_tuple)
    return {
        'format_version': 1,
        'selected_deployment_target': deployment_target or None,
        'architectures': component['architectures'],
        'minimum_macos': max(required.values(), key=version_tuple),
        'minimum_macos_by_arch': required,
        'compatible': not blockers,
        'blockers': blockers,
        'component': component,
        'dependencies': dependencies,
        'runtime_validation': 'Not established by static binary inspection',
    }


def require_compatible(report):
    if not report['compatible']:
        raise RuntimeError('Incompatible macOS deployment requirements:\n  ' +
                           '\n  '.join(report['blockers']) +
                           '\nRebuild the affected libraries for the target OS; changing deployment metadata is insufficient.')


def inspect_bundle(bundle, deployment_target=None):
    bundle = Path(bundle).resolve()
    binary = bundle / 'Contents/MacOS/PetitOrgue'
    libraries = sorted((bundle / 'Contents/Frameworks').glob('*.dylib'))
    binaries = [binary, *libraries]
    known = {path.resolve() for path in binaries}
    for executable in binaries:
        for line in output('/usr/bin/otool', '-L', executable).splitlines()[1:]:
            link = line.strip().split(' (', 1)[0]
            if link.startswith(('/System/Library/', '/usr/lib/')):
                continue
            if not link.startswith('@loader_path/'):
                raise RuntimeError(f'External runtime dependency in {executable.name}: {link}')
            resolved = (executable.parent / link.removeprefix('@loader_path/')).resolve()
            if not resolved.is_relative_to(bundle) or not resolved.is_file() or resolved not in known:
                raise RuntimeError(f'Unresolved or uninspected bundled dependency in {executable.name}: {link}')
    return audit_binaries(binary, libraries, deployment_target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--deployment-target', help='Candidate minimum macOS, e.g. 14.0')
    parser.add_argument('--json', type=Path, help='Write the inspection, including compatibility blockers')
    args = parser.parse_args()
    if args.json and args.json.resolve().is_relative_to(args.bundle.resolve()):
        parser.error('--json must be outside the inspected bundle')
    try:
        report = inspect_bundle(args.bundle, args.deployment_target)
        if args.json:
            args.json.write_text(json.dumps(report, indent=2) + '\n')
        print(f'Minimum macOS: {report["minimum_macos"]}; architectures: {", ".join(report["architectures"])}')
        for item in [report['component'], *report['dependencies']]:
            print(f'  {item["name"]}: {item["minimum_macos_by_arch"]}')
        require_compatible(report)
        print('Deployment and bundled dependency checks passed. Execution on the minimum OS still requires testing.')
    except (RuntimeError, ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
