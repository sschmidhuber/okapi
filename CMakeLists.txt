cmake_minimum_required(VERSION 3.21)
project(okapi
    VERSION 0.1.0
    DESCRIPTION "A desktop chat client for local and cloud LLM inference backends"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Sql Multimedia WebSockets WebEngineWidgets Svg)

option(OKAPI_BUILD_TESTS "Build the unit tests" ON)
option(OKAPI_ENABLE_CLANG_TIDY "Run clang-tidy on compilation" OFF)

if(OKAPI_ENABLE_CLANG_TIDY)
    find_program(CLANG_TIDY_EXE NAMES clang-tidy)
    if(CLANG_TIDY_EXE)
        set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXE}")
    else()
        message(WARNING "clang-tidy not found, static analysis disabled")
    endif()
endif()

add_subdirectory(src)

if(OKAPI_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    add_subdirectory(tests)
endif()

include(GNUInstallDirs)
add_subdirectory(designer)
install(TARGETS okapi RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/dev.sschmidhuber.okapi.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# App icon in all standard hicolor sizes (the master okapi.png is 512x512;
# smaller sizes are pre-generated under resources/icons/hicolor/ so desktops
# never have to scale a single bitmap).
install(DIRECTORY resources/icons/hicolor
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
install(FILES packaging/linux/dev.sschmidhuber.okapi.appdata.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

if(WIN32)
    set(CPACK_PACKAGE_NAME "okapi")
    set(CPACK_PACKAGE_VENDOR "sschmidhuber")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
        "A desktop chat client for local and cloud LLM inference backends")
    set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "okapi")
    set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_SOURCE_DIR}/LICENSE)
    set(CPACK_NSIS_DISPLAY_NAME "Okapi")
    set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/sschmidhuber/__REPOOKAPI__")
    set(CPACK_NSIS_CONTACT "https://github.com/sschmidhuber/__REPOOKAPI__")
    set(CPACK_NSIS_MODIFY_PATH ON)
    set(CPACK_WIX_UPGRADE_GUID "3941672F-D06E-44CB-938F-F75357BBBDDC")
    set(CPACK_WIX_PRODUCT_ICON ${CMAKE_SOURCE_DIR}/resources/icons/okapi.ico)
    # Optional hook for packaging/windows/build-windows-linux.sh (cross-build
    # on Linux): run windeployqt at install time so `cmake --install` and
    # CPack bundle the Qt runtime automatically. OKAPI_WINDEPLOYQT must be a
    # runnable windeployqt command (on Linux a wrapper that invokes
    # windeployqt.exe through wine). The PowerShell scripts do not set it and
    # run windeployqt themselves.
    if(OKAPI_WINDEPLOYQT)
        install(CODE "
            execute_process(
                COMMAND \"${OKAPI_WINDEPLOYQT}\"
                    --release --no-translations
                    --dir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin\"
                    \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/okapi.exe\"
                RESULT_VARIABLE okapi_windeployqt_result)
            if(NOT okapi_windeployqt_result EQUAL 0)
                message(FATAL_ERROR \"windeployqt failed with exit code \${okapi_windeployqt_result}\")
            endif()
        ")
    endif()
    # Optional: bundle third-party runtime DLLs from a dependency prefix.
    # packaging/windows/build-windows-linux.sh passes OKAPI_WIN_DEPS_BIN=
    # <OKAPI_WIN_DEPS_DIR>/bin when cross-built Windows deps (poppler,
    # tesseract, libarchive, ...) are provided.
    if(OKAPI_WIN_DEPS_BIN)
        install(DIRECTORY "${OKAPI_WIN_DEPS_BIN}/" DESTINATION ${CMAKE_INSTALL_BINDIR}
                FILES_MATCHING PATTERN "*.dll")
    endif()
    include(CPack)
endif()
