#!/usr/bin/env bash
# Build an installable RPM package for okapi.
#
# Two variants are available:
#
#   --distro (default)  Installed under /usr and linked against the Qt 6 packages
#                       of the distribution; automatic soname-level Requires.
#                       This is the variant a Fedora/RHEL/openSUSE repository can
#                       ship.
#
#   --bundled           Installed under /opt/okapi with a private copy of the Qt
#                       installation okapi was built against (see
#                       packaging/linux/bundle-qt.sh), so it runs without the Qt
#                       packages of the distribution. Cannot be shipped in a
#                       distribution repository.
#
# Requirements (Fedora / RHEL / openSUSE):
#   sudo dnf install rpm-build cmake ninja-build gcc-c++ qt6-qtbase-devel \
#     qt6-qtbase-gui qt6-qttools-devel qt6-qtmultimedia-devel qt6-qtwebsockets-devel \
#     qt6-qtwebchannel-devel qt6-qtwebengine-devel qt6-qtsvg-devel
#   # --bundled additionally needs:
#   sudo dnf install patchelf poppler-cpp-devel tesseract-devel libarchive-devel
#
# Usage:
#   packaging/rpm/build-rpm.sh [version] [output-directory] [--distro|--bundled]
#
# Example:
#   packaging/rpm/build-rpm.sh 0.1.0 dist --bundled
#
# If no version is given, a date-based version (YYYY.MM.DD) is used.
#
# Produces: <output-directory>/okapi-<version>-1.<arch>.rpm           (--distro)
#           <output-directory>/okapi-bundled-<version>-1.<arch>.rpm   (--bundled)
#
# The RPM is unsigned. Signing requires a GPG key configured in ~/.rpmmacros
# (%_gpg_name); with a key present, add "--sign" to the rpmbuild call in
# this script or run:  rpm --addsign <package>.rpm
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
TOPDIR="$(mktemp -d /tmp/okapi-rpm.XXXXXX)"
trap 'rm -rf "$TOPDIR"' EXIT

mkdir -p "$OUT_DIR" "$TOPDIR"/{BUILD,RPMS,SOURCES,SPECS,SRPMS}

# The spec is packaging/rpm/okapi.spec for both variants; --bundled flips the
# "bundled" macro it evaluates at the top.
RPMBUILD_ARGS=(-bb "$REPO_ROOT/packaging/rpm/okapi.spec"
    --define "_topdir $TOPDIR"
    --define "version $VERSION")
if [ "$VARIANT" = "bundled" ]; then
    RPMBUILD_ARGS+=(--define "bundled 1")
fi

echo ">> Creating source tarball okapi-$VERSION.tar.gz"
TARBALL="$TOPDIR/SOURCES/okapi-$VERSION.tar.gz"
# Package the working tree (not HEAD) so local changes are included.
tar -czf "$TARBALL" -C "$REPO_ROOT" \
    --transform "s,^\\.,okapi-$VERSION," \
    --exclude=.git --exclude=build --exclude=dist .

echo ">> Building RPM okapi-$VERSION ($VARIANT variant)"
rpmbuild "${RPMBUILD_ARGS[@]}"

RPM_FILE="$(find "$TOPDIR/RPMS" -name 'okapi-*.rpm' ! -name '*debuginfo*' ! -name '*debugsource*' | head -n 1)"
[ -n "$RPM_FILE" ] || {
    echo "!! rpmbuild produced no package" >&2
    exit 1
}
cp "$RPM_FILE" "$OUT_DIR/"

echo ">> Done: $OUT_DIR/$(basename "$RPM_FILE")"
echo ">> Install with: sudo dnf install $OUT_DIR/$(basename "$RPM_FILE")"
