#!/bin/sh
# Builds a self-contained universal (arm64 + x86_64) eem-bridge with libusb
# linked statically, so the result runs on a stock Mac with nothing else
# installed (zlib and the IOKit/CoreFoundation frameworks ship with macOS).
#
# Output: dist/eem-bridge-macos-universal.tar.gz (+ .sha256)
#
# Environment overrides:
#   VERSION    version string embedded in the binary (default: git describe)
#   ARCHS      architectures to build (default: "arm64 x86_64")
#   MACOS_MIN  minimum macOS version (default: 11.0)
#
# Needs: Xcode command line tools, pkg-config, curl, network access (to fetch
# the pinned libusb release once; it is cached under build/release).

set -eu

LIBUSB_VERSION=1.0.30
LIBUSB_SHA256=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf
LIBUSB_URL=https://github.com/libusb/libusb/releases/download/v$LIBUSB_VERSION/libusb-$LIBUSB_VERSION.tar.bz2

ARCHS=${ARCHS:-"arm64 x86_64"}
MACOS_MIN=${MACOS_MIN:-11.0}
export MACOSX_DEPLOYMENT_TARGET=$MACOS_MIN

# Fail the build if anything (libusb or our code) calls an API that is newer
# than MACOS_MIN without a runtime availability check -- that would build
# fine but crash at launch on older macOS.
AVAIL_WERROR="-Werror=unguarded-availability -Werror=unguarded-availability-new"

# Apple's archiver, even if GNU binutils is earlier on PATH (Apple's ld
# rejects archives made by GNU ar).
AR=$(xcrun -f ar)
RANLIB=$(xcrun -f ranlib)

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

VERSION=${VERSION:-$(git describe --tags --always --dirty 2>/dev/null || echo dev)}
WORK=$ROOT/build/release
DIST=$ROOT/dist
JOBS=$(sysctl -n hw.ncpu)
HOST_ARCH=$(uname -m)

mkdir -p "$WORK" "$DIST"

# --- fetch and verify libusb --------------------------------------------------
tarball=$WORK/libusb-$LIBUSB_VERSION.tar.bz2
if [ ! -f "$tarball" ]; then
    echo "==> downloading libusb $LIBUSB_VERSION"
    curl -fsSL -o "$tarball.part" "$LIBUSB_URL"
    mv "$tarball.part" "$tarball"
fi
echo "$LIBUSB_SHA256  $tarball" | shasum -a 256 -c -

# --- per-architecture build -----------------------------------------------------
thin_bins=""
for arch in $ARCHS; do
    case $arch in
        arm64)  host=aarch64-apple-darwin ;;
        x86_64) host=x86_64-apple-darwin ;;
        *) echo "unsupported arch: $arch" >&2; exit 1 ;;
    esac

    adir=$WORK/$arch
    deps=$adir/deps
    rm -rf "$adir"
    mkdir -p "$adir"

    echo "==> [$arch] building static libusb"
    tar -xjf "$tarball" -C "$adir"
    (
        cd "$adir/libusb-$LIBUSB_VERSION"
        # ac_cv_func_pipe2=no: newer SDKs declare pipe2() (macOS 27+ only),
        # and libusb would call it unconditionally; use its pipe() fallback.
        ./configure --quiet --host="$host" --prefix="$deps" \
            --disable-shared --enable-static \
            CC="cc -arch $arch" AR="$AR" RANLIB="$RANLIB" \
            CFLAGS="-O2 -mmacosx-version-min=$MACOS_MIN $AVAIL_WERROR" \
            ac_cv_func_pipe2=no
        make -s -j"$JOBS"
        make -s install
    )

    pc="$deps/lib/pkgconfig"
    libusb_cflags=$(PKG_CONFIG_PATH=$pc pkg-config --cflags libusb-1.0)
    libusb_libs=$(PKG_CONFIG_PATH=$pc pkg-config --static --libs libusb-1.0)
    cflags="-O2 -arch $arch -mmacosx-version-min=$MACOS_MIN $AVAIL_WERROR"

    echo "==> [$arch] building eem-bridge $VERSION"
    make -s -j"$JOBS" BUILD="$adir/obj" BIN="$adir/eem-bridge" VERSION="$VERSION" \
        CFLAGS="$cflags" LIBUSB_CFLAGS="$libusb_cflags" LIBUSB_LIBS="$libusb_libs"

    if [ "$arch" = "$HOST_ARCH" ]; then
        echo "==> [$arch] running tests"
        make -s BUILD="$adir/obj" VERSION="$VERSION" \
            CFLAGS="$cflags" LIBUSB_CFLAGS="$libusb_cflags" LIBUSB_LIBS="$libusb_libs" test
    fi

    # Must not depend on anything outside the OS.
    if otool -L "$adir/eem-bridge" | tail -n +2 | grep -vE '^[[:space:]]+(/usr/lib/|/System/Library/)'; then
        echo "error: $arch binary links a non-system library (shown above)" >&2
        exit 1
    fi

    thin_bins="$thin_bins $adir/eem-bridge"
done

# --- universal binary + package -------------------------------------------------
rm -rf "$WORK/stage"
stage=$WORK/stage/eem-bridge
mkdir -p "$stage"

# shellcheck disable=SC2086  # word splitting of thin_bins is intended
lipo -create $thin_bins -output "$stage/eem-bridge"
codesign --force --sign - "$stage/eem-bridge"   # ad-hoc; required on Apple silicon
cp README.md "$stage/"
if [ -f LICENSE ]; then cp LICENSE "$stage/"; fi

pkg=eem-bridge-macos-universal.tar.gz
rm -f "$DIST/$pkg" "$DIST/$pkg.sha256"
tar -czf "$DIST/$pkg" --no-xattrs --uid 0 --gid 0 --uname root --gname wheel \
    -C "$WORK/stage" eem-bridge
(cd "$DIST" && shasum -a 256 "$pkg" > "$pkg.sha256")

echo "==> done"
lipo -info "$stage/eem-bridge"
"$stage/eem-bridge" -V
ls -l "$DIST"
