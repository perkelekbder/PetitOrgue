#!/usr/bin/env python3
"""Build the pinned runtime libraries in an isolated Apple Silicon prefix."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile
import urllib.request
from macos_compatibility import inspect_binary, version_tuple

ROOT = Path(__file__).resolve().parent


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def output(*args):
    return subprocess.check_output([str(arg) for arg in args], text=True).strip()


def write_json(path, value):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, indent=2) + '\n')
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True,
                        help='Dedicated directory without whitespace; sources, logs and prefix stay here')
    parser.add_argument('--source-cache', type=Path, help='Optional directory of already downloaded archives/patches')
    parser.add_argument('--jobs', type=int, default=6)
    args = parser.parse_args()
    if platform.system() != 'Darwin' or platform.machine() != 'arm64':
        parser.error('Run this builder on an Apple Silicon Mac')
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    work = args.work_dir.resolve()
    if any(char.isspace() for char in str(work)):
        parser.error('Autotools needs a work directory without whitespace; use e.g. /private/tmp/petitorgue-deps14')
    manifest_file = ROOT / 'dependencies.json'
    manifest = json.loads(manifest_file.read_text())
    target, arch = manifest['deployment_target'], manifest['architecture']
    version_tuple(target)
    prefix = work / 'prefix'
    sdk = output('xcrun', '--show-sdk-path')
    compiler = output('xcrun', '--find', 'clang')
    cxx = output('xcrun', '--find', 'clang++')
    compiler_version = output(compiler, '--version')
    sdk_version = output('xcrun', '--show-sdk-version')
    identity = {'format_version': 1, 'manifest_sha256': digest(manifest_file),
                'builder_sha256': digest(Path(__file__)), 'prefix': str(prefix),
                'compiler': compiler_version, 'sdk_version': sdk_version}
    state_file = work / 'build-state.json'
    if state_file.exists():
        state = json.loads(state_file.read_text())
        if state['identity'] != identity:
            parser.error('Recipes, builder or prefix changed; choose a fresh work directory')
    else:
        if work.exists() and any(work.iterdir()):
            parser.error('Use an empty work directory or a matching previous build')
        work.mkdir(parents=True, exist_ok=True)
        state = {'identity': identity, 'completed': {}, 'started': {}}
        write_json(state_file, state)
    for folder in ['downloads', 'sources', 'build', 'logs']:
        (work / folder).mkdir(exist_ok=True)
    prefix.mkdir(exist_ok=True)
    env = os.environ.copy()
    for name in ['CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH',
                 'DYLD_LIBRARY_PATH', 'DYLD_FALLBACK_LIBRARY_PATH', 'CMAKE_PREFIX_PATH', 'PKG_CONFIG_SYSROOT_DIR']:
        env.pop(name, None)
    env.update(CC=compiler, CXX=cxx, SDKROOT=sdk, MACOSX_DEPLOYMENT_TARGET=target,
               PKG_CONFIG_PATH='', PKG_CONFIG_LIBDIR=str(prefix / 'lib/pkgconfig'),
               PATH=str(prefix / 'bin') + os.pathsep + env['PATH'])
    flags = f'-O3 -fPIC -arch {arch} -mcpu={manifest["cpu_baseline"]} -mmacosx-version-min={target} -isysroot {sdk} -Werror=unguarded-availability-new'
    env.update(CFLAGS=flags, CXXFLAGS=flags, CPPFLAGS=f'-I{prefix}/include',
               LDFLAGS=f'-arch {arch} -mmacosx-version-min={target} -isysroot {sdk} -L{prefix}/lib -Wl,-headerpad_max_install_names')
    # System zlib is supplied by the SDK/OS; avoid Homebrew's pkg-config shim.
    pcdir = prefix / 'lib/pkgconfig'
    pcdir.mkdir(parents=True, exist_ok=True)
    header = (Path(sdk) / 'usr/include/zlib.h').read_text()
    zlib_version = re.search(r'#define\s+ZLIB_VERSION\s+"([^"]+)"', header)[1]
    (pcdir / 'zlib.pc').write_text(f'Name: zlib\nDescription: Apple SDK system zlib\nVersion: {zlib_version}\nLibs: -lz\nCflags:\n')

    def fetch(record):
        name = record.get('archive', record.get('file'))
        path = work / 'downloads' / name
        if not path.exists():
            cached = args.source_cache / name if args.source_cache else None
            if cached and cached.is_file():
                shutil.copy2(cached, path)
            else:
                request = urllib.request.Request(record['url'], headers={'User-Agent': 'PetitOrgue-dependency-builder'})
                with urllib.request.urlopen(request, timeout=120) as response:
                    temporary = path.with_suffix(path.suffix + '.download')
                    with temporary.open('wb') as stream:
                        shutil.copyfileobj(response, stream)
                    temporary.replace(path)
        if digest(path) != record['sha256']:
            raise RuntimeError(f'Source checksum mismatch: {name}')
        return path

    def libraries():
        return {path.resolve() for path in (prefix / 'lib').glob('*.dylib')}

    def run(log, *command, cwd=None):
        log.write('\n' + repr([str(arg) for arg in command]) + '\n')
        log.flush()
        subprocess.run([str(arg) for arg in command], cwd=cwd, env=env,
                       stdout=log, stderr=subprocess.STDOUT, check=True)

    for dependency in manifest['dependencies']:
        name = dependency['name']
        archive = fetch(dependency)
        patches = [fetch(patch) for patch in dependency.get('patches', [])]
        if name in state['completed']:
            for record in state['completed'][name]['libraries']:
                if digest(prefix / record['file']) != record['sha256']:
                    raise RuntimeError(f'Installed dependency changed: {record["file"]}; use a fresh work directory')
            print(f'{name}: using verified completed build', flush=True)
            continue
        print(f'Building {name} {dependency["version"]} for macOS {target}...', flush=True)
        source = work / 'sources' / f'{name}-{dependency["version"]}'
        with (work / 'logs' / f'{name}.log').open('w') as log:
            if not source.exists():
                with tempfile.TemporaryDirectory(dir=work / 'sources') as temporary:
                    extracted = Path(temporary)
                    # BSD tar's normal extraction protections remain enabled.
                    run(log, '/usr/bin/tar', '-xf', archive, '-C', extracted)
                    children = list(extracted.iterdir())
                    if len(children) != 1 or not children[0].is_dir():
                        raise RuntimeError(f'Expected one source root: {archive.name}')
                    for patch in patches:
                        run(log, '/usr/bin/patch', '--batch', '-p1', '-i', patch, cwd=children[0])
                    children[0].rename(source)
            build = work / 'build' / name
            build.mkdir(exist_ok=True)
            if name not in state['started']:
                state['started'][name] = [str(path.relative_to(prefix)) for path in sorted(libraries())]
                write_json(state_file, state)
            before = {prefix / filename for filename in state['started'][name]}
            options = [option.format(target=target) for option in dependency['options']]
            if dependency['build_system'] == 'cmake':
                run(log, 'cmake', '-S', source, '-B', build,
                    '-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_INSTALL_PREFIX={prefix}',
                    f'-DCMAKE_OSX_SYSROOT={sdk}', f'-DCMAKE_OSX_DEPLOYMENT_TARGET={target}',
                    f'-DCMAKE_OSX_ARCHITECTURES={arch}', f'-DCMAKE_C_FLAGS={flags}', f'-DCMAKE_CXX_FLAGS={flags}',
                    '-DCMAKE_MACOSX_RPATH=OFF', f'-DCMAKE_INSTALL_NAME_DIR={prefix}/lib', *options)
                run(log, 'cmake', '--build', build, '--parallel', args.jobs)
                run(log, 'cmake', '--install', build)
            else:
                run(log, source / 'configure', f'--prefix={prefix}', *options, cwd=build)
                run(log, '/usr/bin/make', f'-j{args.jobs}', cwd=build)
                run(log, '/usr/bin/make', 'install', cwd=build)
        built = libraries() - before
        if not built:
            raise RuntimeError(f'No shared libraries installed for {name}')
        records = []
        for path in sorted(built):
            report = inspect_binary(path)
            if report['architectures'] != [arch] or any(version_tuple(v) > version_tuple(target) for v in report['minimum_macos_by_arch'].values()):
                raise RuntimeError(f'Unexpected architecture or deployment requirement: {report}')
            records.append({'file': str(path.relative_to(prefix)), 'sha256': digest(path), 'mach_o': report})
            for line in output('/usr/bin/otool', '-L', path).splitlines()[1:]:
                link = line.strip().split(' (', 1)[0]
                if link.startswith(('/System/Library/', '/usr/lib/')):
                    continue
                if link.startswith('@loader_path/'):
                    linked = (path.parent / link.removeprefix('@loader_path/')).resolve()
                elif link.startswith('/'):
                    linked = Path(link).resolve()
                else:
                    raise RuntimeError(f'Unresolved dependency in {path.name}: {link}')
                if not linked.is_relative_to(prefix) or not linked.is_file():
                    raise RuntimeError(f'Non-isolated runtime dependency in {path.name}: {link}')
        notices = prefix / 'share/petitorgue/licenses' / name
        notices.mkdir(parents=True, exist_ok=True)
        for notice in dependency['licenses']:
            shutil.copy2(source / notice, notices / Path(notice).name)
        state['completed'][name] = {'version': dependency['version'], 'archive_sha256': dependency['sha256'],
                                    'patches': dependency.get('patches', []), 'libraries': records}
        write_json(state_file, state)
        print(f'{name}: verified {len(records)} shared libraries', flush=True)
    receipt = {'format_version': 1, 'complete': True, 'manifest_sha256': digest(manifest_file),
               'deployment_target': target, 'architecture': arch, 'cpu_baseline': manifest['cpu_baseline'],
               'sdk_version': sdk_version, 'compiler': compiler_version,
               'system_zlib_header_version': zlib_version, 'dependencies': state['completed']}
    write_json(prefix / 'DependencyBuild.json', receipt)
    shutil.copy2(manifest_file, prefix / 'DependencySources.json')
    print(f'Complete isolated prefix: {prefix}', flush=True)


if __name__ == '__main__':
    main()
