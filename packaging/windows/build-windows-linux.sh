#!/usr/bin/env bash
# Build the Windows packages for okapi on Linux by cross-compiling for the
# MSVC ABI: clang-cl + lld-link (LLVM) compile against the MSVC/Windows SDK
# headers and libraries splatted by xwin, and link against the official
# Qt 6 for Windows (win64_msvc2022_64, fetched with aqtinstall). Qt's
# Windows host tools (moc.exe, windeployqt.exe, ...) are run through wine,
# and the NSIS installer is created by CPack with makensis, which runs
# natively on Linux.
#
# A MinGW cross-build is not an option here: Qt WebEngine (required by
# okapi) is not available in the official win64_mingw binaries and does not
# compile with MinGW.
#
# MSI (WiX) and MSIX (makeappx.exe from the Windows SDK) cannot be produced
# on Linux; this script builds the same NSIS EXE installer as build-exe.ps1
# plus a portable ZIP of the deployed app.
#
# Requirements (Debian/Ubuntu):
#   sudo apt-get install cmake ninja-build clang lld llvm nsis zip wine64
#   cargo install xwin --locked
#       (or download a release binary from
#        https://github.com/Jake-Shadle/xwin/releases)
#   pip install aqtinstall   # only needed once, to fetch Qt for Windows
#
# Usage:
#   packaging/windows/build-windows-linux.sh [version] [output-directory]
#
# Example:
#   packaging/windows/build-windows-linux.sh 0.1.0 dist
#
# If no version is given, a date-based version (YYYY.MM.DD) is used.
#
# Environment overrides:
#   QT_WIN_DIR   existing Qt 6 win64_msvc2022_64 installation; by default
#                Qt $QT_VERSION is installed via aqtinstall into .qt-win/
#   QT_VERSION   Qt version to auto-install (default: 6.8.2, matches CI)
#   XWIN         path to the xwin binary (default: xwin from PATH)
#   XWIN_DIR     splat directory for the MSVC/Windows SDK (default: .xwin/,
#                created with `xwin splat` on first run)
#
# Produces:
#   <output-directory>/okapi-<version>-windows-x64.exe   NSIS installer
#   <output-directory>/okapi-<version>-windows-x64.zip   portable app
#
# The artifacts are unsigned; sign the .exe with signtool on Windows before
# distribution (see packaging/README.md).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VERSION="${1:-$(date -u +%Y.%m.%d)}"
OUT_DIR="${2:-$REPO_ROOT/dist}"
QT_VERSION="${QT_VERSION:-6.8.2}"
QT_ARCH="win64_msvc2022_64"
QT_ARCH_DIR="msvc2022_64"
BUILD_DIR="$REPO_ROOT/build-windows"
QT_CACHE_DIR="$REPO_ROOT/.qt-win"
XWIN_DIR="${XWIN_DIR:-$REPO_ROOT/.xwin}"

die() { echo "!! $*" >&2; exit 1; }
require() { command -v "$1" >/dev/null 2>&1 || die "required tool '$1' not found: $2"; }

require cmake "sudo apt-get install cmake"
require ninja "sudo apt-get install ninja-build"
require clang-cl "sudo apt-get install clang"
require lld-link "sudo apt-get install lld"
require llvm-rc "sudo apt-get install llvm"
require makensis "sudo apt-get install nsis (CPack's NSIS generator runs makensis on Linux)"
require zip "sudo apt-get install zip"

WINE_BIN="$(command -v wine || command -v wine64 || true)"
[ -n "$WINE_BIN" ] || die "wine not found: sudo apt-get install wine64 (runs Qt's Windows host tools)"
export WINEDEBUG=-all
if [ ! -d "${WINEPREFIX:-$HOME/.wine}" ]; then
    "$WINE_BIN" wineboot --init >/dev/null 2>&1 || true
fi

mkdir -p "$OUT_DIR"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"

# --- xwin: MSVC + Windows SDK headers and libraries --------------------------
if [ ! -d "$XWIN_DIR/crt/include" ] || [ ! -d "$XWIN_DIR/sdk/lib/um/x86_64" ]; then
    XWIN_BIN="${XWIN:-$(command -v xwin || true)}"
    [ -n "$XWIN_BIN" ] || die "xwin not found: cargo install xwin --locked, or download a release from https://github.com/Jake-Shadle/xwin/releases"
    echo ">> Splatting MSVC + Windows SDK into $XWIN_DIR (one-time download)"
    XWIN_ACCEPT_LICENSE=1 "$XWIN_BIN" --cache-dir "$REPO_ROOT/.xwin-cache" splat --output "$XWIN_DIR"
fi

# --- Qt for Windows (MSVC) ----------------------------------------------------
QT_WIN_DIR="${QT_WIN_DIR:-}"
if [ -z "$QT_WIN_DIR" ]; then
    QT_WIN_DIR="$QT_CACHE_DIR/$QT_VERSION/$QT_ARCH_DIR"
    if [ ! -d "$QT_WIN_DIR/lib/cmake/Qt6" ]; then
        if command -v aqt >/dev/null 2>&1; then
            AQT=(aqt)
        elif python3 -m aqt version >/dev/null 2>&1; then
            AQT=(python3 -m aqt)
        else
            die "aqtinstall not found: pip install aqtinstall (needed once to download Qt for Windows)"
        fi
        echo ">> Installing Qt $QT_VERSION ($QT_ARCH) into $QT_CACHE_DIR (one-time download)"
        "${AQT[@]}" install-qt windows desktop "$QT_VERSION" "$QT_ARCH" \
            --outputdir "$QT_CACHE_DIR" \
            -m qtmultimedia qtwebsockets qtwebengine qtwebchannel qtpositioning qtdeclarative qtsvg
    fi
fi
[ -d "$QT_WIN_DIR/lib/cmake/Qt6" ] || die "no Qt6 found under $QT_WIN_DIR (set QT_WIN_DIR to a Qt 6 $QT_ARCH installation)"

WINDEPLOYQT_EXE=""
for f in "$QT_WIN_DIR"/bin/windeployqt*.exe; do
    if [ -e "$f" ]; then WINDEPLOYQT_EXE="$f"; break; fi
done
[ -n "$WINDEPLOYQT_EXE" ] || die "windeployqt not found in $QT_WIN_DIR/bin"

# --- wine wrapper: run Windows executables, translate Unix paths to Z: -------
WINE_RUNNER="$BUILD_DIR/wine-run.sh"
cat > "$WINE_RUNNER" <<EOF
#!/usr/bin/env bash
# Run a Windows executable under wine; Unix path arguments are translated to
# wine's Z: drive mapping so Qt tools (moc.exe, windeployqt.exe) accept them.
set -euo pipefail
exe="\$1"; shift
args=()
for a in "\$@"; do
    case "\$a" in
        /*) args+=("Z:\$a") ;;
        *) args+=("\$a") ;;
    esac
done
exec "$WINE_BIN" "\$exe" "\${args[@]}"
EOF
chmod +x "$WINE_RUNNER"

# windeployqt command used by the OKAPI_WINDEPLOYQT install hook in
# CMakeLists.txt (runs during `cmake --install` and CPack).
WINDEPLOYQT="$BUILD_DIR/windeployqt.sh"
cat > "$WINDEPLOYQT" <<EOF
#!/usr/bin/env bash
exec "$WINE_RUNNER" "$WINDEPLOYQT_EXE" "\$@"
EOF
chmod +x "$WINDEPLOYQT"

# --- CMake toolchain: clang-cl targeting x86_64-pc-windows-msvc --------------
TOOLCHAIN="$BUILD_DIR/msvc-toolchain.cmake"
IMSVC_FLAGS="/imsvc$XWIN_DIR/crt/include /imsvc$XWIN_DIR/sdk/include/ucrt /imsvc$XWIN_DIR/sdk/include/um /imsvc$XWIN_DIR/sdk/include/shared"
LIBPATH_FLAGS="/LIBPATH:$XWIN_DIR/crt/lib/x86_64 /LIBPATH:$XWIN_DIR/sdk/lib/um/x86_64 /LIBPATH:$XWIN_DIR/sdk/lib/ucrt/x86_64"
cat > "$TOOLCHAIN" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_C_COMPILER clang-cl)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_LINKER lld-link)
set(CMAKE_RC_COMPILER llvm-rc)
# Run the compiler test binary and Qt's Windows host tools (moc.exe, ...) via wine.
set(CMAKE_CROSSCOMPILING_EMULATOR "$WINE_RUNNER")
set(CMAKE_C_FLAGS_INIT "--target=x86_64-pc-windows-msvc -fuse-ld=lld-link $IMSVC_FLAGS")
set(CMAKE_CXX_FLAGS_INIT "--target=x86_64-pc-windows-msvc -fuse-ld=lld-link $IMSVC_FLAGS")
set(CMAKE_EXE_LINKER_FLAGS_INIT "$LIBPATH_FLAGS")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "$LIBPATH_FLAGS")
set(CMAKE_FIND_ROOT_PATH "$XWIN_DIR" "$QT_WIN_DIR")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF

echo ">> Configuring okapi $VERSION (clang-cl cross-build against Qt $QT_VERSION $QT_ARCH)"
cmake -B "$BUILD_DIR" -S "$REPO_ROOT" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DOKAPI_BUILD_TESTS=OFF \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_PREFIX_PATH="$QT_WIN_DIR" \
    -DOKAPI_WINDEPLOYQT="$WINDEPLOYQT" \
    -DCPACK_GENERATOR=NSIS64 \
    -DCPACK_PACKAGE_VERSION="$VERSION" \
    -DCPACK_NSIS_MUI_ICON="$REPO_ROOT/resources/icons/okapi.ico" \
    -DCPACK_NSIS_MUI_UNIICON="$REPO_ROOT/resources/icons/okapi.ico" \
    -DCPACK_NSIS_INSTALLED_ICON_NAME=bin/okapi.exe \
    -DCPACK_NSIS_DISPLAY_NAME=Okapi \
    -DCPACK_NSIS_HELP_LINK=https://github.com/sschmidhuber/__REPOOKAPI__ \
    -DCPACK_NSIS_URL_INFO_ABOUT=https://github.com/sschmidhuber/__REPOOKAPI__ \
    -DCPACK_NSIS_CONTACT=https://github.com/sschmidhuber/__REPOOKAPI__ \
    -DCPACK_NSIS_MODIFY_PATH=ON

echo ">> Building"
cmake --build "$BUILD_DIR"

echo ">> Staging install tree and deploying the Qt runtime (windeployqt via wine)"
ZIP_ROOT="$BUILD_DIR/portable"
rm -rf "$ZIP_ROOT"
cmake --install "$BUILD_DIR" --prefix "$ZIP_ROOT/okapi"
[ -f "$ZIP_ROOT/okapi/bin/okapi.exe" ] || die "okapi.exe missing after install"

echo ">> Creating portable ZIP"
ZIP_FILE="$OUT_DIR/okapi-$VERSION-windows-x64.zip"
(cd "$ZIP_ROOT" && zip -qr "$ZIP_FILE" okapi)

echo ">> Creating NSIS installer with CPack"
(cd "$BUILD_DIR" && cpack -G NSIS64 -C Release -R "$VERSION")
EXE_SRC=""
for f in "$BUILD_DIR"/okapi-"$VERSION"-*.exe; do
    if [ -e "$f" ]; then EXE_SRC="$f"; break; fi
done
[ -n "$EXE_SRC" ] || die "CPack did not produce an EXE installer"
EXE_FILE="$OUT_DIR/okapi-$VERSION-windows-x64.exe"
cp "$EXE_SRC" "$EXE_FILE"

echo ">> Done:"
echo ">>   $EXE_FILE  (NSIS installer)"
echo ">>   $ZIP_FILE  (portable ZIP)"
echo ">> Both are unsigned; sign the .exe with signtool on Windows before distribution."
