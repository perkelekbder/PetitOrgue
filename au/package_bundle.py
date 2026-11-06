#!/usr/bin/env python3
"""Embed the local Homebrew dylib closure; relocate and ad-hoc sign the AU."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT=Path(__file__).resolve().parent
def run(*args):subprocess.run([str(a) for a in args],check=True)
def dependencies(path):
    return [line.strip().split(' (',1)[0] for line in subprocess.check_output(['/usr/bin/otool','-L',str(path)],text=True).splitlines()[1:]]
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    bundle=Path(sys.argv[1]).resolve();binary=bundle/'Contents/MacOS/PetitOrgue';frameworks=bundle/'Contents/Frameworks';resources=bundle/'Contents/Resources'
    sanitizer='--sanitizer' in sys.argv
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
            elif dep.startswith('/opt/homebrew/'):source=Path(dep).resolve()
            else:raise RuntimeError('Unsupported non-system dependency: '+dep)
            if source==path:continue # dylib install ID
            if not source.is_file():raise RuntimeError('Missing dependency: '+str(source))
            name=source.name;links.append((dep,name))
            if name in closure and closure[name]!=source:raise RuntimeError('Dependency basename collision: '+name)
            if name not in closure:closure[name]=source;queue.append(source)
        edges[path]=links
    records={}
    for name,source in closure.items():
        target=frameworks/name
        if source!=target:
            shutil.copy2(source,target);target.chmod(0o755)
        origin=previous.get(name,{}) if source==target else {'source':str(source),'source_sha256':digest(source)}
        records[name]=dict(origin)
    for path,links in edges.items():
        target=binary if path==binary else frameworks/path.name
        if target!=binary:run('/usr/bin/install_name_tool','-id','@loader_path/'+target.name,target)
        for old,name in links:
            new=('@loader_path/../Frameworks/' if target==binary else '@loader_path/')+name
            if old!=new:run('/usr/bin/install_name_tool','-change',old,new,target)
    notices=resources/'ThirdPartyLicenses';notices.mkdir(exist_ok=True)
    for package,names in {'wavpack':['COPYING'],'fftw':['COPYING'],'yaml-cpp':['LICENSE'],'pcre2':['COPYING','LICENCE.md','AUTHORS.md']}.items():
        folder=notices/package;folder.mkdir(exist_ok=True)
        for name in names:shutil.copy2(Path('/opt/homebrew/opt')/package/name,folder/name)
    shutil.copytree(ROOT/'licenses/wxwidgets',notices/'wxwidgets',dirs_exist_ok=True)
    for name in closure:
        target=frameworks/name;run('/usr/bin/codesign','--force','--sign','-',target)
        records[name]['bundled_sha256']=digest(target)
    manifest.write_text(json.dumps(records,indent=2)+'\n')
    for path in [binary,*[frameworks/n for n in closure]]:
        if any(dep.startswith('/opt/homebrew/') for dep in dependencies(path)):raise RuntimeError('Unrelocated dependency: '+str(path))
    run('/usr/bin/codesign','--force','--sign','-',bundle)
    run('/usr/bin/codesign','--verify','--deep','--strict',bundle)
if __name__=='__main__':main()
