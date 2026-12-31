#!/usr/bin/env python3
"""Embed verified isolated or Homebrew libraries; relocate and ad-hoc sign the AU."""
import hashlib
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
from macos_compatibility import audit_binaries, inspect_bundle, require_compatible

ROOT=Path(__file__).resolve().parent
def run(*args):subprocess.run([str(a) for a in args],check=True)
def dependencies(path):
    return [line.strip().split(' (',1)[0] for line in subprocess.check_output(['/usr/bin/otool','-L',str(path)],text=True).splitlines()[1:]]
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def isolated_records(prefix):
    receipt=json.loads((prefix/'DependencyBuild.json').read_text())
    pinned=json.loads((ROOT/'dependencies.json').read_text())
    if receipt.get('format_version')!=1 or not receipt.get('complete') or receipt.get('manifest_sha256')!=digest(ROOT/'dependencies.json'):
        raise RuntimeError('Incomplete or stale isolated dependency receipt')
    expected={dependency['name']:dependency for dependency in pinned['dependencies']}
    if set(receipt['dependencies'])!=set(expected):raise RuntimeError('Incomplete isolated dependency set')
    records={}
    for name,dependency in receipt['dependencies'].items():
        pin=expected[name]
        if dependency['version']!=pin['version'] or dependency['archive_sha256']!=pin['sha256'] or dependency['patches']!=pin.get('patches',[]):
            raise RuntimeError('Isolated source provenance mismatch: '+name)
        for library in dependency['libraries']:
            path=(prefix/library['file']).resolve()
            if not path.is_relative_to(prefix) or not path.is_file() or digest(path)!=library['sha256']:
                raise RuntimeError('Isolated library changed: '+library['file'])
            records[path]={'source':'${PETITORGUE_DEPENDENCY_PREFIX}/'+library['file'],
                'source_sha256':library['sha256'],'dependency':name,'dependency_version':dependency['version'],
                'source_archive_sha256':dependency['archive_sha256'],'patches':dependency['patches']}
    return receipt,records
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle',type=Path)
    parser.add_argument('--sanitizer',action='store_true')
    parser.add_argument('--deployment-target',default='')
    parser.add_argument('--dependency-prefix',default='')
    args=parser.parse_args([arg for arg in sys.argv[1:] if arg])
    bundle=args.bundle.resolve();binary=bundle/'Contents/MacOS/PetitOrgue';frameworks=bundle/'Contents/Frameworks';resources=bundle/'Contents/Resources'
    sanitizer=args.sanitizer
    prefix=Path(args.dependency_prefix).resolve() if args.dependency_prefix else None
    receipt,prefix_records=isolated_records(prefix) if prefix else (None,{})
    allowed=[bundle,prefix or Path('/opt/homebrew').resolve()]
    frameworks.mkdir(exist_ok=True);resources.mkdir(exist_ok=True)
    manifest=resources/'BundledDependencies.json';previous=json.loads(manifest.read_text()) if manifest.exists() else {}
    closure={};edges={};queue=[binary]
    while queue:
        path=queue.pop();links=[]
        for dep in dependencies(path):
            if dep.startswith(('/System/Library/','/usr/lib/')):continue
            if sanitizer and dep in ('@rpath/libclang_rt.asan_osx_dynamic.dylib','@rpath/libclang_rt.tsan_osx_dynamic.dylib'):continue
            if dep.startswith('@loader_path/'):
                source=(path.parent/dep.removeprefix('@loader_path/')).resolve()
            elif dep.startswith('/'):source=Path(dep).resolve()
            else:raise RuntimeError('Unsupported non-system dependency: '+dep)
            if not any(source.is_relative_to(root) for root in allowed):
                raise RuntimeError('Runtime dependency outside the selected prefix/bundle: '+str(source))
            if source==path:continue # dylib install ID
            if not source.is_file():raise RuntimeError('Missing dependency: '+str(source))
            name=source.name;links.append((dep,name))
            if name in closure and closure[name]!=source:raise RuntimeError('Dependency basename collision: '+name)
            if name not in closure:closure[name]=source;queue.append(source)
        edges[path]=links
    compatibility=audit_binaries(binary,sorted(closure.values()),args.deployment_target or None)
    require_compatible(compatibility)
    records={}
    for name,source in closure.items():
        target=frameworks/name
        if source!=target:
            shutil.copy2(source,target);target.chmod(0o755)
        if prefix:
            if source==target:
                origin=previous.get(name,{})
                if not origin.get('dependency') or origin.get('bundled_sha256')!=digest(source):
                    raise RuntimeError('Existing bundle has no matching isolated provenance; use a clean build')
                expected=next((record for path,record in prefix_records.items() if path.name==name),None)
                if not expected or any(origin.get(key)!=value for key,value in expected.items()):
                    raise RuntimeError('Existing bundle provenance differs from the selected prefix; use a clean build')
            else:
                if source not in prefix_records:raise RuntimeError('Unrecorded isolated library: '+str(source))
                origin=prefix_records[source]
        else:
            origin=previous.get(name,{}) if source==target else {'source':str(source),'source_sha256':digest(source)}
        records[name]=dict(origin)
    for path,links in edges.items():
        target=binary if path==binary else frameworks/path.name
        if target!=binary:run('/usr/bin/install_name_tool','-id','@loader_path/'+target.name,target)
        for old,name in links:
            new=('@loader_path/../Frameworks/' if target==binary else '@loader_path/')+name
            if old!=new:run('/usr/bin/install_name_tool','-change',old,new,target)
    notices=resources/'ThirdPartyLicenses';notices.mkdir(exist_ok=True)
    if prefix:
        for package in receipt['dependencies']:
            shutil.copytree(prefix/'share/petitorgue/licenses'/package,notices/package,dirs_exist_ok=True)
        shutil.copy2(prefix/'DependencyBuild.json',resources/'DependencyBuild.json')
        shutil.copy2(prefix/'DependencySources.json',resources/'DependencySources.json')
    else:
        for package,names in {'wavpack':['COPYING'],'fftw':['COPYING'],'yaml-cpp':['LICENSE'],'pcre2':['COPYING','LICENCE.md','AUTHORS.md']}.items():
            folder=notices/package;folder.mkdir(exist_ok=True)
            for name in names:shutil.copy2(Path('/opt/homebrew/opt')/package/name,folder/name)
        shutil.copytree(ROOT/'licenses/wxwidgets',notices/'wxwidgets',dirs_exist_ok=True)
        for name in ['DependencyBuild.json','DependencySources.json']:(resources/name).unlink(missing_ok=True)
    for name in closure:
        target=frameworks/name;run('/usr/bin/codesign','--force','--sign','-',target)
        records[name]['bundled_sha256']=digest(target)
    manifest.write_text(json.dumps(records,indent=2)+'\n')
    (resources/'MacOSCompatibility.json').write_text(json.dumps(compatibility,indent=2)+'\n')
    for path in [binary,*[frameworks/n for n in closure]]:
        if any(dep.startswith('/opt/homebrew/') for dep in dependencies(path)):raise RuntimeError('Unrelocated dependency: '+str(path))
    if not sanitizer:
        require_compatible(inspect_bundle(bundle,args.deployment_target or None))
    run('/usr/bin/codesign','--force','--sign','-',bundle)
    run('/usr/bin/codesign','--verify','--deep','--strict',bundle)
if __name__=='__main__':main()
