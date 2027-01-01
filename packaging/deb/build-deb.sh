#!/usr/bin/env bash
# Build an installable DEB package for okapi.
#
# Two variants are available:
#
#   --distro (default)  Installed under /usr, links against the Qt 6 packages of
#                       the distribution and resolves Depends with
#                       dpkg-shlibdeps. This is the variant a Debian/Ubuntu
#                       repository can ship (policy forbids bundling Qt), so it
#                       depends on the Qt package names of the release it is
#                       built on (e.g. libqt6core6t64 on trixie/noble).
#
#   --bundled           Installed under /opt/okapi with a private copy of the Qt
#                       installation okapi was built against (see
#                       packaging/linux/bundle-qt.sh). Depends is a short static
#                       list of C/C++ runtime and GL driver packages, so the
#                       package runs on every Debian/Ubuntu release that is not
#                       older than the build host. Cannot be shipped in the
#                       distribution repositories.
#
# Requirements (Debian / Ubuntu):
#   sudo apt-get install build-essential cmake ninja-build qt6-base-dev \
#     qt6-base-dev-tools qt6-linguist-tools qt6-multimedia-dev qt6-websockets-dev qt6-webengine-dev \
#     qt6-webchannel-dev qt6-svg-dev libqt6sql6-sqlite libgl-dev dpkg-dev fakeroot
#   # --bundled additionally needs patchelf and the optional feature libraries:
#   sudo apt-get install patchelf libpoppler-cpp-dev libtesseract-dev libarchive-dev libqalculate-dev
#   (libqalculate-dev enables the built-in mathematics tools; the runtime
#   dependency is resolved automatically via dpkg-shlibdeps)
#
# Usage:
#   packaging/deb/build-deb.sh [version] [output-directory] [--distro|--bundled]
#
# Example:
#   packaging/deb/build-deb.sh 0.1.0 dist --bundled
#
# If no version is given, a date-based version (YYYY.MM.DD) is used.
#
# Produces: <output-directory>/okapi_<version>-1_<arch>.deb           (--distro)
#           <output-directory>/okapi-bundled_<version>-1_<arch>.deb   (--bundled)
#
# Both DEBs are unsigned (no dpkg-sig / debsign step). Signing a .deb for
# repository distribution requires a GPG key; a plain unsigned .deb installs
# fine with:  sudo apt install ./okapi_<version>-1_<arch>.deb
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VARIANT="distro"
VERSION=""
OUT_DIR=""
POSITIONAL=()

for arg in "$@"; do
    case "$arg" in
        --distro) VARIANT="distro" ;;
        --bundled) VARIANT="bundled" ;;
        -h|--help)
            awk 'NR > 1 { if (/^set -euo pipefail$/) exit; sub(/^# ?/, ""); print }' \
                "${BASH_SOURCE[0]}"
            exit 0
            ;;
        -*)
            echo "!! unknown option: $arg" >&2
            exit 1
            ;;
        *) POSITIONAL+=("$arg") ;;
    esac
done

VERSION="${POSITIONAL[0]:-$(date -u +%Y.%m.%d)}"
OUT_DIR="${POSITIONAL[1]:-$REPO_ROOT/dist}"
ARCH="$(dpkg --print-architecture)"
PKG_DIR="$(mktemp -d /tmp/okapi-deb.XXXXXX)"
trap 'rm -rf "$PKG_DIR"' EXIT

if [ "$VARIANT" = "bundled" ]; then
    PKG_NAME="okapi-bundled"
    PREFIX="/opt/okapi"
    CONFLICTS="okapi"
else
    PKG_NAME="okapi"
    PREFIX="/usr"
    CONFLICTS="okapi-bundled"
fi

STAGE="$PKG_DIR/$PKG_NAME-$VERSION"
DEBIAN="$STAGE/DEBIAN"
BUILD="$PKG_DIR/build"
mkdir -p "$OUT_DIR" "$DEBIAN"

echo ">> Building $PKG_NAME $VERSION ($VARIANT variant, prefix $PREFIX)"
# The Qt Designer widget plugin is a development aid and does not belong in a
# package: it would be an unpackaged file in the RPM and dead weight in /opt.
CMAKE_ARGS=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DOKAPI_BUILD_TESTS=OFF
    -DOKAPI_BUILD_DESIGNER=OFF -DOKAPI_VERSION="$VERSION")
if [ "$VARIANT" = "bundled" ]; then
    # Bundled features are pinned: a missing -devel package fails the build
    # instead of silently shipping a package with fewer features than the RPM.
    # KSyntaxHighlighting stays off, it would pull the KF6 stack into /opt.
    CMAKE_ARGS+=(
        -DOKAPI_WITH_POPPLER=ON
        -DOKAPI_WITH_TESSERACT=ON
        -DOKAPI_WITH_LIBARCHIVE=ON
        -DOKAPI_WITH_KSYNTAXHIGHLIGHTING=OFF
    )
fi
if [ -n "${CMAKE_PREFIX_PATH:-}" ]; then
    CMAKE_ARGS+=(-DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH")
fi
if [ -n "${CMAKE_LIBRARY_PATH:-}" ]; then
    CMAKE_ARGS+=(-DCMAKE_LIBRARY_PATH="$CMAKE_LIBRARY_PATH")
fi
if [ -n "${CMAKE_INCLUDE_PATH:-}" ]; then
    CMAKE_ARGS+=(-DCMAKE_INCLUDE_PATH="$CMAKE_INCLUDE_PATH")
fi
cmake -B "$BUILD" -S "$REPO_ROOT" "${CMAKE_ARGS[@]}"
cmake --build "$BUILD"
cli_version="$(QT_QPA_PLATFORM=offscreen "$BUILD/src/okapi" --version)"
if [ "$cli_version" != "okapi $VERSION" ]; then
    echo "!! okapi --version reports '$cli_version', expected 'okapi $VERSION'" >&2
    exit 1
fi

echo ">> Staging install tree"
DESTDIR="$STAGE" cmake --install "$BUILD" --prefix "$PREFIX"

if [ "$VARIANT" = "bundled" ]; then
    BUNDLE="$STAGE$PREFIX"
    # Desktop entry, icons and AppStream metadata have to live in /usr/share so
    # that menus and software centers find them; only the application itself
    # stays in /opt/okapi. The CLI is reachable through a symlink in /usr/bin.
    mkdir -p "$STAGE/usr/share" "$STAGE/usr/bin"
    for dir in applications icons metainfo; do
        if [ -d "$BUNDLE/share/$dir" ]; then
            mv "$BUNDLE/share/$dir" "$STAGE/usr/share/"
        fi
    done
    ln -s "../../../opt/okapi/bin/okapi" "$STAGE/usr/bin/okapi"

    echo ">> Bundling the Qt installation okapi was built against"
    "$REPO_ROOT/packaging/linux/bundle-qt.sh" \
        --staging "$BUNDLE" --cmake-cache "$BUILD/CMakeCache.txt"

    echo ">> Verifying the bundle is self-contained"
    VERIFY_ARGS=()
    if [ -n "${OKAPI_VERIFY_LIBRARY_PATH:-}" ]; then
        VERIFY_ARGS+=(--library-path "$OKAPI_VERIFY_LIBRARY_PATH")
    fi
    "$REPO_ROOT/packaging/linux/verify-bundle.sh" "$BUNDLE" "${VERIFY_ARGS[@]}"
fi

if [ "$VARIANT" = "distro" ]; then
    # Resolve runtime dependencies from the staged binaries with dpkg-shlibdeps
    # so the package names match the Debian/Ubuntu release the build runs on
    # (e.g. libqt6core6t64 on trixie/noble). qt6-base is not a Debian package.
    resolve_deps_shlibdeps() {
        local out
        if ! out="$(dpkg-shlibdeps -O --ignore-missing-info "$STAGE/usr/bin/okapi" 2>&1)"; then
            echo "!! dpkg-shlibdeps failed, falling back to ldd-based dependency scan:" >&2
            printf '%s\n' "$out" >&2
            return 1
        fi
        printf '%s\n' "$out" | sed -n 's/^shlibs:Depends=//p' | sed 's/,$//'
    }

    resolve_deps_ldd() {
        local lib pkg seen="\n" deps=""
        while IFS= read -r lib; do
            pkg="$(dpkg -S "$lib" 2>/dev/null | sed 's/: .*//; q' || true)"
            [ -n "$pkg" ] || continue
            case "$seen" in
                *"\n$pkg\n"*) continue ;;
            esac
            seen="$seen\n$pkg\n"
            deps="${deps:+$deps, }$pkg"
        done < <(ldd "$STAGE/usr/bin/okapi" 2>/dev/null | sed -n 's/.*=> \(\/.*\) (.*/\1/p')
        printf '%s\n' "$deps"
    }

    DEPS=""
    if command -v dpkg-shlibdeps >/dev/null 2>&1; then
        DEPS="$(resolve_deps_shlibdeps || true)"
    fi
    if [ -z "$DEPS" ]; then
        echo ">> Resolving dependencies via ldd + dpkg -S" >&2
        DEPS="$(resolve_deps_ldd)"
    fi
    if [ -z "$DEPS" ]; then
        echo "!! Could not resolve runtime dependencies, using hardcoded list" >&2
        DEPS="libc6 (>= 2.34), libstdc++6 (>= 13), libgcc-s1,
 libqt6core6t64 (>= 6.5), libqt6gui6t64 (>= 6.5), libqt6widgets6t64 (>= 6.5),
 libqt6network6t64 (>= 6.5), libqt6sql6t64 (>= 6.5), libqt6dbus6t64 (>= 6.5),
 libqt6multimedia6t64 (>= 6.5), libqt6websockets6t64 (>= 6.5),
 libgl1, libegl1, libxkbcommon0, libfontconfig1,
 libdbus-1-3, libglib2.0-0t64"
    fi
    # The SQLite Qt SQL plugin is loaded at runtime, not linked.
    case " $DEPS " in
        *" libqt6sql6-sqlite "*) ;;
        *) DEPS="$DEPS, libqt6sql6-sqlite" ;;
    esac
else
    # Qt, OpenSSL, fontconfig, ICU, FFmpeg and the optional feature libraries
    # ship inside /opt/okapi; only the C/C++ runtime and the graphics driver
    # stack come from the distribution (see packaging/linux/bundle-qt.sh).
    DEPS="libc6, libstdc++6, libgcc-s1, libgl1, libglx0, libopengl0, libegl1, libgbm1, libdrm2"
fi

echo ">> Depends: $DEPS"

cat > "$DEBIAN/control" <<EOF
Package: $PKG_NAME
Version: $VERSION-1
Section: net
Priority: optional
Architecture: $ARCH
Maintainer: okapi <okapi@sschmidhuber.dev>
Depends: $DEPS
Conflicts: $CONFLICTS
Homepage: https://github.com/sschmidhuber/__REPOOKAPI__
Description: A desktop chat client for local and cloud LLM inference backends
 okapi talks to local inference servers (Ollama, llama.cpp, vLLM) and cloud
 APIs (OpenAI, Anthropic, Google Gemini, Mistral AI, OpenRouter, and any
 OpenAI-compatible endpoint), locally or on remote machines.
EOF
if [ "$VARIANT" = "bundled" ]; then
    cat >> "$DEBIAN/control" <<EOF
 .
 This package is installed under /opt/okapi and brings its own copy of Qt 6
 and the libraries for PDF/OCR/archive attachment text extraction, so it does
 not depend on the Qt packages of the distribution.
EOF
fi
cat >> "$DEBIAN/control" <<EOF
 .
 Features:
 * Streaming chat over Server-Sent Events with live token throughput (t/s)
 * Reasoning models: thinking phases shown as collapsible elements in the chat
 * MCP (Model Context Protocol) integration: connect HTTP/SSE or stdio
   servers and use their tools, resources and prompts, with per-tool
   permissions (off / ask / allow); tool calls and results are shown
   inline in the chat
 * File attachments: images, PDFs, office documents, archives, e-mails
   and text files, with thumbnail previews and automatic text extraction
   (Poppler, Tesseract OCR, libarchive; optional at build time)
 * Speech-to-text dictation with live transcription while you speak
 * Text-to-speech: assistant responses can be read aloud, synthesized
   sentence-by-sentence while the response streams in
 * Prompt templates, insertable via slash commands in the composer
 * Chat history grouped by date in the sidebar; everything stored locally
   in an SQLite database in the XDG data directory; messages can be
   edited and resent
 * KDE Plasma look & feel, works on GNOME and other desktops; follows
   freedesktop standards (XDG desktop entry)
EOF

cp "$REPO_ROOT/LICENSE" "$DEBIAN/copyright"
if [ "$VARIANT" = "bundled" ]; then
    cat >> "$DEBIAN/copyright" <<EOF

Files: opt/okapi/lib/* opt/okapi/plugins/* opt/okapi/libexec/* opt/okapi/resources/*
Copyright: The Qt Company and contributors
License: LGPL-3.0-only
 Qt 6 is bundled unmodified as shared libraries under /opt/okapi so that this
 package does not depend on the Qt packages of the distribution. The license
 texts are installed in /opt/okapi/share/licenses/qt6; the corresponding
 sources are available from https://download.qt.io/official_releases/qt/.
EOF
fi

echo ">> Building DEB"
DEB_FILE="$OUT_DIR/${PKG_NAME}_${VERSION}-1_${ARCH}.deb"
if command -v fakeroot >/dev/null 2>&1; then
    fakeroot dpkg-deb --root-owner-group --build "$STAGE" "$DEB_FILE"
else
    dpkg-deb --root-owner-group --build "$STAGE" "$DEB_FILE"
fi

echo ">> Done: $DEB_FILE"
echo ">> Install with: sudo apt install $DEB_FILE"
