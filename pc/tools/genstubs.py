#!/usr/bin/env python3
# Generate <build>/stubs_gen.S: a placeholder definition for every symbol the
# game library needs but nothing on PC provides yet, so the executable links.
#   functions -> log the name once (pc_stub_hit) and return 0
#   data      -> zeroed storage, sized from the decomp's symbols.txt
# Rerun after adding real implementations; anything now defined drops out.
#
# The output assembles for every port target -- i386 and x86-64 Windows
# (MinGW), x86-64 and arm64 Android/Linux (Quest 3) -- with the C preprocessor
# picking the block, so the checked-in bootstrap works for a first configure on
# any of them; the per-build copy lists exactly what that build still lacks.
#
# usage: python pc/tools/genstubs.py [build dir] [--bootstrap]
#   --bootstrap also writes pc/src/stubs_gen.S (the checked-in bootstrap)
import os, re, shutil, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARGS = [a for a in sys.argv[1:] if not a.startswith('--')]
BOOTSTRAP = '--bootstrap' in sys.argv[1:]
BUILD = Path(ARGS[0]) if ARGS else ROOT / 'build' / 'pc'


def cache(key):
    """A value from the CMake cache. The build knows which architecture and
    which FFmpeg tree it uses, so this works for x86 and x64 alike."""
    try:
        text = (BUILD / 'CMakeCache.txt').read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    for line in text.splitlines():
        if line.startswith(key + ':'):
            return line.split('=', 1)[1]
    return None


def android_ndk():
    """The NDK of an Android build: from the cache, else from the NDK's
    toolchain file (a -DCMAKE_TOOLCHAIN_FILE configure caches only that)."""
    ndk = cache('CMAKE_ANDROID_NDK') or cache('ANDROID_NDK')
    if not ndk:
        tf = (cache('CMAKE_TOOLCHAIN_FILE') or '').replace('\\', '/')
        tail = '/build/cmake/android.toolchain.cmake'
        if tf.endswith(tail):
            ndk = tf[:-len(tail)]
    return ndk


def find_tool(name):
    exe = name + ('.exe' if os.name == 'nt' else '')
    # An Android (NDK) build: the NDK's LLVM tools, never the host's.
    ndk = android_ndk()
    if ndk:
        for host in ('windows-x86_64', 'linux-x86_64', 'darwin-x86_64'):
            for cand in ('llvm-' + name, 'llvm-cxxfilt' if name == 'c++filt' else None):
                if cand:
                    p = Path(ndk) / 'toolchains' / 'llvm' / 'prebuilt' / host / 'bin' / (
                        cand + ('.exe' if os.name == 'nt' else ''))
                    if p.exists():
                        return p
    # PATH first: build.sh puts the toolchain it configured with on it, and the
    # x86 and x64 nm must not be mixed up.
    found = shutil.which(exe) or shutil.which(name)
    if found:
        return Path(found)
    for prefix in (os.environ.get('MINGW_PREFIX'), 'C:/msys64/mingw32', 'C:/msys64/mingw64'):
        if prefix:
            candidate = Path(prefix) / 'bin' / exe
            if candidate.exists():
                return candidate
    raise SystemExit('%s not found: run this from an MSYS2 shell with the port toolchain on PATH' % name)


NM = find_tool('nm')
CXXFILT = find_tool('c++filt')
OBJDUMP = find_tool('objdump')
BIN = NM.parent
env = dict(os.environ, PATH=str(BIN) + os.pathsep + os.environ.get('PATH', ''))


def target_arch():
    """'i386', 'x86_64' or 'aarch64', and whether the objects are PE (Windows)
    or ELF (Android/Linux), read from the objects being stubbed.
    CMAKE_SIZEOF_VOID_P is not always in the cache, and guessing wrong emits
    the wrong assembly."""
    out = subprocess.run([str(OBJDUMP), '-f', str(BUILD / 'libscoobygame.a')],
                         capture_output=True, text=True, env=env).stdout
    for tag, arch, pe in (('pe-x86-64', 'x86_64', True), ('pe-i386', 'i386', True),
                          ('elf64-littleaarch64', 'aarch64', False), ('elf64-x86-64', 'x86_64', False),
                          ('elf32-i386', 'i386', False)):
        if tag in out:
            return arch, pe
    proc = (cache('CMAKE_SYSTEM_PROCESSOR') or '').lower()
    pe = os.name == 'nt' and not cache('ANDROID_ABI')
    if proc in ('aarch64', 'arm64') or cache('ANDROID_ABI') == 'arm64-v8a':
        return 'aarch64', False
    return ('x86_64' if cache('CMAKE_SIZEOF_VOID_P') == '8' else 'i386'), pe


ARCH, PE = target_arch()
BITS = 32 if ARCH == 'i386' else 64
# Only 32-bit Windows (and i386 Mach-O, never used) decorate C names with a
# leading underscore; the symbol names below are kept undecorated and the
# generated file adds the prefix where the assembler needs it.
DECORATED = ARCH == 'i386' and PE
# In the build tree: the 32-bit and 64-bit builds must not share stubs, and the
# checked-in pc/src/stubs_gen.S is only the bootstrap for a first configure.
OUT = BUILD / 'stubs_gen.S'

def nm(*args):
    return subprocess.run([str(NM), *args], capture_output=True, text=True, env=env).stdout

# Everything defined on PC: the game library, the PC sources (excluding old
# stubs) and the achievement client's library, whose C sources are otherwise
# unknown here. The PC objects live in the scooby_pc object library; scooby.dir
# is scanned too because an older configure leaves objects there.
defined, undefined = set(), set()
pc_dirs = [BUILD / 'CMakeFiles' / name for name in ('scooby_pc.dir', 'scooby.dir')]
objs = [p for p in (BUILD / 'libscoobygame.a', BUILD / 'rl-achievements' / 'librl_achievements.a')
        if p.exists()]
objs += [p for d in pc_dirs for pat in ('*.obj', '*.o') for p in d.rglob(pat)
         if 'stubs_gen' not in p.name]
for o in objs:
    for l in nm(str(o)).splitlines():
        parts = l.split()
        if len(parts) == 3 and parts[1] in 'TDBRCVWS':
            defined.add(parts[2])
        elif len(parts) == 2 and parts[0] == 'U':
            undefined.add(parts[1])

# The minimal static FFmpeg the port links (pc/tools/build_ffmpeg.sh), which is
# what the link uses wherever build/ffmpeg/install exists. Only its definitions
# count: its members' undefined symbols are satisfied by that same link. Without
# this the FFmpeg calls in pc/src/fmv.cpp look missing and get stubbed, which
# silently drops the codec code from the executable unless the shared
# mingw-w64-i686-ffmpeg import libraries happen to be installed.
ffmpeg_lib = Path(cache('PC_FFMPEG_DIR') or ROOT / 'build' / 'ffmpeg' / 'install') / 'lib'
for library in sorted(ffmpeg_lib.glob('lib*.a')):
    for l in nm('-g', '--defined-only', str(library)).splitlines():
        parts = l.split()
        if len(parts) == 3:
            defined.add(parts[2])

# The questvr VR backend and its OpenXR loader (PC_QUESTVR_DIR), when the build
# links them: their functions are real, never stubs.
for key in ('_QVR_LIB', '_QVR_XR'):
    library = cache(key)
    if library and library.endswith(('.a', '.lib', '.so')) and Path(library).exists():
        flags = ['-D'] if library.endswith('.so') else []
        for l in nm('-g', '--defined-only', *flags, library).splitlines():
            parts = l.split()
            if len(parts) == 3:
                defined.add(parts[2])

# Whatever the C/C++ runtime and Windows import libraries provide.
libs = ['libmsvcrt.a', 'libstdc++.a', 'libgcc.a', 'libkernel32.a', 'libmingwex.a', 'libmingw32.a',
        'libucrt.a', 'libucrtbase.a', 'libmoldname.a', 'libgcc_eh.a', 'libwinpthread.a', 'libpthread.a',
        'crt2.o', 'crtbegin.o', 'crtend.o', 'libuser32.a', 'libgdi32.a', 'libopengl32.a', 'libwinmm.a',
        'libSDL2.dll.a', 'libSDL2.a', 'libavformat.dll.a', 'libavcodec.dll.a', 'libswscale.dll.a',
        'libswresample.dll.a', 'libavutil.dll.a']
# PREFIX/lib/gcc/<triplet>/<version>: whichever toolchain is on PATH.
gcclib = next((d for d in (BIN.parent / 'lib' / 'gcc').glob('*/*') if (d / 'libgcc.a').exists()), None)
for name in libs:
    for d in [BIN.parent / 'lib', BIN.parent / 'i686-w64-mingw32' / 'lib', gcclib]:
        if d and (d / name).exists():
            for l in nm('-g', '--defined-only', str(d / name)).splitlines():
                parts = l.split()
                if len(parts) == 3:
                    defined.add(parts[2])
                    defined.add(parts[2].replace('__imp_', ''))

# Android/Linux (ELF): the NDK sysroot's C library, libc++ and the system
# libraries the app links. Shared objects export their dynamic symbols.
sysroot = cache('CMAKE_SYSROOT') or ''
if not PE and not sysroot and android_ndk():
    sysroot = str(next(iter(sorted((Path(android_ndk()) / 'toolchains' / 'llvm' / 'prebuilt').glob('*/sysroot'))), ''))
if not PE and sysroot:
    api = cache('ANDROID_PLATFORM_LEVEL') or cache('CMAKE_SYSTEM_VERSION') or ''
    if not api:
        api = (cache('ANDROID_PLATFORM') or '').replace('android-', '')
    triple = {'aarch64': 'aarch64-linux-android', 'x86_64': 'x86_64-linux-android'}.get(ARCH, '')
    dirs = [Path(sysroot) / 'usr' / 'lib' / triple / api, Path(sysroot) / 'usr' / 'lib' / triple]
    for d in dirs:
        for name in ('libc.so', 'libm.so', 'libdl.so', 'liblog.so', 'libandroid.so', 'libEGL.so',
                     'libGLESv3.so', 'libGLESv2.so', 'libOpenSLES.so', 'libaaudio.so', 'libc++_static.a',
                     'libc++abi.a', 'libc++_shared.so', 'libc.a', 'libm.a'):
            if (d / name).exists():
                flags = ['-D'] if name.endswith('.so') else []
                for l in nm('-g', '--defined-only', *flags, str(d / name)).splitlines():
                    parts = l.split()
                    if len(parts) == 3:
                        defined.add(parts[2].split('@')[0])  # nm -D: name@@VERSION
    # What the Android link adds (android/app/src/main/cpp/CMakeLists.txt):
    # SDL2 built as libSDL2.so in this tree, the static FFmpeg under
    # SCOOBY_FFMPEG_DIR/<abi>, and questvr's libquestvr.so + libopenxr_loader.so.
    abi = cache('ANDROID_ABI') or ''
    extra = list(BUILD.glob('SDL2/libSDL2*.so'))
    ff = cache('SCOOBY_FFMPEG_DIR')
    if ff and abi:
        extra += sorted((Path(ff) / abi / 'lib').glob('lib*.a'))
    # The compiler runtime clang links on its own: crtbegin_so.o (atexit,
    # __dso_handle), libunwind and the compiler-rt builtins (outline atomics).
    extra += [Path(sysroot) / 'usr' / 'lib' / triple / api / 'crtbegin_so.o']
    ndk = android_ndk()
    if ndk:
        clang_arch = {'aarch64': 'aarch64', 'x86_64': 'x86_64'}.get(ARCH, '')
        for rt in sorted((Path(ndk) / 'toolchains' / 'llvm' / 'prebuilt').glob('*/lib/clang/*/lib/linux/' + clang_arch)):
            extra += sorted(rt.glob('libunwind.a')) + sorted(rt.parent.glob('libclang_rt.builtins-%s-android.a' % clang_arch))
    qd = cache('SCOOBY_QUESTVR_DIR')
    if qd and abi:
        extra += [Path(qd) / 'lib' / abi / n for n in ('libquestvr.so', 'libopenxr_loader.so')]
    for library in extra:
        if library.exists():
            flags = ['-D'] if library.suffix == '.so' else []
            for l in nm('-g', '--defined-only', *flags, str(library)).splitlines():
                parts = l.split()
                if len(parts) == 3:
                    defined.add(parts[2].split('@')[0])  # nm -D: name@@VERSION

need = sorted(s for s in undefined if s not in defined and not s.startswith('__imp_'))

# Data symbols and sizes from the decomp (C names carry a leading underscore on
# i386 Windows). The sizes are the GameCube's: a 64-bit build needs the layouts
# widened, which is part of the x64 port (pc/PORTING.md).
sizes = {}
for l in open(ROOT / 'config' / 'GIHE78' / 'symbols.txt'):
    m = re.match(r'(\S+) = \.\w+:0x\w+; // type:(\w+) size:0x(\w+)', l)
    if m:
        sizes[m.group(1)] = (m.group(2), int(m.group(3), 16))
demangled = dict(zip(need, subprocess.run([str(CXXFILT)], input='\n'.join(need), capture_output=True,
                                          text=True, env=env).stdout.splitlines()))


def plain_name(s):
    """The symbol without the i386 Windows underscore: what x86-64 and arm64
    objects call it, and what the generated file decorates per target."""
    return s[1:] if DECORATED and s.startswith('_') else s


funcs, data = [], []
for s in need:
    plain = plain_name(s)
    dm = demangled.get(s, s)
    kind, size = sizes.get(plain, (None, 0))
    is_data = kind == 'object' or (plain.startswith('_Z') and '(' not in dm)
    if is_data:
        data.append((plain, max(size, 0x100)))
    else:
        funcs.append((plain, dm.replace('"', '').replace('\\', '/')))

# One file for every target: the C preprocessor picks the block (a .S file is
# preprocessed), so the checked-in bootstrap assembles for mingw32, mingw64,
# and Android/Linux arm64 and x86-64 alike. Every function stub logs its name
# once (pc_stub_hit) and returns 0 (integer and floating-point return
# registers both cleared where that costs nothing).
#   SYM(x)   the assembler name of C/C++ symbol x
#   STUB(i, x) / DATA(x, n) are spelled out per target below.
L = ['/* Generated by pc/tools/genstubs.py -- do not edit.',
     '   %d stubs (%d functions, %d data), from a %s %s build. */' % (
         len(need), len(funcs), len(data), ARCH, 'PE' if PE else 'ELF'),
     '#if defined(__i386__) && defined(_WIN32)',
     '#define SYM(x) _##x',
     '#else',
     '#define SYM(x) x',
     '#endif',
     '#if defined(__ELF__)',
     '#define LNAME(i) .Lname##i',
     '#define FUNC_TYPE(x) .type SYM(x), %function',
     '#define DATA_TYPE(x, n) .type SYM(x), %object; .size SYM(x), n',
     '#define RODATA .section .rodata',
     '#else',
     '#define LNAME(i) Lname##i',
     '#define FUNC_TYPE(x)',
     '#define DATA_TYPE(x, n)',
     '#define RODATA .section .rdata,"dr"',
     '#endif',
     '',
     '#if defined(__i386__)',
     '#define STUB(i, x) \\',
     '    .globl SYM(x); FUNC_TYPE(x); SYM(x): \\',
     '    pushl $(LNAME(i)); call SYM(pc_stub_hit); addl $4, %esp; \\',
     '    xorl %eax, %eax; ret',
     '#elif defined(__x86_64__) && defined(_WIN32)',
     '/* Windows x64: the name goes in rcx, and the call needs 32 bytes of shadow',
     '   space (subq $40 keeps the stack 16-byte aligned). */',
     '#define STUB(i, x) \\',
     '    .globl SYM(x); FUNC_TYPE(x); SYM(x): \\',
     '    subq $40, %rsp; leaq LNAME(i)(%rip), %rcx; call SYM(pc_stub_hit); \\',
     '    addq $40, %rsp; xorl %eax, %eax; xorps %xmm0, %xmm0; ret',
     '#elif defined(__x86_64__)',
     '/* System V x86-64: the name goes in rdi; subq $8 realigns the stack. */',
     '#define STUB(i, x) \\',
     '    .globl SYM(x); FUNC_TYPE(x); SYM(x): \\',
     '    subq $8, %rsp; leaq LNAME(i)(%rip), %rdi; call SYM(pc_stub_hit)@PLT; \\',
     '    addq $8, %rsp; xorl %eax, %eax; xorps %xmm0, %xmm0; ret',
     '#elif defined(__aarch64__)',
     '/* AArch64 (Quest 3, Android): the name goes in x0; frame record kept for',
     '   unwinding. */',
     '#define STUB(i, x) \\',
     '    .globl SYM(x); FUNC_TYPE(x); .p2align 2; SYM(x): \\',
     '    stp x29, x30, [sp, #-16]!; mov x29, sp; \\',
     '    adrp x0, LNAME(i); add x0, x0, :lo12:LNAME(i); bl SYM(pc_stub_hit); \\',
     '    mov x0, #0; movi d0, #0; ldp x29, x30, [sp], #16; ret',
     '#else',
     '#error "stubs_gen.S: unsupported target (i386, x86-64 and aarch64 only)"',
     '#endif',
     '#define DATA(x, n) .globl SYM(x); DATA_TYPE(x, n); .balign 32; SYM(x): .space n',
     '',
     '    .text']
for i, (s, _) in enumerate(funcs):
    L.append('    STUB(%d, %s)' % (i, s))
L.append('    RODATA')
for i, (_, dm) in enumerate(funcs):
    L.append('LNAME(%d): .asciz "%s"' % (i, dm))
L.append('    .bss')
for s, size in data:
    L.append('    DATA(%s, %d)' % (s, size))
# LF line endings on every host, so the bootstrap is byte-identical wherever it
# is regenerated.
targets = [OUT] + ([ROOT / 'pc' / 'src' / 'stubs_gen.S'] if BOOTSTRAP else [])
for path in targets:
    with open(path, 'w', newline='\n') as f:
        f.write('\n'.join(L) + '\n')
print('%d stubs for %s %s (%d functions, %d data) -> %s' %
      (len(need), ARCH, 'PE' if PE else 'ELF', len(funcs), len(data), OUT))
