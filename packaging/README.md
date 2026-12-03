# Packaging

Scripts and manifests to produce installable packages for okapi.

| Platform | Format | Script |
|---|---|---|
| Linux | Flatpak bundle | `flatpak/build-flatpak.sh` |
| Linux (Fedora/RHEL/openSUSE) | RPM | `rpm/build-rpm.sh` |
| Linux (Debian/Ubuntu) | DEB | `deb/build-deb.sh` |
| Windows | MSIX | `windows/build-msix.ps1` |
| Windows | MSI (WiX via CPack) | `windows/build-msi.ps1` |
| Windows | EXE installer (NSIS via CPack) | `windows/build-exe.ps1` |
| Windows (cross-built on Linux) | EXE installer (NSIS) + portable ZIP | `windows/build-windows-linux.sh` |

All artifacts are written to `dist/` by default (override with the second
argument on the Linux scripts or `-OutDir` on the Windows scripts).

If no version is passed, the scripts default to a **date-based version**
(`YYYY.MM.DD`, UTC).

## Automated builds (GitHub Actions)

The repository has a manually triggered workflow,
[`.github/workflows/release.yml`](../.github/workflows/release.yml), that
builds all six package formats. It is **not** part of the CI pipeline
(`ci.yml` only builds and tests); trigger it from the GitHub UI:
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
flatpak install dist/dev.sschmidhuber.okapi-0.1.0.flatpak
```

The build script adds the flathub remote if missing and installs the
required `org.kde.Platform//6.10` / `org.kde.Sdk//6.10` runtimes and the
`io.qt.qtwebengine.BaseApp//6.10` base app on first run (one-time
download), so no manual setup is needed beyond `flatpak` and
`flatpak-builder` themselves.

The manifest (`flatpak/dev.sschmidhuber.okapi.yml`) builds from the git
checkout. It uses the KDE Platform/Sdk 6.10 runtime (Qt 6.10); Qt
WebEngine is not part of org.kde.Sdk, so the app additionally uses
`io.qt.qtwebengine.BaseApp//6.10`. poppler-cpp and tesseract (with language
data for the 20 most spoken languages, tessdata_fast 4.1.0) are built as
manifest modules so PDF/OCR attachment text extraction also works inside
the sandbox; libarchive comes from the SDK.

### RPM

```sh
# Fedora:  sudo dnf install rpm-build cmake ninja-build gcc-c++ qt6-qtbase-devel
packaging/rpm/build-rpm.sh 0.1.0 dist
sudo dnf install dist/okapi-0.1.0-1.*.rpm
```

The spec is `rpm/okapi.spec`. To also enable attachment text extraction,
add `poppler-cpp-devel tesseract-devel libarchive-devel` to
`BuildRequires` and install them before building.

### DEB

```sh
# Debian/Ubuntu:  sudo apt-get install build-essential cmake ninja-build \
#     qt6-base-dev qt6-base-dev-tools qt6-multimedia-dev qt6-websockets-dev \
#     libqt6sql6-sqlite libgl-dev dpkg-dev
packaging/deb/build-deb.sh 0.1.0 dist
sudo apt install ./dist/okapi_0.1.0-1_amd64.deb
```

Runtime dependencies are resolved with `dpkg-shlibdeps` from the staged
binary, so the generated `Depends` match the Qt package names of the
Debian/Ubuntu release the package is built on (e.g. `libqt6core6t64` on
Debian 13/Ubuntu 24.04).

## Windows

The three `build-*.ps1` scripts are PowerShell and expect a Qt 6
(MSVC 2022 x64) installation. Pass `-QtDir` (e.g.
`C:\Qt\6.8.2\msvc2022_64`) so CMake and `windeployqt` can be found.
`build-windows-linux.sh` instead cross-builds the Windows packages on
Linux (see below).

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

### Cross-build on Linux (EXE + portable ZIP)

```sh
# Debian/Ubuntu:  sudo apt-get install cmake ninja-build nsis zip wine64
#                 sudo apt-get install clang-tools-19 lld llvm
#                 cargo install xwin --locked   (or a release binary of xwin)
#                 pip install aqtinstall         (only needed once)
packaging/windows/build-windows-linux.sh 0.1.0 dist
```

Produces `dist/okapi-0.1.0-windows-x64.exe` (NSIS installer, same artifact as
`build-exe.ps1`) and `dist/okapi-0.1.0-windows-x64.zip` (portable app).

The script cross-compiles for the MSVC ABI on Linux: `clang-cl`/`lld-link`
compile against the MSVC/Windows SDK splatted by
[xwin](https://github.com/Jake-Shadle/xwin) and link against the official
Qt 6 for Windows (`win64_msvc2022_64`, fetched via `aqtinstall` into
`.qt-win/` on first run). Qt's build tools (`moc`, `rcc`, `uic`,
`qmlimportscanner`) come from a native host Qt (`linux_gcc_64`, same
version, installed into `.qt-host/`) via `QT_HOST_PATH` — Qt invokes them
by their raw path, which bypasses `CMAKE_CROSSCOMPILING_EMULATOR`, so the
Windows `.exe` tools would fail with "permission denied" on Linux. wine is
therefore only needed to run `windeployqt.exe` (through a wrapper that
translates Unix paths to wine's `Z:` mapping) when the Qt runtime is
deployed at install/CPack time. CPack creates the installer with
`makensis`, which runs natively on Linux. A MinGW cross-build is not an
option because Qt WebEngine does not support MinGW. MSI (WiX) and MSIX
(`makeappx.exe` from the Windows SDK) cannot be produced on Linux and still
require the PowerShell scripts on a Windows machine.

Set `QT_WIN_DIR`/`QT_HOST_DIR` to reuse existing Qt installations, and
`XWIN_DIR`/`XWIN` to point at an existing xwin splat/binary.

The optional attachment text extraction (poppler-cpp, tesseract,
libarchive) and KF6SyntaxHighlighting are disabled by default in the
cross-build (`CMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON`): pkg-config would
run on the Linux host and leak Linux include/library paths into the
Windows compile. This matches the native Windows builds, where these
features are off as well.

To enable them, provide a prefix with **MSVC-built** dependencies and point
the script at it:

```sh
# e.g. on a Windows machine:  vcpkg install poppler tesseract libarchive --triplet x64-windows
# then copy vcpkg_installed/x64-windows to the Linux machine, or cross-build
# the deps yourself with the same clang-cl + xwin toolchain:
OKAPI_WIN_DEPS_DIR=/path/to/x64-windows-prefix packaging/windows/build-windows-linux.sh 0.1.0 dist
```

The prefix must contain the headers/libs in `include/` + `lib/` (with
`lib/pkgconfig/*.pc` for the pkg-config deps, relocatable `prefix=` as vcpkg
generates) and the runtime DLLs in `bin/`. The script scopes pkg-config to
`<prefix>/lib/pkgconfig` + `<prefix>/share/pkgconfig` only (no host `.pc`
files leak in), adds the prefix to `CMAKE_PREFIX_PATH`/the toolchain search
roots, and bundles `<prefix>/bin/*.dll` into the package via the
`OKAPI_WIN_DEPS_BIN` install rule in `CMakeLists.txt`. Note the deps must be
MSVC ABI (matching the Qt `win64_msvc2022_64` build); MinGW builds (MXE)
cannot be linked against it.

Debian ships `clang-cl` only as `clang-cl-<version>` (package
`clang-tools-<version>`, not in the `clang` metapackage); the script
auto-detects the unversioned or highest versioned `clang-cl` / `lld-link` /
`llvm-rc` in `PATH` (override with `CLANG_CL` / `LLD_LINK` / `LLVM_RC`).

## Files

```
packaging/
  README.md                              this file
  linux/dev.sschmidhuber.okapi.appdata.xml   AppStream metadata (rpm/deb)
  flatpak/dev.sschmidhuber.okapi.yml     Flatpak manifest
  flatpak/build-flatpak.sh               Flatpak bundle builder
  rpm/okapi.spec                         RPM spec
  rpm/build-rpm.sh                       RPM builder
  deb/build-deb.sh                       DEB builder
  windows/Package.appxmanifest           MSIX manifest
  windows/build-msix.ps1                 MSIX builder
  windows/build-msi.ps1                  MSI builder (WiX/CPack)
  windows/build-exe.ps1                  EXE installer builder (NSIS/CPack)
  windows/build-windows-linux.sh        EXE installer + portable ZIP builder (Linux cross-build)
```
