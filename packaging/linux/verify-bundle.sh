#!/usr/bin/env bash
# Check that an assembled /opt bundle is self-contained: every shared library
# the application needs is either shipped inside the bundle or on the small
# allowlist of libraries that stay with the distribution (C/C++ runtime and the
# GL/EGL driver stack). The same check runs a smoke test of the installed
# binary with a cleaned environment, so libraries from the build host cannot
# mask a missing dependency.
#
# Usage:
#   packaging/linux/verify-bundle.sh DIR [--no-smoke] [--library-path DIR]...
#
# DIR is the bundle root, i.e. the staged /opt/okapi tree. --library-path adds a
# directory to the library search path of the smoke test; it is only needed when
# the C/C++ runtime and the GL driver stack live outside the default search path
# (for example in a sandbox that builds against an extracted sysroot).
set -euo pipefail

# Must stay in sync with SYSTEM_LIBRARY_PATTERN in bundle-qt.sh.
SYSTEM_LIBRARY_PATTERN='^(ld-linux[^/]*\.so[^/]*|libc\.so[^/]*|libm\.so[^/]*|libdl\.so[^/]*|libpthread\.so[^/]*|librt\.so[^/]*|libresolv\.so[^/]*|libutil\.so[^/]*|libanl\.so[^/]*|libstdc\+\+\.so[^/]*|libgcc_s\.so[^/]*|libGL\.so[^/]*|libGLX\.so[^/]*|libGLdispatch\.so[^/]*|libOpenGL\.so[^/]*|libEGL\.so[^/]*|libGLESv2\.so[^/]*|libgbm\.so[^/]*|libdrm\.so[^/]*|libcuda\.so[^/]*|libnvidia[^/]*)$'

die() {
    echo "!! $*" >&2
    exit 1
}

log() {
    echo ">> $*"
}

BUNDLE="${1:-}"
case "${1:-}" in
    -h|--help)
        awk 'NR > 1 { if (/^set -euo pipefail$/) exit; sub(/^# ?/, ""); print }' \
            "${BASH_SOURCE[0]}"
        exit 0
        ;;
esac
[ -n "$BUNDLE" ] || die "usage: verify-bundle.sh DIR [--no-smoke] [--library-path DIR]"
[ -d "$BUNDLE" ] || die "$BUNDLE is not a directory"
SMOKE=1
SMOKE_LIBRARY_PATH=""
shift
while [ $# -gt 0 ]; do
    case "$1" in
        --no-smoke) SMOKE=0 ;;
        --library-path) SMOKE_LIBRARY_PATH="${SMOKE_LIBRARY_PATH:+$SMOKE_LIBRARY_PATH:}${2:-}"; shift ;;
        *) die "unknown option: $1" ;;
    esac
    shift
done
command -v patchelf >/dev/null 2>&1 || die "patchelf is required (apt install patchelf / dnf install patchelf)"

BUNDLE="$(cd "$BUNDLE" && pwd)"
failures=0

fail() {
    echo "!! $*" >&2
    failures=$((failures + 1))
}

[ -x "$BUNDLE/bin/okapi" ] || die "$BUNDLE/bin/okapi missing"
[ -e "$BUNDLE/bin/qt.conf" ] || fail "$BUNDLE/bin/qt.conf missing"
[ -e "$BUNDLE/lib/libQt6Core.so.6" ] || fail "$BUNDLE/lib/libQt6Core.so.6 missing"
[ -e "$BUNDLE/plugins/platforms/libqxcb.so" ] || fail "xcb platform plugin missing"
[ -e "$BUNDLE/plugins/sqldrivers/libqsqlite.so" ] || fail "SQLite SQL driver plugin missing"

if [ -e "$BUNDLE/libexec/QtWebEngineProcess" ]; then
    [ -e "$BUNDLE/resources/qtwebengine_resources.pak" ] ||
        fail "Qt WebEngine payload resources/qtwebengine_resources.pak missing"
    # Builds that link the system ICU do not ship icudtl.dat.
    [ -e "$BUNDLE/resources/icudtl.dat" ] ||
        log "note: no resources/icudtl.dat, Qt WebEngine links its own ICU"
    [ -d "$BUNDLE/translations/qtwebengine_locales" ] ||
        fail "Qt WebEngine locales missing"
fi

rpath="$(patchelf --print-rpath "$BUNDLE/bin/okapi")"
[ "$rpath" = '$ORIGIN/../lib' ] || fail "bin/okapi RUNPATH is '$rpath', expected \$ORIGIN/../lib"

# Dependencies are read from the ELF headers instead of running ldd, so the
# result does not depend on the loader configuration of the build host.
external=()
elf_count=0
while IFS= read -r elf; do
    elf_count=$((elf_count + 1))
    while IFS= read -r soname; do
        [ -n "$soname" ] || continue
        [ -e "$BUNDLE/lib/$soname" ] && continue
        if [[ "$soname" =~ $SYSTEM_LIBRARY_PATTERN ]]; then
            external+=("$soname")
            continue
        fi
        fail "$(basename "$elf") needs $soname, which is neither bundled nor allowlisted"
    done < <(patchelf --print-needed "$elf" 2>/dev/null)
done < <(find "$BUNDLE/bin/okapi" "$BUNDLE/lib" "$BUNDLE/plugins" "$BUNDLE/libexec" \
    -type f \( -name '*.so' -o -name '*.so.*' -o -name 'okapi' -o -name 'QtWebEngineProcess' \) 2>/dev/null)

while IFS= read -r lib; do
    rpath="$(patchelf --print-rpath "$lib")"
    [ "$rpath" = '$ORIGIN' ] || fail "$(basename "$lib") RUNPATH is '$rpath', expected \$ORIGIN"
done < <(find "$BUNDLE/lib" -maxdepth 1 -name '*.so*' -type f)
while IFS= read -r plugin; do
    rpath="$(patchelf --print-rpath "$plugin")"
    [ "$rpath" = '$ORIGIN/../../lib' ] ||
        fail "$(basename "$plugin") RUNPATH is '$rpath', expected \$ORIGIN/../../lib"
done < <(find "$BUNDLE/plugins" -name '*.so' -type f)

log "Checked $elf_count ELF files"
if [ ${#external[@]} -gt 0 ]; then
    log "Libraries provided by the distribution:"
    printf '%s\n' "${external[@]}" | sed 's/^/     /' | sort -u
fi

if [ "$SMOKE" = 1 ]; then
    work="$(mktemp -d /tmp/okapi-verify.XXXXXX)"
    trap 'rm -rf "$work"' EXIT
    log "Smoke test with a cleaned environment"
    if ! env -i PATH=/usr/bin:/bin HOME="$work" XDG_DATA_HOME="$work/data" \
        XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache" \
        QT_QPA_PLATFORM=offscreen \
        ${SMOKE_LIBRARY_PATH:+LD_LIBRARY_PATH="$SMOKE_LIBRARY_PATH"} \
        "$BUNDLE/bin/okapi" --version >"$work/version.txt" 2>"$work/version.err"; then
        fail "okapi --version failed: $(head -n 3 "$work/version.err" | tr '\n' ' ')"
    else
        log "okapi --version: $(cat "$work/version.txt")"
    fi
    if ! env -i PATH=/usr/bin:/bin HOME="$work" XDG_DATA_HOME="$work/data" \
        XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache" \
        QT_QPA_PLATFORM=offscreen \
        ${SMOKE_LIBRARY_PATH:+LD_LIBRARY_PATH="$SMOKE_LIBRARY_PATH"} \
        "$BUNDLE/bin/okapi" chats >"$work/chats.txt" 2>"$work/chats.err"; then
        fail "okapi chats failed (SQLite plugin?): $(head -n 3 "$work/chats.err" | tr '\n' ' ')"
    else
        log "okapi chats: SQLite driver loaded"
    fi
fi

if [ "$failures" -gt 0 ]; then
    echo "!! $failures check(s) failed" >&2
    exit 1
fi
log "Bundle is self-contained: $BUNDLE"
