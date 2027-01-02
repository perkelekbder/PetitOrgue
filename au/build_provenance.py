#!/usr/bin/env python3
"""Record the tracked source snapshot used by an AU build."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def git(*args):
    return subprocess.check_output(['git', '-C', str(ROOT), *args])


def is_checkout():
    result = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', '--show-toplevel'],
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    return result.returncode == 0 and Path(result.stdout.strip()).resolve() == ROOT.resolve()


def archived_snapshot():
    receipt = json.loads((ROOT.parent / 'BuildSource.json').read_text())
    if receipt.get('format_version') != 1 or receipt.get('source_sha256') != snapshot_hash(receipt['files']):
        raise RuntimeError('Invalid source-archive build snapshot')
    return receipt


def inventory():
    records = {}
    entries = []
    if is_checkout():
        for entry in git('ls-files', '--stage', '-z').split(b'\0'):
            if entry:
                attributes, raw_name = entry.split(b'\t', 1)
                mode, _, stage = attributes.decode().split()
                entries.append((mode, stage, raw_name.decode('utf-8')))
    else:
        entries = [(record['mode'], '0', name) for name, record in archived_snapshot()['files'].items()]
    for mode, stage, name in entries:
        path = Path(name)
        if (stage != '0' or mode not in ('100644', '100755') or
                path.is_absolute() or '..' in path.parts or
                path.parts[0] not in {'.gitignore', 'AGENTS.md', 'LICENSE', 'README.md', 'au', 'engine', 'grandorgue'} or
                path.name == 'DEVELOPMENT_STRATEGY.md' or
                set(path.parts) & {'build', 'qa', 'reports', 'samples', '__pycache__'} or
                path.suffix.lower() in {'.organ', '.wav', '.aiff', '.mid', '.pyc'}):
            raise RuntimeError('Non-production or unsupported tracked source: ' + name)
        source = ROOT / path
        if source.is_symlink() or not source.is_file():
            raise RuntimeError('Missing or symlinked source: ' + name)
        records[name] = {'sha256': digest(source), 'mode': mode}
    if not records:
        raise RuntimeError('No tracked product sources')
    return dict(sorted(records.items()))


def snapshot_hash(files):
    return hashlib.sha256(json.dumps(files, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--list', action='store_true', help='List tracked build inputs for CMake')
    parser.add_argument('--bundle', type=Path)
    parser.add_argument('--build-dir', type=Path)
    args = parser.parse_args()
    files = inventory()
    if args.list:
        print('\n'.join(str(ROOT / name) for name in files))
        if not is_checkout():
            print(ROOT.parent / 'BuildSource.json')
        return
    if not args.bundle or not args.build_dir:
        parser.error('--bundle and --build-dir are required')
    cache = {}
    for line in (args.build_dir / 'CMakeCache.txt').read_text().splitlines():
        if '=' in line and ':' in line.split('=', 1)[0]:
            key, value = line.split('=', 1)
            cache[key.split(':', 1)[0]] = value
    keys = ['CMAKE_BUILD_TYPE', 'CMAKE_OSX_ARCHITECTURES', 'CMAKE_OSX_DEPLOYMENT_TARGET',
            'CMAKE_C_FLAGS', 'CMAKE_CXX_FLAGS', 'CMAKE_OBJCXX_FLAGS',
            'PETITORGUE_SANITIZE', 'PETITORGUE_THREAD_SANITIZE']
    archived = None if is_checkout() else archived_snapshot()
    receipt = {'format_version': 1, 'source_sha256': snapshot_hash(files), 'files': files,
               'build_commit': git('rev-parse', 'HEAD').decode().strip() if archived is None else archived.get('release_commit', archived['build_commit']),
               'build_working_tree_dirty': bool(git('status', '--porcelain')) if archived is None else files != archived['files'],
               'configuration': {key: cache.get(key, '') for key in keys}}
    destination = args.bundle / 'Contents/Resources/BuildSource.json'
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(json.dumps(receipt, indent=2) + '\n')


if __name__ == '__main__':
    main()
