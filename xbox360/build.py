#!/usr/bin/env python3
"""build.py - the Xbox 360 build (RXDK-360 clang, see xbox360/README.md).

  1. the little-endian world - the recompiled game (recomp/gen), DDSE.dll
     (recomp/gen_ddse), the hand-written overrides, the lifted 3D engine and
     the runtime - is compiled to LLVM IR straight from the front end;
  2. the variables that world defines are listed (le_globals.txt): any other
     variable it uses lives in native code (picolibc's stderr) and is left as
     it is;
  3. tools/leswap.py byte-reverses every multi-byte memory access of each
     module, which is then optimised and compiled to an object;
  4. the native world's C (runtime/host.c: picolibc) is compiled normally;
  5. everything goes into build/daytona.lib, and daytona.vcxproj (MSBuild)
     compiles the native C++ (plat_x360.cpp, gl_d3d9.cpp) and links default.xex.

    python xbox360/build.py            build the library
    python xbox360/build.py xex        ... and default.xex (in xbox360/deploy)
"""
import concurrent.futures, glob, os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
X = os.path.join(ROOT, 'xbox360')
OUT = os.path.join(X, 'build')
OBJ = os.path.join(OUT, 'obj')
RXDK = os.environ.get('RXDK360', r'E:\RXDK-360')
CLANG = os.path.join(RXDK, 'bin', 'clang', 'bin', 'clang.exe')
AR = os.path.join(RXDK, 'bin', 'clang', 'bin', 'llvm-ar.exe')
INC_CFG = os.path.join(RXDK, 'bin', 'clang', 'include', 'config')
INC_PICO = os.path.join(RXDK, 'bin', 'clang', 'include', 'picolibc')
MSBUILD = r'E:\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe'
LESWAP = os.path.join(X, 'tools', 'leswap.py')
LE_GLOBALS = os.path.join(OUT, 'le_globals.txt')

BASE = ['--target=powerpc64-unknown-xbox360', '-fshort-wchar', '-ffunction-sections', '-fdata-sections',
        '-D__Picolibc__', '-D_GNU_SOURCE', '-I' + INC_CFG, '-I' + INC_PICO, '-include', 'picolibc.h']
# the decompiled code: x86 signed char, free type punning, pointer <-> int everywhere
LE_FLAGS = BASE + ['-std=gnu11', '-O2', '-fsigned-char', '-fno-strict-aliasing', '-fno-vectorize',
                   '-fno-slp-vectorize', '-w', '-Wno-int-conversion', '-Wno-incompatible-pointer-types',
                   '-Wno-implicit-function-declaration', '-Wno-int-to-pointer-cast', '-Wno-pointer-to-int-cast',
                   '-D__XBOX360__', '-DRECOMP_LASTFN', '-include', os.path.join(X, 'include', 'le_world.h'),
                   '-I' + os.path.join(ROOT, 'recomp', 'include'), '-I' + os.path.join(ROOT, 'recomp', 'gen'),
                   '-I' + os.path.join(ROOT, 'runtime'), '-I' + os.path.join(X, 'include')]
# the pass runs on the IR as it comes out of the front end (no LLVM passes
# yet): an optimised module has already turned byte sequences into integer
# constants in native order (memcmp(p, ".text", 5) became a 32-bit compare),
# which a byte swap would then break.  Optimising afterwards sees the swaps
# and stays right (and folds the redundant ones away).
FRONT_END_ONLY = ['-Xclang', '-disable-llvm-passes']
NATIVE_C_FLAGS = BASE + ['-std=gnu11', '-O2', '-fsigned-char', '-w', '-D__XBOX360__',
                         '-I' + os.path.join(ROOT, 'runtime')]
NATIVE_RUNTIME = ['host.c']                    # libc wrappers: native (struct stat, FILE ...)


def le_sources():
    s = []
    for d in ('gen', 'gen_ddse', 'overrides', 'lifted'):
        s += sorted(glob.glob(os.path.join(ROOT, 'recomp', d, '*.c')))
    for f in sorted(glob.glob(os.path.join(ROOT, 'runtime', '*.c'))):
        if os.path.basename(f) not in NATIVE_RUNTIME:
            s.append(f)
    return s


def obj_name(src, suffix):
    rel = os.path.relpath(src, ROOT).replace('\\', '_').replace('/', '_')
    return os.path.join(OBJ, rel[:-2] + suffix)


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    return r.returncode, r.stdout + r.stderr


def mtime(p):
    return os.path.getmtime(p) if os.path.exists(p) else 0


HEADERS = []


def emit_ir(src):
    ll = obj_name(src, '.ll')
    if mtime(ll) > max([mtime(src)] + [mtime(h) for h in HEADERS]):
        return src, 0, ''
    extra = ['-Dmain=daytona_main'] if os.path.basename(src) == 'main.c' else []   # plat_x360.cpp main()
    return (src,) + run([CLANG] + LE_FLAGS + extra + FRONT_END_ONLY + ['-S', '-emit-llvm', src, '-o', ll])


def swap_and_compile(src, newer_than):
    ll, sw, o = obj_name(src, '.ll'), obj_name(src, '.le.ll'), obj_name(src, '.o')
    if mtime(o) > max(mtime(ll), newer_than):
        return src, 0, ''
    rc, log = run([sys.executable, LESWAP, '--le-globals', LE_GLOBALS, ll, sw])
    if rc:
        return src, rc, log
    rc, log2 = run([CLANG, '--target=powerpc64-unknown-xbox360', '-O2', '-fno-vectorize', '-fno-slp-vectorize',
                    '-w', '-c', sw, '-o', o])
    return src, rc, log + log2


def build_native_c(src):
    o = obj_name(src, '.o')
    if mtime(o) > mtime(src):
        return src, 0, ''
    return (src,) + run([CLANG] + NATIVE_C_FLAGS + ['-c', src, '-o', o])


def report(results):
    failed = 0
    for src, rc, log in results:
        notes = [l for l in log.splitlines() if l.strip() and 'variable arguments' not in l]
        if rc:
            failed += 1
            print('FAIL', os.path.relpath(src, ROOT))
            print('\n'.join(notes[:25]))
        elif notes:
            print(os.path.relpath(src, ROOT) + ':', '\n  '.join(notes[:6]))
    return failed


def defined_globals(ll_files):
    import re
    names = set()
    pat = re.compile(r'^(@[\w.$\-"]+) = (.*)$')
    for f in ll_files:
        for l in open(f, encoding='utf-8'):
            m = pat.match(l)
            if m and not re.search(r'\bexternal\b', m.group(2).split('(')[0]) and \
                    re.search(r'\b(global|constant)\b', m.group(2)):
                names.add(m.group(1))
    return names


def main():
    os.makedirs(OBJ, exist_ok=True)
    HEADERS[:] = glob.glob(os.path.join(ROOT, 'recomp', 'include', '*.h')) + \
        glob.glob(os.path.join(ROOT, 'runtime', '*.h')) + glob.glob(os.path.join(X, 'include', '*.h'))
    srcs = le_sources()
    workers = os.cpu_count() or 4
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        if report(ex.map(emit_ir, srcs)):
            sys.exit(1)
        names = '\n'.join(sorted(defined_globals([obj_name(s, '.ll') for s in srcs]))) + '\n'
        old = open(LE_GLOBALS, encoding='utf-8').read() if os.path.exists(LE_GLOBALS) else ''
        if names != old:
            open(LE_GLOBALS, 'w', encoding='utf-8').write(names)
        newer_than = max(mtime(LESWAP), mtime(LE_GLOBALS))
        failed = report(ex.map(lambda s: swap_and_compile(s, newer_than), srcs))
        failed += report(ex.map(build_native_c, [os.path.join(ROOT, 'runtime', f) for f in NATIVE_RUNTIME]))
    if failed:
        print('%d failed' % failed)
        sys.exit(1)
    print('little-endian world: %d units, native: %d' % (len(srcs), len(NATIVE_RUNTIME)))
    lib = os.path.join(OUT, 'daytona.lib')
    objs = [obj_name(s, '.o') for s in srcs] + [obj_name(os.path.join(ROOT, 'runtime', f), '.o') for f in NATIVE_RUNTIME]
    if os.path.exists(lib):
        os.remove(lib)
    rsp = os.path.join(OUT, 'objs.rsp')
    open(rsp, 'w').write('\n'.join('"%s"' % o.replace('\\', '/') for o in objs))
    rc, log = run([AR, 'rcs', lib, '@' + rsp])
    if rc:
        print(log)
        sys.exit(1)
    print('archive:', lib)
    if len(sys.argv) > 1 and sys.argv[1] == 'xex':
        r = subprocess.run([MSBUILD, os.path.join(X, 'daytona.vcxproj'), '/p:Configuration=Release',
                            '/p:Platform=Xbox 360', '/v:minimal', '/nologo'], text=True, errors='replace')
        sys.exit(r.returncode)


if __name__ == '__main__':
    main()
