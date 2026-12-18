"""Discover tools (doctor), prepare local aliases (init), and build or clean Qt, GCC and Keil targets."""
import argparse, datetime, hashlib, json, os, secrets, shutil, subprocess, sys, tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
DESK=ROOT/'widetemp-desktop'
APP='lince_FireExitingGuisherController'
DESKTOP_PRESETS={profile: 'mingw-'+profile.lower()
                 for profile in ('Debug','Release','RelWithDebInfo','MinSizeRel')}
def paths(name, choices, marker=None):
    override=os.environ.get(name)
    items=[override] if override else choices
    for s in items:
        if s:
            p=Path(s)
            if (p/marker if marker else p).is_file():
                return str(p.resolve())
    if override:
        print(f'Invalid {name}={override!r}; expected {marker or "a file"}. Correct or unset {name}.',file=sys.stderr)
    return ''
def child(p,s): return Path(p)/s if p else None
def find_tools():
    drive=Path(os.getenv('SystemDrive','C:')+'/')
    qtroot=Path(os.environ.get('WIDETEMP_QT_ROOT') or drive/'Qt')
    if os.environ.get('WIDETEMP_QT_ROOT') and not qtroot.is_dir():
        print(f'Invalid WIDETEMP_QT_ROOT={qtroot}; expected a directory. Correct or unset it.',file=sys.stderr)
    m=paths('WIDETEMP_MINGW_BIN',[qtroot/'Tools/mingw1510_64/bin'],'g++.exe')
    qt=paths('WIDETEMP_QT_DIR',[qtroot/'6.12.0/mingw_64'],'bin/Qt6Core.dll')
    rt=paths('WIDETEMP_RT_ENV',[drive/'env-windows',Path.home()/'env-windows'],'.venv/Scripts/scons.exe')
    arm=paths('WIDETEMP_ARM_BIN',[child(rt,'tools/gnu_gcc/arm_gcc/mingw/bin')],'arm-none-eabi-gcc.exe')
    pfs=[Path(p)/'SEGGER' for p in (os.getenv('ProgramFiles'),os.getenv('ProgramFiles(x86)')) if p]
    probes=[p/'JLinkGDBServerCL.exe' for base in pfs for p in sorted(base.glob('JLink*'),reverse=True)]
    return dict(qt=qt, mingw=m, qtGdb=paths('WIDETEMP_QT_GDB',[child(m,'gdb.exe')]),
        armBin=arm, armGdb=paths('WIDETEMP_ARM_GDB',[child(arm,'arm-none-eabi-gdb.exe')]),
        scons=paths('WIDETEMP_SCONS',[child(rt,'.venv/Scripts/scons.exe'),shutil.which('scons')]),
        cmake=paths('WIDETEMP_CMAKE',[qtroot/'Tools/CMake_64/bin/cmake.exe',shutil.which('cmake.exe')]),
        ninja=paths('WIDETEMP_NINJA',[qtroot/'Tools/Ninja/ninja.exe',shutil.which('ninja.exe')]),
        jlink=paths('WIDETEMP_JLINK',[shutil.which('JLinkGDBServerCL.exe'),*probes]),
        svd=paths('WIDETEMP_SVD',[drive/'Keil_v5/Packs/Keil/STM32F4xx_DFP/3.1.1/CMSIS/SVD/STM32F407.svd']),
        keil=paths('WIDETEMP_KEIL',[drive/'Keil_v5/UV4/UV4.exe']),
        armclang=paths('WIDETEMP_ARMCLANG',[drive/'Keil_v5/ARM/ARMCLANG/bin/armclang.exe']))
def need(t,*names):
    for key in names:
        if not t.get(key): sys.exit('Missing '+key+'; use tools/dev.py doctor and docs/development-environments.md')
def read_presets(path):
    try:
        return json.loads(path.read_text(encoding='utf-8-sig'))
    except (ValueError, OSError) as exc:
        sys.exit(f'Cannot read {path}; repair the presets file first: {exc}')

def generated(path,data):
    if path.exists():
        old=read_presets(path)
        own=old.get('vendor',{}).get('widetemp.dev/local')=='v1'
        if not own: sys.exit('Refusing to replace unmanaged file: '+str(path))
    body=json.dumps(data,indent=2,ensure_ascii=False)+'\n'
    if not path.exists() or path.read_text(encoding='utf-8-sig')!=body:
        tmp=path.with_name(path.name+'.widetemp-'+str(os.getpid())+'.tmp')
        try:
            with tmp.open('x',encoding='utf-8') as fp: fp.write(body)
            os.replace(tmp,path)
        finally: tmp.unlink(missing_ok=True)
def links(t):
    linkroot=ROOT/'.widetemp-tools'
    if linkroot.is_symlink() or (linkroot.exists() and linkroot.resolve()!=linkroot.absolute()): sys.exit('Local tool directory is itself a link; not writing through it')
    linkroot.mkdir(exist_ok=True)
    destinations={'qt':t['qt'],'mingw':t['mingw'],'mingwHome':str(Path(t['mingw']).parent) if t['mingw'] else '',
        'armBin':t['armBin'],
        # GCC resolves cc1 and system headers relative to bin/../lib.
        'armHome':str(Path(t['armBin']).parent) if t['armBin'] and Path(t['armBin']).name.lower() == 'bin' else '',
        'cmake':str(Path(t['cmake']).parent) if t['cmake'] else '',
        'jlink':str(Path(t['jlink']).parent) if t['jlink'] else '', 'svd':str(Path(t['svd']).parent) if t['svd'] else '',
        'armclang':str(Path(t['armclang']).parent) if t['armclang'] else '',
        'ninja':str(Path(t['ninja']).parent) if t['ninja'] else ''}
    for key,base in destinations.items():
        if not base: continue
        dest=Path(base).resolve(); link=linkroot/key
        if os.path.lexists(link):
            if not link.is_dir() or not os.path.samefile(link,dest):
                sys.exit('Existing tool alias points elsewhere; refusing to replace: '+str(link)+'. Check the override and move the stale alias aside before init.')
            continue
        # Directory junctions work without Windows symlink privileges.
        env=dict(os.environ,WIDETEMP_LINK=str(link),WIDETEMP_DEST=str(dest))
        subprocess.run(['powershell.exe','-NoProfile','-Command',"$ErrorActionPreference='Stop'; New-Item -ItemType Junction -Path $env:WIDETEMP_LINK -Target $env:WIDETEMP_DEST | Out-Null"],env=env,check=True)
        if not os.path.samefile(link,dest):sys.exit('Tool alias mismatch: '+str(link))
def old_generated_presets(t):
    # Exact definition emitted by earlier setup; preserve any hand-edited local file.
    def unix(p): return str(p).replace(chr(92), '/')
    cache=dict(CMAKE_MAKE_PROGRAM=unix(t['ninja']),
        CMAKE_C_COMPILER=unix(Path(t['mingw'])/'gcc.exe'),
        CMAKE_CXX_COMPILER=unix(Path(t['mingw'])/'g++.exe'), CMAKE_PREFIX_PATH=unix(t['qt']))
    dynpath=';'.join(map(unix,[Path(t['cmake']).parent,Path(t['ninja']).parent,t['mingw'],Path(t['qt'])/'bin']))+';$penv{PATH}'
    cfg=[dict(name='local-'+f,inherits='mingw-'+f,cacheVariables=cache,environment={'PATH':dynpath}) for f in ('debug','release')]
    return dict(version=3,vendor={'widetemp.dev/local':'v1'},configurePresets=cfg,
                buildPresets=[dict(name=c['name'],configurePreset=c['name']) for c in cfg])
def setup(t):
    need(t,'qt','mingw','cmake','ninja')
    legacy=DESK/'CMakeUserPresets.json'
    old=read_presets(legacy) if legacy.is_file() and legacy.resolve()==legacy.absolute() else None
    links(t)
    if old is not None and old==old_generated_presets(t):
        generated(legacy,dict(version=3,vendor={'widetemp.dev/local':'v1'},configurePresets=[],buildPresets=[]))
def root_is_keil(base):
    root=base/'rtthread.bin'
    keil=base/'build/keil/Obj/rtthread.bin'
    return (all(p.resolve()==p.absolute() and p.is_file() for p in (root,keil))
            and root.read_bytes()==keil.read_bytes())

def publish_artifact(base,source):
    dest=base/source.name
    if dest.is_symlink() or dest.resolve()!=dest.absolute():
        sys.exit('Refusing redirected artifact: '+str(dest))
    if not source.is_file() or not source.stat().st_size:
        sys.exit('Missing or empty artifact: '+str(source))
    with tempfile.TemporaryDirectory(dir=base/'build') as tmp:
        staged=Path(tmp)/dest.name
        shutil.copyfile(source,staged)
        os.replace(staged,dest)
    return dest

def discard_gcc_outputs(base):
    # Never remove a directory, unmanaged source file or the sibling target.
    base=base.resolve()
    if base not in (ROOT/APP,ROOT/(APP+'-bootloader')):
        sys.exit('Unexpected source directory for rebuild')
    obj=base/'build'
    if obj.resolve()!=obj.absolute():sys.exit('Refusing to clean a redirected build tree')
    targets=[base/n for n in ('rt-thread.elf','rt-thread.map','.sconsign.dblite')]
    if not root_is_keil(base):targets.append(base/'rtthread.bin')
    for group in ('applications','board','kernel','libraries','packages'):
        tree=obj/group
        if not tree.is_dir():continue
        if tree.resolve()!=tree.absolute():sys.exit('Refusing to clean a redirected output tree')
        for directory,children,files in os.walk(tree,followlinks=False):
            parent=Path(directory)
            children[:]=[n for n in children if (parent/n).resolve()==(parent/n).absolute()]
            targets.extend(parent/n for n in files if n.endswith('.o'))
    return remove_generated(base,targets)

def remove_generated(base,targets):
    paths_now=[f for f in targets if f.is_file()]
    if any(f.resolve()!=f.absolute() or not f.resolve().is_relative_to(base) for f in paths_now):
        sys.exit('Refusing to remove a redirected output')
    if paths_now:
        try:
            names=subprocess.check_output(['git','-C',str(base),'ls-files','-z'],stderr=subprocess.PIPE)
        except (OSError, subprocess.CalledProcessError) as exc:
            detail=getattr(exc,'stderr',None)
            sys.exit('Cannot check tracked files; refusing to clean: '+(detail.decode(errors='replace').strip() if detail else str(exc)))
        tracked={Path(n) for n in names.decode('utf-8',errors='surrogateescape').split('\0')}
        if any(f.relative_to(base) in tracked for f in paths_now):
            sys.exit('Refusing to remove a Git-tracked output')
        for f in paths_now:f.unlink()
    return len(paths_now)

def discard_keil_outputs(base):
    outputs=base/'build/keil'
    targets=[]
    for folder,suffixes,names in (
        ('Obj',{'.o','.d','.crf','.__i','._ia'},{'project_rt-thread.dep','rt-thread.lnp','rt-thread.htm',
                                  'rt-thread.build_log.htm','rt-thread.axf','rtthread.bin','rt-thread.hex'}),
        ('List',{'.lst'},{'rt-thread.map'}),
    ):
        directory=outputs/folder
        if directory.resolve()!=directory.absolute():
            sys.exit('Refusing redirected Keil output directory')
        if not directory.exists():continue
        for f in directory.iterdir():
            if f.resolve()!=f.absolute():sys.exit('Refusing redirected Keil files')
            if f.suffix.lower() in suffixes or f.name.lower() in names:
                targets.append(f)
    if root_is_keil(base):targets.append(base/'rtthread.bin')
    axf=base/'rt-thread.axf'
    original=outputs/'Obj/rt-thread.axf'
    if axf.is_file() and original.is_file() and axf.read_bytes()==original.read_bytes():
        targets.append(axf)
    return remove_generated(base,targets)

def clean_desktop(t):
    out=ROOT/'build'/'vscode-desktop'
    if not out.exists():
        print('Clean desktop: no build directory; nothing to do')
        return
    if out.resolve()!=out.absolute():sys.exit('Refusing to clean a redirected desktop build directory')
    cache=out/'CMakeCache.txt'; graph=out/'build.ninja'
    if not cache.is_file() and not graph.is_file():
        print('Clean desktop: no configured Ninja graph; nothing to do')
        return
    if not cache.is_file() or not graph.is_file() or cache.resolve()!=cache.absolute() or graph.resolve()!=graph.absolute():
        sys.exit('Refusing to clean incomplete or redirected CMake build metadata')
    entries=dict(line.split('=',1) for line in cache.read_text(encoding='utf-8').splitlines() if '=' in line)
    if (Path(entries.get('CMAKE_HOME_DIRECTORY:INTERNAL','')).resolve()!=DESK
        or Path(entries.get('CMAKE_CACHEFILE_DIR:INTERNAL','')).resolve()!=out
        or entries.get('CMAKE_GENERATOR:INTERNAL')!='Ninja'):
        sys.exit('Refusing to clean a build for a different project or generator')
    need(t,'ninja')
    prefix=[t['ninja'],'-C',str(out),'-t']
    outputs=subprocess.check_output([*prefix,'targets','all'],text=True,encoding='utf-8').splitlines()
    for row in outputs:
        name,sep,rule=row.rpartition(': ')
        if not sep or not name.strip() or not rule.strip():
            sys.exit('Refusing to clean malformed Ninja output: '+repr(row))
        if rule=='phony':continue
        dest=out/name
        if not dest.resolve().is_relative_to(out) or dest.absolute()!=dest.resolve():
            sys.exit('Ninja output is redirected or outside this target; refusing to clean: '+name)
    # Tool mode does not reconfigure or invoke a compiler. It leaves the curl cache and presets intact.
    subprocess.run([*prefix,'clean'],check=True)

def prepare_curl(curl,compiler,env):
    script=ROOT/'.github/scripts/build-windows-tftp-curl.ps1'
    try:
        _prepare_curl(curl,compiler,env,script)
    except (OSError,subprocess.CalledProcessError,RuntimeError) as exc:
        sys.exit(f'Cannot prepare curl using {script} with {compiler}: {exc}. '
                 'Check file access, PowerShell and the build output, then rerun deps.')

def _prepare_curl(curl,compiler,env,script):
    stamp=curl/'compiler.json'
    install=curl/'install'
    files=('lib/cmake/CURL/CURLConfig.cmake','lib/libcurl.a','LICENSE-libcurl.txt')
    def installed(prefix):
        return all(p.is_file() and p.stat().st_size for p in (prefix/name for name in files))
    def identity():
        # Change the schema so a stamp from the old incremental build never counts.
        return json.dumps(['fresh-v1',str(compiler.resolve()),hashlib.sha256(compiler.read_bytes()).hexdigest(),
                           hashlib.sha256(script.read_bytes()).hexdigest()]).encode()
    for path in (curl,stamp,curl/'build',install,*(install/name for name in files)):
        if path.resolve()!=path.absolute():
            sys.exit('Refusing redirected curl cache: '+str(path))
    if not compiler.is_file():
        sys.exit('Missing MinGW C compiler: '+str(compiler))
    key=identity()
    if stamp.is_file() and stamp.read_bytes()==key and installed(install):
        return
    curl.mkdir(parents=True,exist_ok=True)
    stamp.write_bytes(b'')
    shell=shutil.which('pwsh.exe') or 'powershell.exe'
    # Ninja cannot detect replacement of gcc at the same path. Only share the verified archive.
    with tempfile.TemporaryDirectory(dir=curl,prefix='new-') as tmp:
        stage=Path(tmp)
        subprocess.run([shell,'-NoProfile','-File',str(script),'-WorkDirectory',str(stage),
                        '-ArchiveDirectory',str(curl),'-CCompiler',str(compiler)],env=env,cwd=ROOT,check=True)
        if not installed(stage/'install'):
            sys.exit('Incomplete static curl installation: '+str(stage))
        if identity()!=key:
            sys.exit('Compiler or curl script changed during build; rerun deps.')
        # Preserve any existing local files, including installations from older versions.
        if install.exists():
            install.rename(curl/('previous-'+stage.name))
        (stage/'install').rename(install)
        stamp.write_bytes(key)

def task_log(name):
    logs=ROOT/'build/ide-logs'
    logs.mkdir(parents=True,exist_ok=True)
    # Windows may report the same timestamp for several calls in one process.
    stamp=datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    return logs/f'{name}-{stamp}-{secrets.token_hex(6)}.log'

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('action',choices='doctor init desktop desktop-rebuild desktop-clean deps app boot app-rebuild boot-rebuild app-clean boot-clean app-keil boot-keil app-keil-build boot-keil-build app-keil-clean boot-keil-clean'.split());ap.add_argument('--jobs',type=int,default=4)
    ap.add_argument('--profile',choices=tuple(DESKTOP_PRESETS),default='Debug',
                    help='Qt build profile for the desktop action')
    arg=ap.parse_args()
    if arg.profile!='Debug' and arg.action!='desktop':
        ap.error('--profile is only available for the desktop build action')
    if not 1<=arg.jobs<=32: ap.error('--jobs must be between 1 and 32')
    t=find_tools();act=arg.action
    if act=='doctor': print(json.dumps(t,ensure_ascii=False,indent=2));return
    if act=='desktop-clean':clean_desktop(t);return
    if act=='desktop-rebuild':clean_desktop(t)
    if act in ('init','desktop','desktop-rebuild','deps'):
        setup(t)
        if act=='init': print('Open this folder in VS Code: '+str(ROOT)); return
        env=os.environ.copy()
        env['PATH']=os.pathsep.join(map(str,[Path(t['cmake']).parent,Path(t['ninja']).parent,t['mingw'],Path(t['qt'])/'bin',env.get('PATH','')]))
        curl=ROOT/'build/curl'
        prepare_curl(curl,Path(t['mingw'])/'gcc.exe',env)
        if act in ('desktop','desktop-rebuild'):
            preset=DESKTOP_PRESETS[arg.profile]
            subprocess.run([t['cmake'],'--preset',preset],cwd=DESK,env=env,check=True)
            subprocess.run([t['cmake'],'--build','--preset',preset,'--parallel',str(arg.jobs)],cwd=DESK,env=env,check=True)
        return
    base=ROOT/(APP+('-bootloader' if act.startswith('boot') else ''))
    if act in ('app-clean','boot-clean'):
        print('Clean '+act+': '+str(discard_gcc_outputs(base))+' generated outputs; no compiler invoked')
        return
    if '-keil' in act:
        outputs=base/'build'/'keil'; obj=outputs/'Obj'; binary=obj/'rtthread.bin';axf=obj/'rt-thread.axf'
        project=ET.parse(base/'project.uvprojx')
        targets=project.findall('./Targets/Target')
        if len(targets)!=1 or targets[0].findtext('TargetName')!='rt-thread':sys.exit('Refusing unknown Keil project layout')
        tc=targets[0].find('TargetOption/TargetCommonOption')
        if tc is None or not all(tc.findtext(k) for k in ('OutputDirectory','ListingPath')):
            sys.exit('Refusing incomplete Keil output settings')
        for key,expected in [('OutputDirectory',obj),('ListingPath',outputs/'List')]:
            dst=base/tc.findtext(key)
            if dst.resolve()!=expected or expected.resolve()!=expected.absolute():sys.exit('Keil output redirects outside its target')
        if any(f.exists() and f.resolve()!=f.absolute() for f in (axf,binary)):
            sys.exit('Refusing to operate on redirected Keil artifacts')
        if act.endswith('-clean'):
            print(f'Clean {base.name}: removed {discard_keil_outputs(base)} generated files from {outputs}')
            return
        need(t,'keil')
        log=task_log(act)
        mode='-b' if act.endswith('-build') else '-r'
        if mode=='-r':
            print(f'Rebuild {base.name}: removed {discard_keil_outputs(base)} generated files')
        args=[t['keil'],mode,'project.uvprojx','-t','rt-thread','-j0','-sg','-o',str(log)]
        print('Project:',base,'Mode:',mode)
        print('Keil task log:',log,flush=True)
        result=subprocess.run(args,cwd=base)
        content=log.read_text(errors='replace') if log.exists() else ''
        print(content,end='\n')
        with log.open('ab') as fp:fp.write(('\nUV4 exit code: '+str(result.returncode)+'\n').encode('ascii'))
        if result.returncode not in (0,1):sys.exit('Keil failed: '+str(log))
        if ' - 0 Error(s),' not in content or not axf.is_file() or not binary.is_file():
            sys.exit('Keil build could not be verified: '+str(log))
        count=sum(line.lower().startswith(('compiling ','assembling ')) for line in content.splitlines())
        print(f'Files compiled or assembled: {count}')
        print('AXF:',publish_artifact(base,axf))
        print('BIN:',publish_artifact(base,binary))
        print('Keil BIN:',binary)
        print('UV4 exit code:',result.returncode,'(warnings only)' if result.returncode==1 else '')
        return
    links(t)
    need(t,'scons','armBin')
    log=task_log(act+'-gcc')
    cmd=[t['scons'],'-j'+str(arg.jobs)]
    env=dict(os.environ,RTT_CC='gcc',RTT_EXEC_PATH=t['armBin'],RTT_BUILD='size-debug',PYTHONUNBUFFERED='1')
    # The project is self-contained. A global Env shell might otherwise select a different RT tree.
    env['RTT_ROOT']=str(base/'rt-thread')
    gcc=str(Path(t['armBin'])/'arm-none-eabi-gcc.exe')
    with log.open('xb') as out:
        def record(s):
            b=(s+'\n').encode('utf-8')
            out.write(b);out.flush()
            print(s,flush=True)
        record('Task log: '+str(log))
        record('Project: '+str(base))
        record('Compiler: '+gcc+' | '+subprocess.check_output([gcc,'-dumpfullversion'],text=True).strip())
        if act.endswith('-rebuild'):
            record('Clean target-only GCC outputs: '+str(discard_gcc_outputs(base)))
        record('Command: '+subprocess.list2cmdline(cmd))
        binary=base/'rtthread.bin'
        previous=binary.stat().st_mtime_ns if binary.is_file() else None
        with subprocess.Popen(cmd,cwd=base,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT) as proc:
            for line in proc.stdout:
                out.write(line);out.flush()
                sys.stdout.buffer.write(line);sys.stdout.buffer.flush()
            rc=proc.wait()
        record('SCons exit code: '+str(rc))
        if rc:sys.exit(rc)
        # SCons only runs its objcopy post-action when the ELF is relinked.
        if not binary.is_file() or binary.stat().st_mtime_ns==previous:
            objcopy=Path(t['armBin'])/'arm-none-eabi-objcopy.exe'
            with tempfile.TemporaryDirectory(dir=base/'build') as tmp:
                image=Path(tmp)/'rtthread.bin'
                subprocess.run([str(objcopy),'-O','binary','rt-thread.elf',str(image)],cwd=base,check=True)
                if not binary.is_file() or binary.read_bytes()!=image.read_bytes():
                    publish_artifact(base,image)
        for name in ('rt-thread.elf','rtthread.bin'):
            f=base/name
            if not f.is_file():sys.exit('Expected artifact missing: '+str(f))
            record(f'{name} {f.stat().st_size} bytes sha256={hashlib.sha256(f.read_bytes()).hexdigest()}')

if __name__=='__main__': main()
