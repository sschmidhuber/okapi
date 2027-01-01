#!/usr/bin/env bash
# Bundle the Qt runtime that okapi was built against into a staging tree, so
# that the resulting DEB/RPM packages can be installed under /opt/okapi and run
# without any Qt package of the distribution.
#
# The staging directory is the tree that becomes /opt/okapi at install time. It
# must already contain bin/okapi (that is, `cmake --install --prefix
# /opt/okapi` into the staging root). This script then adds:
#
#   lib/                Qt modules and their non-system dependencies
#   plugins/            platform, SQL, image format, TLS and multimedia plugins
#   libexec/            QtWebEngineProcess
#   resources/          Qt WebEngine resources (ICU data, .pak files)
#   translations/       Qt WebEngine locales
#   bin/qt.conf         relocatable Qt paths
#   share/licenses/     license texts of the bundled Qt libraries
#
# Every bundled ELF file gets a relative RPATH ($ORIGIN based), so the tree can
# be moved or installed under any prefix.
#
# Usage:
#   packaging/linux/bundle-qt.sh --staging DIR --qmake PATH
#   packaging/linux/bundle-qt.sh --staging DIR --qt-prefix DIR
#   packaging/linux/bundle-qt.sh --staging DIR --cmake-cache CMakeCache.txt
#
# --qmake is the qmake6/qmake binary of the Qt installation to bundle;
# --qt-prefix locates that binary under DIR/bin; --cmake-cache reads Qt6_DIR
# from the build's CMakeCache.txt. All of them are used to query the Qt
# directory layout, which differs between distributions (lib vs lib64). Without
# any of them qmake6/qmake from PATH is used.
#
# The libraries that stay on the system (C/C++ runtime, GL/EGL driver stack) are
# listed in SYSTEM_LIBRARY_PATTERN; verify-bundle.sh checks the same list.
set -euo pipefail

# Libraries deliberately left to the distribution: the C/C++ runtime and the
# graphics driver stack, which must match the running kernel and GPU driver.
SYSTEM_LIBRARY_PATTERN='^(ld-linux[^/]*\.so[^/]*|libc\.so[^/]*|libm\.so[^/]*|libdl\.so[^/]*|libpthread\.so[^/]*|librt\.so[^/]*|libresolv\.so[^/]*|libutil\.so[^/]*|libanl\.so[^/]*|libstdc\+\+\.so[^/]*|libgcc_s\.so[^/]*|libGL\.so[^/]*|libGLX\.so[^/]*|libGLdispatch\.so[^/]*|libOpenGL\.so[^/]*|libEGL\.so[^/]*|libGLESv2\.so[^/]*|libgbm\.so[^/]*|libdrm\.so[^/]*|libcuda\.so[^/]*|libnvidia[^/]*)$'

# Qt plugin directories that are copied as a whole. Designer, help, QML tooling
# and the QML position plugin are not used by the application.
QT_PLUGIN_DIRS=(
    platforms
    platforminputcontexts
    platformthemes
    imageformats
    iconengines
    generic
    sqldrivers
    tls
    multimedia
    networkinformation
    egldeviceintegrations
    xcbglintegrations
    wayland-decoration-client
    wayland-graphics-integration-client
    wayland-shell-integration
)

# Plugins that would drag in libraries the bundle does not ship.
QT_PLUGIN_EXCLUDES=(libqgtk3.so libqsqlmimer.so libqsqlmysql.so libqsqlodbc.so libqsqlpsql.so)

STAGING=""
QMAKE=""
QT_PREFIX=""
CMAKE_CACHE=""

die() {
    echo "!! $*" >&2
    exit 1
}

log() {
    echo ">> $*"
}

usage() {
    cat >&2 <<'EOF'
Usage: packaging/linux/bundle-qt.sh --staging DIR --qmake PATH
       packaging/linux/bundle-qt.sh --staging DIR --qt-prefix DIR

  --staging DIR      install tree that becomes /opt/okapi (must contain bin/okapi)
  --qmake PATH       qmake6/qmake of the Qt installation to bundle
  --qt-prefix DIR    Qt installation prefix (qmake is taken from DIR/bin)
  --cmake-cache FILE CMakeCache.txt of the build (qmake is derived from Qt6_DIR)
EOF
    exit "${1:-1}"
}

while [ $# -gt 0 ]; do
    case "$1" in
        --staging) STAGING="${2:-}"; shift 2 ;;
        --qmake) QMAKE="${2:-}"; shift 2 ;;
        --qt-prefix) QT_PREFIX="${2:-}"; shift 2 ;;
        --cmake-cache) CMAKE_CACHE="${2:-}"; shift 2 ;;
        -h|--help) usage 0 ;;
        *) usage ;;
    esac
done

[ -n "$STAGING" ] || die "--staging is required"
[ -x "$STAGING/bin/okapi" ] || die "$STAGING/bin/okapi not found; run cmake --install first"

if [ -z "$QMAKE" ] && [ -n "$QT_PREFIX" ]; then
    for candidate in "$QT_PREFIX/bin/qmake6" "$QT_PREFIX/bin/qmake"; do
        if [ -x "$candidate" ]; then
            QMAKE="$candidate"
            break
        fi
    done
fi
if [ -z "$QMAKE" ] && [ -n "$CMAKE_CACHE" ] && [ -f "$CMAKE_CACHE" ]; then
    # Qt6_DIR is <prefix>/lib[64][/<multiarch>]/cmake/Qt6, so walk up until a
    # Qt/bin directory shows up. This covers lib64 layouts as well as Debian's
    # /usr/lib/<triplet>/cmake/Qt6.
    qt_dir="$(sed -n 's/^Qt6_DIR:PATH=//p' "$CMAKE_CACHE" | head -n 1)"
    search="$qt_dir"
    while [ -n "$search" ] && [ "$search" != "/" ] && [ "$search" != "." ]; do
        for candidate in "$search/bin/qmake6" "$search/bin/qmake"; do
            if [ -x "$candidate" ]; then
                QMAKE="$candidate"
                break 2
            fi
        done
        search="$(dirname "$search")"
    done
fi
if [ -z "$QMAKE" ]; then
    QMAKE="$(command -v qmake6 || command -v qmake || true)"
fi
if [ -z "$QMAKE" ]; then
    # Distributions that keep qmake outside of the binary directory.
    for candidate in /usr/lib/qt6/bin/qmake6 /usr/lib64/qt6/bin/qmake \
        /usr/lib/qt6/bin/qmake /usr/lib64/qt6/bin/qmake6 \
        /usr/lib/x86_64-linux-gnu/qt6/bin/qmake6; do
        if [ -x "$candidate" ]; then
            QMAKE="$candidate"
            break
        fi
    done
fi
[ -n "$QMAKE" ] && [ -x "$QMAKE" ] || die "no qmake/qmake6 found; pass --qmake or --qt-prefix"
command -v patchelf >/dev/null 2>&1 || die "patchelf is required (apt install patchelf / dnf install patchelf)"

qt_query() {
    "$QMAKE" -query "$1"
}

QT_VERSION="$(qt_query QT_VERSION)"
QT_INSTALL_LIBS="$(qt_query QT_INSTALL_LIBS)"
QT_INSTALL_PLUGINS="$(qt_query QT_INSTALL_PLUGINS)"
QT_INSTALL_LIBEXECS="$(qt_query QT_INSTALL_LIBEXECS)"
QT_INSTALL_DATA="$(qt_query QT_INSTALL_DATA)"
QT_INSTALL_TRANSLATIONS="$(qt_query QT_INSTALL_TRANSLATIONS)"
QT_INSTALL_PREFIX="$(qt_query QT_INSTALL_PREFIX)"

[ -e "$QT_INSTALL_LIBS/libQt6Core.so.6" ] || die "libQt6Core.so.6 not found under $QT_INSTALL_LIBS"
log "Bundling Qt $QT_VERSION from $QT_INSTALL_PREFIX"

mkdir -p "$STAGING/lib" "$STAGING/plugins" "$STAGING/libexec" \
    "$STAGING/resources" "$STAGING/translations"

for dir in "${QT_PLUGIN_DIRS[@]}"; do
    [ -d "$QT_INSTALL_PLUGINS/$dir" ] || continue
    mkdir -p "$STAGING/plugins/$dir"
    for plugin in "$QT_INSTALL_PLUGINS/$dir"/*.so; do
        [ -e "$plugin" ] || continue
        excluded=
        for name in "${QT_PLUGIN_EXCLUDES[@]}"; do
            [ "$(basename "$plugin")" = "$name" ] && excluded=1
        done
        [ -n "$excluded" ] || cp -a "$plugin" "$STAGING/plugins/$dir/"
    done
done

# Distributions disagree on where Qt WebEngine installs its resources
# (share/qt6/resources, lib64/qt6/resources, ...), so probe the usual places and
# fall back to a shallow search of the Qt prefix. The probe key is the Chromium
# resource pak: builds that link the system ICU ship no icudtl.dat.
find_webengine_resources() {
    local candidate found
    for candidate in \
        "$QT_INSTALL_DATA/resources" \
        "$QT_INSTALL_LIBS/qt6/resources" \
        "$QT_INSTALL_LIBS/resources" \
        "$QT_INSTALL_PREFIX/resources" \
        "$QT_INSTALL_LIBEXECS/../resources"; do
        if [ -f "$candidate/qtwebengine_resources.pak" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    found="$(find "$QT_INSTALL_PREFIX" -maxdepth 6 \
        -name qtwebengine_resources.pak -print -quit 2>/dev/null)"
    [ -n "$found" ] || return 1
    dirname "$found"
}

find_webengine_locales() {
    local candidate found
    for candidate in \
        "$QT_INSTALL_TRANSLATIONS/qtwebengine_locales" \
        "$QT_INSTALL_DATA/translations/qtwebengine_locales" \
        "$QT_INSTALL_LIBS/qt6/translations/qtwebengine_locales"; do
        if [ -d "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    found="$(find "$QT_INSTALL_PREFIX" -maxdepth 5 -type d -name qtwebengine_locales -print -quit 2>/dev/null)"
    [ -n "$found" ] || return 1
    printf '%s\n' "$found"
}

if [ -e "$QT_INSTALL_LIBEXECS/QtWebEngineProcess" ]; then
    cp -a "$QT_INSTALL_LIBEXECS/QtWebEngineProcess" "$STAGING/libexec/"
    if resources="$(find_webengine_resources)"; then
        log "Qt WebEngine resources from $resources"
        cp -a "$resources/." "$STAGING/resources/"
    else
        log "WARNING: Qt WebEngine resources not found below $QT_INSTALL_PREFIX"
    fi
    if locales="$(find_webengine_locales)"; then
        log "Qt WebEngine locales from $locales"
        cp -a "$locales" "$STAGING/translations/"
    else
        log "WARNING: Qt WebEngine locales not found below $QT_INSTALL_PREFIX"
    fi
else
    log "QtWebEngine not part of the Qt installation, skipping its payload"
fi

for language in de fr es zh_CN ja hi pt it nl hr tr; do
    catalog="$QT_INSTALL_TRANSLATIONS/qtbase_$language.qm"
    if [ -f "$catalog" ]; then
        cp -a "$catalog" "$STAGING/translations/"
    fi
done

declare -A bundled=()
declare -A system_libraries=()

worklist=("$STAGING/bin/okapi")
[ -e "$STAGING/libexec/QtWebEngineProcess" ] && worklist+=("$STAGING/libexec/QtWebEngineProcess")
while IFS= read -r plugin; do
    worklist+=("$plugin")
done < <(find "$STAGING/plugins" -name '*.so')

log "Resolving dependencies of ${#worklist[@]} binaries and plugins"
unresolved=()
index=0
while [ "$index" -lt "${#worklist[@]}" ]; do
    current="${worklist[$index]}"
    index=$((index + 1))
    while read -r soname path; do
        [ -n "$path" ] || continue
        if [[ "$(basename "$path")" =~ $SYSTEM_LIBRARY_PATTERN ]]; then
            system_libraries["$soname"]="$path"
            continue
        fi
        [ -n "${bundled["$soname"]:-}" ] && continue
        bundled["$soname"]="$path"
        if [ ! -e "$STAGING/lib/$soname" ]; then
            # -L: ldd reports the soname symlink, the link needs the real file.
            cp -Lp "$path" "$STAGING/lib/$soname"
        fi
        worklist+=("$STAGING/lib/$soname")
    done < <(LD_LIBRARY_PATH="$QT_INSTALL_LIBS${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
        ldd "$current" 2>/dev/null | awk '/=> \//{print $1" "$3}')

    # A dependency that is neither bundled nor allowlisted would break at run
    # time on a machine that does not have it: fail here instead of shipping an
    # incomplete bundle.
    while IFS= read -r soname; do
        [ -n "$soname" ] || continue
        [ -e "$STAGING/lib/$soname" ] && continue
        [[ "$soname" =~ $SYSTEM_LIBRARY_PATTERN ]] && continue
        unresolved+=("$soname (needed by $(basename "$current"))")
    done < <(patchelf --print-needed "$current" 2>/dev/null)
done

if [ ${#unresolved[@]} -gt 0 ]; then
    echo "!! These dependencies are neither bundled nor allowlisted as system libraries:" >&2
    printf '   %s\n' "${unresolved[@]}" | sort -u >&2
    echo "!! Install the packages providing them before bundling." >&2
    exit 1
fi

log "Bundled ${#bundled[@]} libraries, ${#system_libraries[@]} left to the system"

patchelf --set-rpath '$ORIGIN/../lib' "$STAGING/bin/okapi"
[ -e "$STAGING/libexec/QtWebEngineProcess" ] &&
    patchelf --set-rpath '$ORIGIN/../lib' "$STAGING/libexec/QtWebEngineProcess"
while IFS= read -r lib; do
    patchelf --set-rpath '$ORIGIN' "$lib"
done < <(find "$STAGING/lib" -maxdepth 1 -name '*.so*')
while IFS= read -r plugin; do
    patchelf --set-rpath '$ORIGIN/../../lib' "$plugin"
done < <(find "$STAGING/plugins" -name '*.so')

cat > "$STAGING/bin/qt.conf" <<'EOF'
[Paths]
Prefix=..
Plugins=plugins
LibraryExecutables=libexec
Translations=translations
EOF

mkdir -p "$STAGING/share/licenses/qt6"
if [ -d "$QT_INSTALL_PREFIX/LICENSES" ]; then
    cp -a "$QT_INSTALL_PREFIX/LICENSES/." "$STAGING/share/licenses/qt6/"
elif [ -f "$QT_INSTALL_PREFIX/LICENSE.LGPL3" ]; then
    cp -a "$QT_INSTALL_PREFIX"/LICENSE.* "$STAGING/share/licenses/qt6/"
fi

{
    echo "Private Qt $QT_VERSION bundled from $QT_INSTALL_PREFIX"
    echo
    echo "Libraries left to the distribution:"
    if [ ${#system_libraries[@]} -gt 0 ]; then
        for soname in "${!system_libraries[@]}"; do
            echo "  $soname"
        done | sort
    fi
} > "$STAGING/share/bundled-system-libraries.txt"

log "Bundle assembled in $STAGING"
