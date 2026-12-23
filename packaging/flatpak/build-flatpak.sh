#!/usr/bin/env bash
# Build an installable Flatpak bundle for okapi.
#
# Requirements: flatpak and flatpak-builder. The script adds the flathub
# remote if missing and installs the required KDE Platform/Sdk runtime
# and the Qt WebEngine base app (one-time download) when not installed.
#
# Usage:
#   packaging/flatpak/build-flatpak.sh [version] [output-directory]
#
# Example:
#   packaging/flatpak/build-flatpak.sh 0.1.0 dist
#
# If no version is given, a date-based version (YYYY.MM.DD) is used.
#
# Runtimes, the base app and the build run in the flatpak installation
# selected by FLATPAK_INSTALLATION ("user" or "system"). The default is
# "user", or "system" when the script runs as root: deploying into the
# system installation is a privileged operation that goes through polkit
# and fails with "Flatpak system operation Deploy not allowed for user"
# when no authentication agent is reachable (SSH sessions, root shells,
# minimal desktops). A self-built bundle does not need the system
# installation at all.
#
# Produces: <output-directory>/dev.sschmidhuber.okapi-<version>.flatpak
#
# The resulting .flatpak is a single-file bundle that can be installed
# with:  flatpak install --user dev.sschmidhuber.okapi-<version>.flatpak
# Distribution of the bundle is unsigned by default; signing a Flatpak
# bundle for a repository requires a GPG key registered with the remote,
# which is out of scope for a self-built bundle.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MANIFEST="$REPO_ROOT/packaging/flatpak/dev.sschmidhuber.okapi.yml"
VERSION="${1:-$(date -u +%Y.%m.%d)}"
OUT_DIR="${2:-$REPO_ROOT/dist}"
APP_ID="dev.sschmidhuber.okapi"
RUNTIME_VERSION="$(sed -n 's/^runtime-version:[[:space:]]*"\?\([^"]*\)"\?/\1/p' "$MANIFEST")"

INSTALLATION="${FLATPAK_INSTALLATION:-}"
if [ -z "$INSTALLATION" ]; then
    if [ "$(id -u)" -eq 0 ]; then
        INSTALLATION=system
    else
        INSTALLATION=user
    fi
fi
case "$INSTALLATION" in
    user)
        OTHER_INSTALLATION=system
        ;;
    system)
        OTHER_INSTALLATION=user
        ;;
    *)
        echo "Error: FLATPAK_INSTALLATION must be 'user' or 'system', not '$INSTALLATION'" >&2
        exit 2
        ;;
esac
INSTALL_ARGS=("--$INSTALLATION")

echo ">> Using the $INSTALLATION flatpak installation"
echo ">> Ensuring flathub remote"
flatpak remote-add "${INSTALL_ARGS[@]}" --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo

# Qt WebEngine is not part of org.kde.Sdk; the manifest's base app must
# be installed as well or flatpak-builder fails with "Unable to find app".
BASE_ID="$(sed -n 's/^base:[[:space:]]*"\?\([^"]*\)"\?/\1/p' "$MANIFEST")"
BASE_VERSION="$(sed -n 's/^base-version:[[:space:]]*"\?\([^"]*\)"\?/\1/p' "$MANIFEST")"

REQUIRED_REFS=(
    "org.kde.Platform//${RUNTIME_VERSION}"
    "org.kde.Sdk//${RUNTIME_VERSION}"
)
if [ -n "$BASE_ID" ]; then
    REQUIRED_REFS+=("${BASE_ID}//${BASE_VERSION}")
fi

MISSING_REFS=()
for ref in "${REQUIRED_REFS[@]}"; do
    if ! flatpak info "${INSTALL_ARGS[@]}" "$ref" >/dev/null 2>&1; then
        MISSING_REFS+=("$ref")
    fi
done

if [ ${#MISSING_REFS[@]} -gt 0 ]; then
    # Runtimes already deployed in the other installation would be
    # downloaded a second time; point that out instead of doing it silently.
    for ref in "${MISSING_REFS[@]}"; do
        if flatpak info "--$OTHER_INSTALLATION" "$ref" >/dev/null 2>&1; then
            echo ">> Note: $ref is already installed in the $OTHER_INSTALLATION installation"
            echo ">>       Set FLATPAK_INSTALLATION=$OTHER_INSTALLATION to reuse it instead of downloading it again"
            break
        fi
    done
    echo ">> Installing ${MISSING_REFS[*]} (one-time download)"
    flatpak install "${INSTALL_ARGS[@]}" -y flathub "${MISSING_REFS[@]}"
fi

# flatpak-builder requires its state dir and the build dir on the same
# filesystem (e.g. /tmp is often a separate tmpfs), so keep all
# temporary directories inside the repo.
WORK_DIR="$(mktemp -d "$REPO_ROOT/.flatpak-work.XXXXXX")"
BUILD_DIR="$WORK_DIR/build"
REPO_DIR="$WORK_DIR/repo"
STATE_DIR="$WORK_DIR/state"
VERSION_MANIFEST="$(mktemp "$REPO_ROOT/packaging/flatpak/.okapi-version.XXXXXX.yml")"
trap 'rm -rf "$WORK_DIR"; rm -f "$VERSION_MANIFEST"' EXIT
awk -v version="$VERSION" '
    /^      - -DOKAPI_VERSION=/ {
        print "      - -DOKAPI_VERSION=" version
        next
    }
    { print }
' "$MANIFEST" > "$VERSION_MANIFEST"

mkdir -p "$OUT_DIR"
OUT_FILE="$OUT_DIR/$APP_ID-$VERSION.flatpak"

echo ">> Building $APP_ID $VERSION"
flatpak-builder "${INSTALL_ARGS[@]}" --force-clean --state-dir="$STATE_DIR" --repo="$REPO_DIR" "$BUILD_DIR" "$VERSION_MANIFEST"

echo ">> Creating bundle $OUT_FILE"
flatpak build-bundle "$REPO_DIR" "$OUT_FILE" "$APP_ID" --runtime="$APP_ID" 2>/dev/null \
    || flatpak build-bundle "$REPO_DIR" "$OUT_FILE" "$APP_ID"

echo ">> Done: $OUT_FILE"
echo ">> Install with: flatpak install --$INSTALLATION $OUT_FILE"
