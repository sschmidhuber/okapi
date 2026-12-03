#!/usr/bin/env bash
# Build the Windows packages for okapi on Linux by cross-compiling for the
# MSVC ABI: clang-cl + lld-link (LLVM) compile against the MSVC/Windows SDK
# headers and libraries splatted by xwin, and link against the official
# Qt 6 for Windows (win64_msvc2022_64, fetched with aqtinstall). Qt's build
# tools (moc, rcc, uic, qmlimportscanner) are taken from a native host Qt
# (linux_gcc_64, same version) via QT_HOST_PATH, so the build itself needs
# no wine; wine is only used to run windeployqt.exe when deploying the Qt
# runtime. The NSIS installer is created by CPack with makensis, which runs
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
#   sudo apt-get install cmake ninja-build nsis zip wine64
#   sudo apt-get install clang-tools-19 lld llvm
#       # LLVM tools: clang-cl, lld-link, llvm-rc. Debian ships clang-cl only
#       # as clang-cl-<version> (in clang-tools-<version>, not in the clang
#       # metapackage); the script auto-detects the unversioned or highest
#       # versioned binary in PATH (override via CLANG_CL / LLD_LINK / LLVM_RC).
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
#   QT_HOST_DIR  existing Qt 6 linux_gcc_64 installation for the native host
#                tools (QT_HOST_PATH); by default installed into .qt-host/
#   QT_VERSION   Qt version to auto-install (default: 6.8.2, matches CI)
#   XWIN         path to the xwin binary (default: xwin from PATH)
#   XWIN_DIR     splat directory for the MSVC/Windows SDK (default: .xwin/,
#                created with `xwin splat` on first run)
#   OKAPI_WIN_DEPS_DIR
#                prefix with MSVC-built optional dependencies (poppler-cpp,
#                tesseract, libarchive, KF6SyntaxHighlighting; e.g. a vcpkg
#                x64-windows installed tree copied to this machine, or self
#                cross-built with clang-cl+xwin). pkg-config is scoped to
#                this prefix only, and DLLs from <prefix>/bin are bundled
#                into the package. Unset = features off, like the native
#                Windows builds.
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
DEPS_DIR="${OKAPI_WIN_DEPS_DIR:-}"

die() { echo "!! $*" >&2; exit 1; }
require() { command -v "$1" >/dev/null 2>&1 || die "required tool '$1' not found: $2"; }

require cmake "sudo apt-get install cmake"
require ninja "sudo apt-get install ninja-build"
require makensis "sudo apt-get install nsis (CPack's NSIS generator runs makensis on Linux)"
require zip "sudo apt-get install zip"

# Resolve an LLVM tool that Debian ships with a version suffix (clang-cl-19,
# lld-link-14, llvm-rc-18, ...): prefer the unversioned name, else the highest
# <name>-<version> found in PATH. Prints the resolved path (empty if missing).
find_tool() {
    local name="$1" dir f ver best="" best_ver=-1
    if command -v "$name" >/dev/null 2>&1; then
        command -v "$name"
        return 0
    fi
    local IFS=:
    for dir in $PATH; do
        for f in "$dir/$name"-[0-9]*; do
            [ -x "$f" ] || continue
            ver="${f##*-}"
            case "$ver" in ''|*[!0-9]*) continue ;; esac
            if [ "$ver" -gt "$best_ver" ]; then
                best="$f"; best_ver="$ver"
            fi
        done
    done
    [ -n "$best" ] && printf '%s\n' "$best"
    return 0
}

CLANG_CL="${CLANG_CL:-$(find_tool clang-cl)}"
[ -n "$CLANG_CL" ] || die "clang-cl not found: Debian ships it as clang-cl-<version> in clang-tools-<version>, e.g. sudo apt-get install clang-tools-19 (or install clang lld llvm)"
LLD_LINK="${LLD_LINK:-$(find_tool lld-link)}"
[ -n "$LLD_LINK" ] || die "lld-link not found: sudo apt-get install lld (Debian alternative: lld-<version>, e.g. lld-19)"
LLVM_RC="${LLVM_RC:-$(find_tool llvm-rc)}"
[ -n "$LLVM_RC" ] || die "llvm-rc not found: sudo apt-get install llvm (Debian alternative: llvm-<version>, e.g. llvm-19)"

# Resolve aqtinstall once (used to fetch both Qt installations below).
ensure_aqt() {
    [ -n "${AQT_CMD_SET:-}" ] && return 0
    if command -v aqt >/dev/null 2>&1; then
        AQT=(aqt)
    elif python3 -m aqt version >/dev/null 2>&1; then
        AQT=(python3 -m aqt)
    else
        die "aqtinstall not found: pip install aqtinstall (needed once to download Qt)"
    fi
    AQT_CMD_SET=1
}

WINE_BIN="$(command -v wine || command -v wine64 || true)"
[ -n "$WINE_BIN" ] || die "wine not found: sudo apt-get install wine64 (needed to run windeployqt.exe during install/CPack)"
export WINEDEBUG=-all
if [ ! -d "${WINEPREFIX:-$HOME/.wine}" ]; then
    "$WINE_BIN" wineboot --init >/dev/null 2>&1 || true
fi

mkdir -p "$OUT_DIR"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"

# --- xwin: MSVC + Windows SDK headers and libraries --------------------------
# The splat must include the debug CRT libs (msvcrtd.lib & co.): CMake's
# compiler test links with the debug runtime (-MDd) and fails with
# "could not open 'msvcrtd.lib'" when they are missing, so splat with
# --include-debug-libs and remember that via a marker file.
xwin_splat_done() {
    [ -d "$XWIN_DIR/crt/include" ] && [ -d "$XWIN_DIR/sdk/lib/um/x86_64" ] || return 1
    [ -f "$XWIN_DIR/.okapi-splat-done" ] && return 0
    [ -f "$XWIN_DIR/crt/lib/x86_64/msvcrtd.lib" ]
}
if ! xwin_splat_done; then
    XWIN_BIN="${XWIN:-$(command -v xwin || true)}"
    [ -n "$XWIN_BIN" ] || die "xwin not found: cargo install xwin --locked, or download a release from https://github.com/Jake-Shadle/xwin/releases"
    echo ">> Splatting MSVC + Windows SDK into $XWIN_DIR (one-time download)"
    # Only pass --include-debug-libs when the installed xwin supports the flag.
    SPLAT_EXTRA=()
    if "$XWIN_BIN" splat --help 2>&1 | grep -q -- '--include-debug-libs'; then
        SPLAT_EXTRA+=(--include-debug-libs)
    fi
    # Newer xwin releases parse XWIN_ACCEPT_LICENSE/--accept-license as a
    # strict bool (only true/false, not 1), so default to "true".
    XWIN_ACCEPT_LICENSE="${XWIN_ACCEPT_LICENSE:-true}" "$XWIN_BIN" --cache-dir "$REPO_ROOT/.xwin-cache" splat "${SPLAT_EXTRA[@]}" --output "$XWIN_DIR"
    touch "$XWIN_DIR/.okapi-splat-done"
fi

# lld-link (and llvm-lib) also search the LIB env var (';'-separated, like
# link.exe, on every platform) - export it as a safety net in addition to
# the /LIBPATH flags in the toolchain file below.
export LIB="$XWIN_DIR/crt/lib/x86_64;$XWIN_DIR/sdk/lib/um/x86_64;$XWIN_DIR/sdk/lib/ucrt/x86_64"

# --- Qt for Windows (MSVC) ----------------------------------------------------
QT_WIN_DIR="${QT_WIN_DIR:-}"
if [ -z "$QT_WIN_DIR" ]; then
    QT_WIN_DIR="$QT_CACHE_DIR/$QT_VERSION/$QT_ARCH_DIR"
    if [ ! -d "$QT_WIN_DIR/lib/cmake/Qt6" ]; then
        ensure_aqt
        echo ">> Installing Qt $QT_VERSION ($QT_ARCH) into $QT_CACHE_DIR (one-time download)"
        # Some packages move between the base archives and -m modules across
        # Qt versions (qtdeclarative/qtsvg ship in the base archives for
        # win64_msvc2022_64 in Qt 6.8 and must NOT be passed via -m, aqt then
        # fails with "packages not found"), so query the available modules
        # and pass only the ones that actually exist.
        WANTED_MODULES="qtmultimedia qtwebsockets qtwebengine qtwebchannel qtpositioning qtdeclarative qtsvg"
        MODULES=()
        if AVAILABLE="$("${AQT[@]}" list-qt windows desktop --modules "$QT_VERSION" "$QT_ARCH" 2>/dev/null)"; then
            AVAILABLE=" $(printf '%s' "$AVAILABLE" | tr '[:space:]' ' ') "
            for m in $WANTED_MODULES; do
                case "$AVAILABLE" in *" $m "*) MODULES+=("$m") ;; esac
            done
        else
            read -ra MODULES <<< "$WANTED_MODULES"
        fi
        echo ">> aqt modules: ${MODULES[*]:-<none, base archives only>}"
        if [ "${#MODULES[@]}" -gt 0 ]; then
            "${AQT[@]}" install-qt windows desktop "$QT_VERSION" "$QT_ARCH" \
                --outputdir "$QT_CACHE_DIR" -m "${MODULES[@]}"
        else
            "${AQT[@]}" install-qt windows desktop "$QT_VERSION" "$QT_ARCH" \
                --outputdir "$QT_CACHE_DIR"
        fi
    fi
fi
[ -d "$QT_WIN_DIR/lib/cmake/Qt6" ] || die "no Qt6 found under $QT_WIN_DIR (set QT_WIN_DIR to a Qt 6 $QT_ARCH installation)"

# --- Host Qt (linux_gcc_64, same version) for native build tools -------------
# Qt's CMake macros invoke moc/rcc/uic/qmlimportscanner via their raw path,
# which bypasses CMAKE_CROSSCOMPILING_EMULATOR, so the Windows .exe tools fail
# with "permission denied" on Linux. QT_HOST_PATH points Qt at a native host
# Qt whose tools run directly, so the build itself needs no wine. The base
# archives already contain qtdeclarative (qmlimportscanner), so no extra
# modules are needed for the host Qt.
QT_HOST_CACHE_DIR="$REPO_ROOT/.qt-host"
QT_HOST_DIR="${QT_HOST_DIR:-}"
if [ -z "$QT_HOST_DIR" ]; then
    QT_HOST_DIR="$QT_HOST_CACHE_DIR/$QT_VERSION/gcc_64"
    if [ ! -d "$QT_HOST_DIR/lib/cmake/Qt6" ]; then
        ensure_aqt
        echo ">> Installing host Qt $QT_VERSION (linux_gcc_64) into $QT_HOST_CACHE_DIR (one-time download)"
        "${AQT[@]}" install-qt linux desktop "$QT_VERSION" linux_gcc_64 --outputdir "$QT_HOST_CACHE_DIR"
    fi
fi
[ -d "$QT_HOST_DIR/lib/cmake/Qt6" ] || die "no Qt6 found under $QT_HOST_DIR (set QT_HOST_DIR to a Qt 6 linux_gcc_64 installation)"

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
# wine's Z: drive mapping so windeployqt.exe accepts them.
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
# Optional dependency prefix (OKAPI_WIN_DEPS_DIR) joins the search roots so
# find_package()/pkg-config see the cross-built deps.
ROOT_PATHS="\"$XWIN_DIR\" \"$QT_WIN_DIR\""
if [ -n "$DEPS_DIR" ]; then
    [ -d "$DEPS_DIR" ] || die "OKAPI_WIN_DEPS_DIR '$DEPS_DIR' does not exist"
    ROOT_PATHS="$ROOT_PATHS \"$DEPS_DIR\""
fi
cat > "$TOOLCHAIN" <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)
set(CMAKE_C_COMPILER "$CLANG_CL")
set(CMAKE_CXX_COMPILER "$CLANG_CL")
set(CMAKE_LINKER "$LLD_LINK")
set(CMAKE_RC_COMPILER "$LLVM_RC")
# No cross-emulator needed: the Qt build tools come from the native host Qt
# via QT_HOST_PATH (passed on the cmake command line), and no target binary
# is executed during configure/build.
set(CMAKE_C_FLAGS_INIT "--target=x86_64-pc-windows-msvc -fuse-ld=lld-link $IMSVC_FLAGS")
set(CMAKE_CXX_FLAGS_INIT "--target=x86_64-pc-windows-msvc -fuse-ld=lld-link $IMSVC_FLAGS")
set(CMAKE_EXE_LINKER_FLAGS_INIT "$LIBPATH_FLAGS")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "$LIBPATH_FLAGS")
# MODULE libraries (e.g. the Qt Designer plugin) link via
# CMAKE_MODULE_LINKER_FLAGS, so they need the flags too - without them
# lld-link cannot find kernel32.lib & co. ("could not open 'kernel32.lib'").
set(CMAKE_MODULE_LINKER_FLAGS_INIT "$LIBPATH_FLAGS")
set(CMAKE_FIND_ROOT_PATH $ROOT_PATHS)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF

echo ">> Configuring okapi $VERSION (clang-cl cross-build against Qt $QT_VERSION $QT_ARCH)"
PREFIX_PATHS="$QT_WIN_DIR"
CMAKE_EXTRA_ARGS=()
if [ -n "$DEPS_DIR" ]; then
    # Optional deps from a prefix: let CMake/pkg-config see them, but scope
    # pkg-config to the prefix only so no host (Linux) .pc files leak into
    # the cross build. DLLs from <prefix>/bin are bundled via
    # OKAPI_WIN_DEPS_BIN (see CMakeLists.txt).
    PREFIX_PATHS="$PREFIX_PATHS;$DEPS_DIR"
    CMAKE_EXTRA_ARGS+=(-DOKAPI_WIN_DEPS_BIN="$DEPS_DIR/bin")
    export PKG_CONFIG_PATH=
    export PKG_CONFIG_LIBDIR="$DEPS_DIR/lib/pkgconfig:$DEPS_DIR/share/pkgconfig"
    echo ">> Optional dependencies from $DEPS_DIR (pkg-config scoped to it, bin/*.dll bundled)"
else
    # Without a deps prefix the optional attachment-extraction deps
    # (poppler-cpp, tesseract, libarchive) stay off: on the Linux host,
    # pkg-config would find the Linux packages and leak host paths
    # (-I/usr/include -> glibc headers) into the Windows compile. This
    # matches the native Windows PowerShell builds.
    CMAKE_EXTRA_ARGS+=(-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON)
fi
cmake -B "$BUILD_DIR" -S "$REPO_ROOT" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DOKAPI_BUILD_TESTS=OFF \
    "${CMAKE_EXTRA_ARGS[@]}" \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_PREFIX_PATH="$PREFIX_PATHS" \
    -DQT_HOST_PATH="$QT_HOST_DIR" \
    -DQT_HOST_PATH_CMAKE_DIR="$QT_HOST_DIR/lib/cmake" \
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
