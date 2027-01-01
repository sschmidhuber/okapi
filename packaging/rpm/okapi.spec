# RPM spec for okapi.
#
# Build the distribution variant (default):
#   packaging/rpm/build-rpm.sh 0.1.0 dist
#
# Build the self-contained /opt variant:
#   packaging/rpm/build-rpm.sh 0.1.0 dist --bundled
#
# or manually:
#   rpmbuild -bb packaging/rpm/okapi.spec \
#     --define "_topdir $(pwd)/build/rpm" --define "version 0.1.0"
#   rpmbuild -bb packaging/rpm/okapi.spec \
#     --define "_topdir $(pwd)/build/rpm" --define "version 0.1.0" \
#     --define "bundled 1"
#
# The distribution variant links against the Qt 6 packages of the distribution;
# the optional poppler-cpp, tesseract and libarchive integrations are enabled
# when the matching -devel packages are installed at build time (and are then
# picked up as automatic dependencies).
#
# The bundled variant installs everything below /opt/okapi, copies the Qt
# installation it was built against into the package (packaging/linux/
# bundle-qt.sh) and pins the optional integrations on, so it runs without the
# Qt packages of the distribution. It cannot be shipped in a distribution
# repository, since those forbid bundling libraries they already provide.

%{!?bundled:%global bundled 0}
# The tarball is always extracted as okapi-<version>, independent of the RPM
# package name (see the setup line in the prep section).
%global okapi_sourcedir %{_builddir}/okapi-%{version}
%define _name_base okapi

%if %{bundled}
%global pkgname %{_name_base}-bundled
%global okapi_prefix /opt/okapi
# Bundled libraries carry an $ORIGIN RPATH on purpose; the rpath check of the
# SUSE/Fedora build helpers has to be skipped for them.
%global __brp_check_rpaths %{nil}
%global __brp_check_runpath %{nil}
# The shipped Qt libraries are prebuilt and carry no debug information, so a
# debuginfo subpackage would only add hundreds of megabytes.
%global debug_package %{nil}
# The bundle is self-contained: its files must not generate dependencies or
# provides for the libraries it ships, otherwise installing this package would
# pretend that the distribution Qt (or zlib, libxml2, ...) is available.
%global __requires_exclude_from ^%{okapi_prefix}/.*$
%global __provides_exclude_from ^%{okapi_prefix}/.*$
%else
%global pkgname %{_name_base}
%global okapi_prefix %{_prefix}
%endif

Name:           %{pkgname}
Version:        %{?version}%{!?version:0.1.0}
Release:        1%{?dist}
Summary:        A desktop chat client for local and cloud LLM inference backends

License:        GPL-3.0-or-later
URL:            https://github.com/sschmidhuber/__REPOOKAPI__
Source0:        okapi-%{version}.tar.gz

BuildRequires:  cmake >= 3.21
BuildRequires:  gcc-c++ >= 13
BuildRequires:  ninja-build
BuildRequires:  qt6-qtbase-devel
BuildRequires:  qt6-qtbase-gui
BuildRequires:  qt6-qttools-devel
BuildRequires:  qt6-qtmultimedia-devel
BuildRequires:  qt6-qtwebsockets-devel
BuildRequires:  qt6-qtwebchannel-devel
BuildRequires:  qt6-qtwebengine-devel
BuildRequires:  qt6-qtsvg-devel
%if %{bundled}
BuildRequires:  patchelf
BuildRequires:  tesseract-devel
BuildRequires:  libarchive-devel
BuildRequires:  libqalculate-devel
%if 0%{?suse_version}
BuildRequires:  libpoppler-cpp-devel
%else
BuildRequires:  poppler-cpp-devel
%endif
%else
# Optional attachment text extraction and mathematics tools for the
# distribution variant (AUTO in CMake: enabled when the -devel packages are
# present at build time)
# BuildRequires: poppler-cpp-devel tesseract-devel libarchive-devel libqalculate-devel
%endif

Requires:       hicolor-icon-theme
%if %{bundled}
# Only the C/C++ runtime and the GL driver stack come from the distribution;
# soname requirements stay valid on Fedora, RHEL and openSUSE, where the
# package names for them differ.
Requires:       libc.so.6
Requires:       libm.so.6
Requires:       libdl.so.2
Requires:       libpthread.so.0
Requires:       librt.so.1
Requires:       libresolv.so.2
Requires:       libstdc++.so.6
Requires:       libgcc_s.so.1
Requires:       libGL.so.1
Requires:       libGLX.so.0
Requires:       libOpenGL.so.0
Requires:       libEGL.so.1
Requires:       libgbm.so.1
Requires:       libdrm.so.2
Conflicts:      okapi
%else
# The Qt libraries the binary links against are resolved to automatic
# soname-level dependencies by the RPM build, so no distribution specific
# package names are hardcoded here.
Conflicts:      okapi-bundled
%endif

%description
okapi is a desktop chat client for agentic work. It talks to local
inference servers (Ollama, llama.cpp, vLLM) and cloud APIs (OpenAI,
Anthropic, Google Gemini, Mistral AI, OpenRouter, and any
OpenAI-compatible endpoint), locally or on remote machines.

%if %{bundled}
This package is installed below /opt/okapi and brings its own copy of Qt 6
and the libraries for PDF/OCR/archive attachment text extraction, so it does
not depend on the Qt packages of the distribution.
%endif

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

%prep
%autosetup -n okapi-%{version}

%build
%if %{bundled}
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DOKAPI_BUILD_TESTS=OFF \
    -DOKAPI_BUILD_DESIGNER=OFF \
    -DOKAPI_VERSION=%{version} \
    -DCMAKE_INSTALL_PREFIX=%{okapi_prefix} \
    -DOKAPI_WITH_POPPLER=ON \
    -DOKAPI_WITH_TESSERACT=ON \
    -DOKAPI_WITH_LIBARCHIVE=ON \
    -DOKAPI_WITH_KSYNTAXHIGHLIGHTING=OFF
%else
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DOKAPI_BUILD_TESTS=OFF \
    -DOKAPI_BUILD_DESIGNER=OFF \
    -DOKAPI_VERSION=%{version} \
    -DCMAKE_INSTALL_PREFIX=%{okapi_prefix}
%endif
%cmake_build
cli_binary="$(find . -type f -path '*/src/okapi' -perm -111 -print -quit)"
if [ -z "$cli_binary" ]; then
    echo "okapi binary not found after build" >&2
    exit 1
fi
cli_version="$(QT_QPA_PLATFORM=offscreen "$cli_binary" --version)"
if [ "$cli_version" != "okapi %{version}" ]; then
    echo "okapi --version reports '$cli_version', expected 'okapi %{version}'" >&2
    exit 1
fi

%install
%cmake_install

%if %{bundled}
# Desktop entry, icons and AppStream metadata have to live in /usr/share so
# that menus and software centers find them; only the application itself stays
# in /opt/okapi. The CLI is reachable through a symlink in /usr/bin.
mkdir -p %{buildroot}/usr/share %{buildroot}/usr/bin
for dir in applications icons metainfo; do
    if [ -d %{buildroot}%{okapi_prefix}/share/$dir ]; then
        mv %{buildroot}%{okapi_prefix}/share/$dir %{buildroot}/usr/share/
    fi
done
ln -s ../../../opt/okapi/bin/okapi %{buildroot}/usr/bin/okapi

okapi_cache="$(find %{okapi_sourcedir} -maxdepth 2 -name CMakeCache.txt -print -quit)"
%{okapi_sourcedir}/packaging/linux/bundle-qt.sh \
    --staging %{buildroot}%{okapi_prefix} \
    --cmake-cache "$okapi_cache"
%{okapi_sourcedir}/packaging/linux/verify-bundle.sh \
    %{buildroot}%{okapi_prefix}
%endif

%files
%license LICENSE
%if %{bundled}
%{okapi_prefix}/bin/okapi
%{okapi_prefix}/bin/qt.conf
%{okapi_prefix}/lib/
%{okapi_prefix}/plugins/
%{okapi_prefix}/libexec/
%{okapi_prefix}/resources/
%{okapi_prefix}/translations/
%{okapi_prefix}/share/licenses/
%{okapi_prefix}/share/bundled-system-libraries.txt
/usr/bin/okapi
/usr/share/applications/dev.sschmidhuber.okapi.desktop
/usr/share/icons/hicolor/*/apps/dev.sschmidhuber.okapi.png
/usr/share/metainfo/dev.sschmidhuber.okapi.appdata.xml
%else
%{_bindir}/okapi
%{_datadir}/applications/dev.sschmidhuber.okapi.desktop
%{_datadir}/icons/hicolor/*/apps/dev.sschmidhuber.okapi.png
%{_datadir}/metainfo/dev.sschmidhuber.okapi.appdata.xml
%endif

%changelog
* Wed Oct 21 2026 okapi <okapi@sschmidhuber.dev> - 0.1.0-1
- Initial package
