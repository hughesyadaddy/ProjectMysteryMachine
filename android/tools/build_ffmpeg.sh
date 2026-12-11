#!/bin/sh
# Builds the FFmpeg the Quest 3 (Android arm64-v8a) build links: static
# libavformat, libavcodec, libswscale, libswresample and libavutil with only
# what pc/src/fmv.cpp needs (Bink 1 video + Bink audio from files), the same
# minimal, LGPL-only set pc/tools/build_ffmpeg.sh builds for Windows.
# Adapted from aidp2/tssm-ports (android branch, tools/android/build_ffmpeg.sh,
# CC0) for NDK 29.0.14206865 and this project's FFmpeg version.
#
#   sh android/tools/build_ffmpeg.sh [install prefix]
#
#   install prefix  where <abi>/include and <abi>/lib go; default
#                   android/build-deps/ffmpeg. Gradle's -Pscooby.ffmpeg=<dir>
#                   (or SCOOBY_FFMPEG_ANDROID) expects exactly that layout.
#
# Environment (all optional):
#   ANDROID_NDK_HOME  NDK root. Default: $ANDROID_HOME/ndk/29.0.14206865, else
#                     $LOCALAPPDATA/Android/Sdk/ndk/29.0.14206865 (Windows).
#   ABI               arm64-v8a (default; the Quest is arm64 only).
#   ANDROID_API       minimum API level, default 29 (Quest 3 runs 32+).
#   FFMPEG_VER        default 8.1.1 (same as the PC build).
#   WORK              download + build folder, default android/build-deps/
#                     ffmpeg-work. Put it on scratch storage if you like.
#   HOST_CC           a compiler for the build machine (configure checks).
#   JOBS              make -j, default = CPU count.
#
# Needs a POSIX shell with make, sed, awk, tar, curl (Linux, macOS, or MSYS2 on
# Windows: pacman -S --needed make diffutils). None of the paths may contain
# spaces: FFmpeg's configure does not support them. On Windows run it through
# android/tools/build_ffmpeg.ps1, which finds MSYS2 and the NDK for you.
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
ANDROID_DIR="$(cd "$HERE/.." && pwd)"
ABI=${ABI:-arm64-v8a}
API=${ANDROID_API:-29}
VER=${FFMPEG_VER:-8.1.1}
NDK_VER=29.0.14206865
PREFIX_ROOT=${1:-$ANDROID_DIR/build-deps/ffmpeg}
WORK=${WORK:-$ANDROID_DIR/build-deps/ffmpeg-work}

winpath() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s' "$1"; fi; }
unixpath() { if command -v cygpath >/dev/null 2>&1; then cygpath -u "$1"; else printf '%s' "$1"; fi; }

if [ -z "$ANDROID_NDK_HOME" ]; then
    for c in "${ANDROID_HOME:+$ANDROID_HOME/ndk/$NDK_VER}" "${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/ndk/$NDK_VER}" \
             "${LOCALAPPDATA:+$(unixpath "$LOCALAPPDATA")/Android/Sdk/ndk/$NDK_VER}" \
             "$HOME/Android/Sdk/ndk/$NDK_VER"; do
        if [ -n "$c" ] && [ -d "$c" ]; then ANDROID_NDK_HOME=$c; break; fi
    done
fi
if [ -z "$ANDROID_NDK_HOME" ] || [ ! -d "$ANDROID_NDK_HOME" ]; then
    echo "NDK $NDK_VER not found: set ANDROID_NDK_HOME" >&2
    exit 2
fi
ANDROID_NDK_HOME=$(unixpath "$ANDROID_NDK_HOME")

case "$(uname -s)" in
    Linux*) HOST=linux-x86_64; EXE= ;;
    Darwin*) HOST=darwin-x86_64; EXE= ;;
    *) HOST=windows-x86_64; EXE=.exe ;;
esac
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST/bin
[ -x "$TC/clang$EXE" ] || { echo "no clang in $TC" >&2; exit 2; }

case "$ABI" in
    arm64-v8a)
        ARCH=aarch64; CPU=armv8-a; TRIPLE=aarch64-linux-android
        ABI_FLAGS=
        ABI_CONFIG="--enable-neon"
        ;;
    armeabi-v7a)
        ARCH=arm; CPU=armv7-a; TRIPLE=armv7a-linux-androideabi
        ABI_FLAGS="-mfloat-abi=softfp -mfpu=neon -mthumb"
        ABI_CONFIG="--enable-neon --enable-thumb"
        ;;
    *)
        echo "unknown ABI '$ABI' (arm64-v8a or armeabi-v7a)" >&2
        exit 2
        ;;
esac

PREFIX=$PREFIX_ROOT/$ABI
mkdir -p "$WORK" "$PREFIX"
WORK=$(cd "$WORK" && pwd)
PREFIX=$(cd "$PREFIX" && pwd)

# Source: the same release tarball the PC build uses, signature-checked when
# gpg is available.
cd "$WORK"
SRC=$WORK/ffmpeg-$VER
if [ ! -d "$SRC" ]; then
    [ -f ffmpeg-$VER.tar.xz ] || curl -fsSLO https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz
    if command -v gpg >/dev/null 2>&1; then
        [ -f ffmpeg-$VER.tar.xz.asc ] || curl -fsSLO https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz.asc
        [ -f ffmpeg-devel.asc ] || curl -fsSLO https://ffmpeg.org/ffmpeg-devel.asc
        gpg -q --import ffmpeg-devel.asc 2>/dev/null || true
        gpg --verify ffmpeg-$VER.tar.xz.asc ffmpeg-$VER.tar.xz 2>&1 | grep -q 'Good signature' ||
            { echo "ffmpeg-$VER.tar.xz: bad or unknown signature" >&2; exit 1; }
    fi
    tar xf ffmpeg-$VER.tar.xz
fi

BUILD=$WORK/build-$ABI
mkdir -p "$BUILD"
cd "$BUILD"

# A compiler for the build machine (configure's host checks). On MSYS2 the
# mingw64 gcc works; otherwise cc/gcc/clang from PATH.
if [ -z "$HOST_CC" ]; then
    for c in cc gcc clang /c/msys64/mingw64/bin/gcc.exe /mingw64/bin/gcc.exe; do
        if command -v "$c" >/dev/null 2>&1; then HOST_CC=$c; break; fi
    done
    case "$HOST_CC" in */mingw64/bin/*) PATH="$(dirname "$HOST_CC"):$PATH" ;; esac
fi
[ -n "$HOST_CC" ] || { echo "no host C compiler: set HOST_CC" >&2; exit 2; }

# The folders as the compiler sees them (on MSYS2 it is handed Windows paths),
# mapped away so libscooby.so carries no build machine paths.
WSRC=$(winpath "$SRC")
WWORK=$(winpath "$BUILD")
MAP_FLAGS="-ffile-prefix-map=$WSRC/=ffmpeg/ -ffile-prefix-map=$WWORK/="

"$SRC/configure" \
    --prefix="$(winpath "$PREFIX")" \
    --host-cc="$HOST_CC" \
    --enable-cross-compile --target-os=android --arch=$ARCH --cpu=$CPU \
    --cc="$TC/clang$EXE" --cxx="$TC/clang++$EXE" --ar="$TC/llvm-ar$EXE" --nm="$TC/llvm-nm$EXE" \
    --ranlib="$TC/llvm-ranlib$EXE" --strip="$TC/llvm-strip$EXE" \
    --extra-cflags="--target=$TRIPLE$API $ABI_FLAGS -fPIC -O2 $MAP_FLAGS" \
    --extra-ldflags="--target=$TRIPLE$API" \
    --enable-static --disable-shared --enable-pic \
    --disable-autodetect --disable-programs --disable-doc --disable-debug \
    --disable-avdevice --disable-avfilter --disable-network \
    --disable-everything \
    --enable-avcodec --enable-avformat --enable-avutil --enable-swscale --enable-swresample \
    --enable-demuxer=bink --enable-decoder=bink,binkaudio_rdft,binkaudio_dct \
    --enable-protocol=file \
    --enable-pthreads \
    $ABI_CONFIG > configure.log 2>&1 || { tail -40 configure.log; tail -60 ffbuild/config.log 2>/dev/null; exit 1; }

# The configure line is compiled in (avcodec_configuration()): keep it, with the
# folders named by role instead of by path.
sedesc() { printf '%s' "$1" | sed 's/[][\.*^$|]/\\&/g'; }
sed -i -e "/^#define FFMPEG_CONFIGURATION /{
s|$(sedesc "$(winpath "$PREFIX")")|<prefix>|g
s|$(sedesc "$PREFIX")|<prefix>|g
s|$(sedesc "$(winpath "$ANDROID_NDK_HOME")")|<ndk>|g
s|$(sedesc "$ANDROID_NDK_HOME")|<ndk>|g
s|$(sedesc "$WSRC")|<source>|g
s|$(sedesc "$SRC")|<source>|g
s|$(sedesc "$WWORK")|<build>|g
s|$(sedesc "$BUILD")|<build>|g
}" config.h
grep '^#define FFMPEG_CONFIGURATION ' config.h

JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}
make -j"$JOBS"
make install

mkdir -p "$PREFIX/share/ffmpeg"
cp "$SRC/COPYING.LGPLv2.1" "$PREFIX/share/ffmpeg/copyright"
echo "FFmpeg $VER for $ABI (API $API, NDK $(basename "$ANDROID_NDK_HOME")) installed in $PREFIX"
