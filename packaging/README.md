# Packaging

Scripts and manifests to produce installable packages for okapi.

| Platform | Format | Script |
|---|---|---|
| Linux | Flatpak bundle | `flatpak/build-flatpak.sh` |
| Linux (Fedora/RHEL/openSUSE) | RPM, distribution or bundled | `rpm/build-rpm.sh` |
| Linux (Debian/Ubuntu) | DEB, distribution or bundled | `deb/build-deb.sh` |
| Windows | MSIX | `windows/build-msix.ps1` |
| Windows | MSI (WiX via CPack) | `windows/build-msi.ps1` |
| Windows | EXE installer (NSIS via CPack) | `windows/build-exe.ps1` |

All artifacts are written to `dist/` by default (override with the second
argument on the Linux scripts or `-OutDir` on the Windows scripts).

If no version is passed, the scripts default to a **date-based version**
(`YYYY.MM.DD`, UTC). Every build passes this version to CMake as `OKAPI_VERSION`,
so `okapi --version` reports the same upstream version as the installation
package. DEB, RPM, and Windows builds verify the binary's version before packing it.

## Automated builds (GitHub Actions)

The repository has a manually triggered workflow,
[`.github/workflows/release.yml`](../.github/workflows/release.yml), that
builds all six package formats. It is **not** part of the CI pipeline
(`ci.yml` builds and tests the application and produces the Linux packages —
DEB, RPM and Flatpak — on every PR); trigger it from the GitHub UI:
**Actions → Release packages → Run workflow**.

- The version defaults to the current UTC date (`YYYY.MM.DD`); override it
  with the `version` input.
- Artifacts (`.flatpak`, `.rpm`, `.deb`, `.msix`, `.msi`, `.exe`) are
  uploaded to the workflow run as downloadable artifacts.
- If the "attach to release" option is enabled (default) and a GitHub
  release exists for the tag `v<version>`, the artifacts are attached to
  that release; otherwise a draft release is created.

## Signing

None of the produced packages are signed. Signing requires a
code-signing certificate (Windows) or a GPG key registered with the
distribution target (Linux repositories), which is environment-specific
and therefore not automated here:

- **Flatpak**: `flatpak build-bundle` produces an unsigned bundle;
  repository distribution requires GPG signing of the OSTree repo.
- **RPM**: sign with `rpm --addsign <pkg>.rpm` after configuring
  `%_gpg_name` in `~/.rpmmacros`.
- **DEB**: sign with `debsign <pkg>.deb` (or `dpkg-sig`) for repository
  upload; a plain unsigned `.deb` installs fine via `apt install ./pkg.deb`.
- **MSIX**: sign with `signtool sign` using a trusted certificate;
  installing an unsigned MSIX requires Windows developer mode.
- **MSI / EXE**: sign with `signtool sign /fd SHA256 /a ...` after the
  build; unsigned installers trigger SmartScreen warnings.

## Linux

### Flatpak

```sh
packaging/flatpak/build-flatpak.sh 0.1.0 dist
flatpak install --user dist/dev.sschmidhuber.okapi-0.1.0.flatpak
```

The build script adds the flathub remote if missing and installs the
required `org.kde.Platform//6.10` / `org.kde.Sdk//6.10` runtimes and the
`io.qt.qtwebengine.BaseApp//6.10` base app on first run (one-time
download), so no manual setup is needed beyond `flatpak` and
`flatpak-builder` themselves.

The CI pipeline (`.github/workflows/ci.yml`) includes a `package-flatpak`
job that builds the bundle on every PR and pushes to `main`, verifies the
resulting `.flatpak` file exists and has a reasonable size, and uploads it
as a workflow artifact (`okapi-flatpak-ci`).

Everything happens in the **user** installation (`~/.local/share/flatpak`),
which needs no privileges. Point `FLATPAK_INSTALLATION=system` at the
system-wide installation instead (that is the default when the script runs
as root); deploying there goes through polkit and fails with
`Flatpak system operation Deploy not allowed for user` when no
authentication agent is reachable (SSH sessions, root shells, minimal
desktops). If the runtime is already deployed in the other installation,
the script says so instead of downloading it a second time.

The manifest (`flatpak/dev.sschmidhuber.okapi.yml`) builds from the git
checkout. It uses the KDE Platform/Sdk 6.10 runtime (Qt 6.10); Qt
WebEngine is not part of org.kde.Sdk, so the app additionally uses
`io.qt.qtwebengine.BaseApp//6.10`. poppler-cpp and tesseract (with language
data for the 20 most spoken languages, tessdata_fast 4.1.0) are built as
manifest modules so PDF/OCR attachment text extraction also works inside
the sandbox; libarchive comes from the SDK. libqalculate 5.13.1 is also built
as a module, including its matching definition files below `/app/share`, and
Okapi is configured with `OKAPI_WITH_QALCULATE=ON` so the math tools cannot be
silently omitted from the Flatpak build.

Local **stdio MCP servers** run on the host: the manifest grants
`--talk-name=org.freedesktop.Flatpak`, so okapi starts a configured command
that the sandbox does not provide (julia, npx, a distribution Python, ...)
through `flatpak-spawn --host`. Commands the runtime ships keep running
inside the sandbox, and a program that the host does not find under its name
has to be configured with its absolute host path.

### RPM and DEB: distribution vs. bundled

Both Linux formats are built in two flavours:

| Flavour | Prefix | Qt | Runtime dependencies | Can be shipped in a distro repository |
|---|---|---|---|---|
| `--distro` (default) | `/usr` | distribution packages | `Depends` from `dpkg-shlibdeps`, RPM `Requires` from the automatic soname generator | yes |
| `--bundled` | `/opt/okapi` | private copy of the Qt installation used for the build | short list of sonames: C/C++ runtime plus the GL/EGL driver stack (`Depends` on Debian, `Requires: libc.so.6 libGL.so.1 …` on RPM) | no (policy forbids bundling libraries the distribution provides) |

The distribution flavour is the one to submit to Debian/Ubuntu/Fedora/openSUSE.
The bundled flavour is for the project's own release channel: it installs into
its own directory, brings its own Qt 6 (including Qt WebEngine, the SQL driver
plugins, OpenSSL, fontconfig, ICU, FFmpeg, poppler, tesseract, libarchive) and
therefore runs on any distribution that is not older than the build host,
whatever Qt packages it ships.

```sh
packaging/deb/build-deb.sh 0.1.0 dist --distro    # dist/okapi_0.1.0-1_amd64.deb
packaging/deb/build-deb.sh 0.1.0 dist --bundled   # dist/okapi-bundled_0.1.0-1_amd64.deb

packaging/rpm/build-rpm.sh 0.1.0 dist --distro    # dist/okapi-0.1.0-1.<arch>.rpm
packaging/rpm/build-rpm.sh 0.1.0 dist --bundled   # dist/okapi-bundled-0.1.0-1.<arch>.rpm
```

The two flavours conflict with each other (`Conflicts:`), both provide the
`/usr/bin/okapi` command.

#### Layout of the bundled packages

```
/opt/okapi/bin/okapi              the application
/opt/okapi/bin/qt.conf            relocatable Qt paths (plugins, libexec, translations)
/opt/okapi/lib/                   Qt 6 and every non-system library it needs
/opt/okapi/plugins/               platform (xcb, wayland), SQL, image format, TLS, multimedia
/opt/okapi/libexec/QtWebEngineProcess
/opt/okapi/resources/             Qt WebEngine resources (ICU data, .pak files)
/opt/okapi/translations/          Qt WebEngine locales
/opt/okapi/share/licenses/        GPL-3.0 text of okapi, LGPL-3.0 texts of Qt
/usr/bin/okapi -> /opt/okapi/bin/okapi
/usr/share/applications|icons|metainfo/…
```

Desktop entry, icons and AppStream metadata stay in `/usr/share` so that menus
and software centers find them; only the application and its libraries live
under `/opt`. Every bundled ELF file carries a relative `RUNPATH`
(`$ORIGIN/../lib`, `$ORIGIN` or `$ORIGIN/../../lib`) instead of a launcher
script, so the tree is relocatable and works when installed to another prefix.

The bundle is assembled by
[`linux/bundle-qt.sh`](linux/bundle-qt.sh) and checked by
[`linux/verify-bundle.sh`](linux/verify-bundle.sh), which the build scripts run
automatically. The check reads the ELF `DT_NEEDED` headers of every bundled
binary, plugin and library and fails if a dependency is neither shipped in
`/opt/okapi/lib` nor on the allowlist of system libraries (glibc, `libstdc++`,
`libgcc_s`, `libGL`/`libGLX`/`libOpenGL`/`libEGL`/`libgbm`/`libdrm` — the
runtime and GPU driver stack, which has to match the running system). It then
runs `okapi --version` and `okapi chats` with a cleaned environment, so a
library from the build host cannot mask a missing dependency.

Requirements for `--bundled`: `patchelf` plus the feature libraries, because
the optional integrations are pinned with `-DOKAPI_WITH_POPPLER=ON`,
`-DOKAPI_WITH_TESSERACT=ON` and `-DOKAPI_WITH_LIBARCHIVE=ON` (a missing
`-devel` package fails the build instead of silently shipping fewer features):

```sh
sudo apt-get install patchelf libpoppler-cpp-dev libtesseract-dev libarchive-dev
sudo dnf install patchelf poppler-cpp-devel tesseract-devel libarchive-devel
```

For the RPM, the files under `/opt/okapi` are excluded from the automatic
dependency and provide generators (`__requires_exclude_from` /
`__provides_exclude_from`), because the package ships those libraries itself;
pretending otherwise would let dnf consider the distribution Qt (or zlib,
libxml2, …) installed. The system libraries the bundle links against are
required by soname, which is stable across Fedora, RHEL and openSUSE where the
package names differ.

`KF6SyntaxHighlighting` is disabled for the bundled flavour (`-DOKAPI_WITH_KSYNTAXHIGHLIGHTING=OFF`);
text thumbnails then use okapi's built-in fallback highlighter instead of
pulling the KF6 stack into `/opt`.

#### Notes for the bundled packages

- Qt WebEngine is Chromium: the package is ~130 MB and installs ~420 MB.
- Chromium's sandbox needs unprivileged user namespaces, which Debian/Ubuntu
  enable by default. On a hardened system start okapi with
  `QTWEBENGINE_DISABLE_SANDBOX=1` instead of weakening the kernel setting.
- Audio playback uses the bundled PulseAudio client library, which also works
  with PipeWire's PulseAudio server; `libpipewire-0.3` itself is not bundled and
  is only needed for audio *capture* through PipeWire.

### RPM

```sh
# Fedora:  sudo dnf install rpm-build cmake ninja-build gcc-c++ patchelf \
#     qt6-qtbase-devel qt6-qtbase-gui qt6-qttools-devel qt6-qtmultimedia-devel \
#     qt6-qtwebsockets-devel qt6-qtwebchannel-devel qt6-qtwebengine-devel \
#     qt6-qtsvg-devel poppler-cpp-devel tesseract-devel libarchive-devel
packaging/rpm/build-rpm.sh 0.1.0 dist            # distribution flavour
sudo dnf install dist/okapi-0.1.0-1.*.rpm
```

The spec is `rpm/okapi.spec`; `--bundled` switches it to the `/opt` variant via
`--define "bundled 1"`. The distribution flavour enables attachment text
extraction when `poppler-cpp-devel`, `tesseract-devel` and `libarchive-devel`
are installed at build time, and picks them up as automatic dependencies.

### DEB

```sh
# Debian/Ubuntu:  sudo apt-get install build-essential cmake ninja-build \
#     qt6-base-dev qt6-base-dev-tools qt6-tools-dev qt6-multimedia-dev qt6-websockets-dev \
#     qt6-webengine-dev qt6-webchannel-dev qt6-svg-dev libqt6sql6-sqlite \
#     libgl-dev dpkg-dev fakeroot
packaging/deb/build-deb.sh 0.1.0 dist            # distribution flavour
sudo apt install ./dist/okapi_0.1.0-1_amd64.deb
```

For the distribution flavour the runtime dependencies are resolved with
`dpkg-shlibdeps` from the staged binary, so the generated `Depends` match the
Qt package names of the Debian/Ubuntu release the package is built on (e.g.
`libqt6core6t64` on Debian 13/Ubuntu 24.04).

## Windows

All three scripts are PowerShell and expect a Qt 6 (MSVC 2022 x64)
installation. Pass `-QtDir` (e.g. `C:\Qt\6.8.2\msvc2022_64`) so CMake and
`windeployqt` can be found.

### MSIX

```powershell
# Needs: Windows SDK (makeappx.exe), WiX not required
packaging\windows\build-msix.ps1 -Version 0.1.0 -QtDir C:\Qt\6.8.2\msvc2022_64
```

Produces `dist\okapi-0.1.0-x64.msix`. The manifest is
`windows/Package.appxmanifest` (identity `sschmidhuber.okapi`, full-trust
desktop app). Store logos under `windows/Assets/` should be added as real
PNGs before publishing to the Store.

### MSI (WiX)

```powershell
# Needs: dotnet tool install --global wix
dotnet tool update --global wix
packaging\windows\build-msi.ps1 -Version 0.1.0 -QtDir C:\Qt\6.8.2\msvc2022_64
```

Produces `dist\okapi-0.1.0-x64.msi` via CPack's WiX generator. The
upgrade GUID and product icon are configured in the top-level
`CMakeLists.txt`.

### EXE installer (NSIS)

```powershell
# Needs: winget install NSIS.NSIS
packaging\windows\build-exe.ps1 -Version 0.1.0 -QtDir C:\Qt\6.8.2\msvc2022_64
```

Produces `dist\okapi-0.1.0-windows-x64.exe`, a self-contained installer
that bundles the Qt runtime via `windeployqt`.

## Files

```
packaging/
  README.md                              this file
  linux/dev.sschmidhuber.okapi.appdata.xml   AppStream metadata (rpm/deb)
  flatpak/dev.sschmidhuber.okapi.yml     Flatpak manifest
  flatpak/build-flatpak.sh               Flatpak bundle builder
  linux/bundle-qt.sh                     copies Qt + plugins into an /opt staging tree
  linux/verify-bundle.sh                 checks a /opt bundle is self-contained
  rpm/okapi.spec                         RPM spec (distribution and bundled flavour)
  rpm/build-rpm.sh                       RPM builder
  deb/build-deb.sh                       DEB builder
  windows/Package.appxmanifest           MSIX manifest
  windows/build-msix.ps1                 MSIX builder
  windows/build-msi.ps1                  MSI builder (WiX/CPack)
  windows/build-exe.ps1                  EXE installer builder (NSIS/CPack)
```
