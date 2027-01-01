find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(POPPLER_CPP QUIET poppler-cpp)
    pkg_check_modules(TESSERACT QUIET tesseract)
    pkg_check_modules(LIBARCHIVE QUIET libarchive)
    pkg_check_modules(QALCULATE QUIET libqalculate>=4.5)
endif()

# KSyntaxHighlighting (KF6) gives text file thumbnails full per-language
# syntax highlighting; without it a built-in fallback highlighter is used.
# Prefer the CMake package config (shipped by the KDE Flatpak runtime), fall
# back to pkg-config for distro packages.
find_package(KF6SyntaxHighlighting QUIET)
if(NOT KF6SyntaxHighlighting_FOUND AND PkgConfig_FOUND)
    pkg_check_modules(KSYNTAXHIGHLIGHTING QUIET KF6SyntaxHighlighting)
endif()
set(KSYNTAXHIGHLIGHTING_AVAILABLE OFF)
if(KF6SyntaxHighlighting_FOUND OR KSYNTAXHIGHLIGHTING_FOUND)
    set(KSYNTAXHIGHLIGHTING_AVAILABLE ON)
endif()

# pkg_check_modules leaves its output variables undefined when a module is
# missing; normalise them so the option resolution below can test them.
foreach(feature_variable POPPLER_CPP_FOUND TESSERACT_FOUND LIBARCHIVE_FOUND QALCULATE_FOUND)
    if("${${feature_variable}}" STREQUAL "")
        set(${feature_variable} OFF)
    endif()
endforeach()

# Resolve the tri-state OKAPI_WITH_* options from the top level into OKAPI_USE_*
# flags.
macro(okapi_resolve_feature feature available description)
    if(OKAPI_WITH_${feature} STREQUAL "ON" AND NOT ${available})
        message(FATAL_ERROR
            "OKAPI_WITH_${feature}=ON, but ${description} was not found")
    endif()
    if(OKAPI_WITH_${feature} STREQUAL "OFF" OR NOT ${available})
        set(OKAPI_USE_${feature} OFF)
        message(STATUS "${description}: disabled")
    else()
        set(OKAPI_USE_${feature} ON)
        message(STATUS "${description}: enabled")
    endif()
endmacro()

okapi_resolve_feature(POPPLER ${POPPLER_CPP_FOUND}
    "Poppler/poppler-cpp (PDF text extraction)")
okapi_resolve_feature(TESSERACT ${TESSERACT_FOUND}
    "tesseract (OCR text extraction)")
okapi_resolve_feature(LIBARCHIVE ${LIBARCHIVE_FOUND}
    "libarchive (MS Office document extraction)")
okapi_resolve_feature(KSYNTAXHIGHLIGHTING ${KSYNTAXHIGHLIGHTING_AVAILABLE}
    "KF6SyntaxHighlighting (syntax highlighting in text thumbnails)")
okapi_resolve_feature(QALCULATE ${QALCULATE_FOUND}
    "libqalculate (built-in mathematics tools)")

set(OKAPI_CORE_SOURCES
    core/apppaths.h
    core/message.h
    core/imagemessage.h
    core/imagemessage.cpp
    core/attachmentopener.h
    core/attachmentopener.cpp
    core/filepreview.h
    core/filepreview.cpp
    core/markdown.h
    core/markdown.cpp
    core/textextractor.h
    core/textextractor.cpp
    core/chatsession.h
    core/chatsession.cpp
    core/chattitlegenerator.h
    core/chattitlegenerator.cpp
    core/sessiongrouper.h
    core/sessiongrouper.cpp
    core/backendconfig.h
    core/backendconfig.cpp
    core/sttconfig.h
    core/sttconfig.cpp
    core/sttregistry.h
    core/sttregistry.cpp
    core/systemprompt.h
    core/systemprompt.cpp
    core/topiccontext.h
    core/topiccontext.cpp
    core/ttsconfig.h
    core/ttsconfig.cpp
    core/ttsregistry.h
    core/ttsregistry.cpp
    core/uisettings.h
    core/uisettings.cpp
    core/translationmanager.h
    core/translationmanager.cpp
    core/builtinsettings.h
    core/builtinsettings.cpp
    core/builtintoolcatalog.h
    core/builtintoolcatalog.cpp
    core/fileaccess.h
    core/fileaccess.cpp
    core/filetrash.h
    core/filetrash.cpp
    core/filetool.h
    core/filetool.cpp
    core/builtinprovider.h
    core/timetool.h
    core/timetool.cpp
    core/mathtool.h
    core/mathtool.cpp
    core/followuptool.h
    core/followuptool.cpp
    core/searchtool.h
    core/searchtool.cpp
    core/sentencesplitter.h
    core/sentencesplitter.cpp
    core/tooldebug.h
    core/tooldebug.cpp
    core/debuglog.h
    core/audioformat.h
    core/audioformat.cpp
    core/ttsplayer.h
    core/ttsplayer.cpp
    core/audiochunker.h
    core/audiochunker.cpp
    core/audiorecorder.h
    core/audiorecorder.cpp
    core/voiceinput.h
    core/voiceinput.cpp
    core/backendregistry.h
    core/backendregistry.cpp
    core/shortcutregistry.h
    core/shortcutregistry.cpp
    core/mcpprotocol.h
    core/mcplaunch.h
    core/mcplaunch.cpp
    core/mcpserverconfig.h
    core/mcpserverconfig.cpp
    core/mcpregistry.h
    core/mcpregistry.cpp
    core/prompttemplateregistry.h
    core/prompttemplateregistry.cpp
    core/mcpmanager.h
    core/mcpmanager.cpp
    core/modeldefaults.h
    core/modeldefaults.cpp
    storage/chatdatabase.h
    storage/chatdatabase.cpp

    backends/ibackend.h
    backends/sseparser.h
    backends/sseparser.cpp
    backends/sseclient.h
    backends/sseclient.cpp
    backends/ollamabackend.h
    backends/ollamabackend.cpp
    backends/openaiapibackend.h
    backends/openaiapibackend.cpp
    backends/anthropicbackend.h
    backends/anthropicbackend.cpp
    backends/geminibackend.h
    backends/geminibackend.cpp
    backends/backendfactory.h
    backends/backendfactory.cpp
    backends/mcpclient.h
    backends/mcpclient.cpp
    backends/sttclient.h
    backends/sttclient.cpp
    backends/sttstreamclient.h
    backends/sttstreamclient.cpp
    backends/ttsclient.h
    backends/ttsclient.cpp

    cli/cli.h
    cli/cli.cpp
    cli/terminalmarkdown.h
    cli/terminalmarkdown.cpp
)

add_library(okapi-core STATIC ${OKAPI_CORE_SOURCES})
target_include_directories(okapi-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(okapi-core PUBLIC Qt6::Core Qt6::Network Qt6::Sql Qt6::Gui Qt6::Multimedia Qt6::WebSockets Qt6::Svg)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(okapi-core PUBLIC Qt6::DBus)
endif()

set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/builtin-tools.json
    PROPERTIES QT_RESOURCE_ALIAS "resources/builtin-tools.json")
qt_add_resources(okapi-core "okapi_builtin_tool_resources"
    PREFIX "/"
    FILES ${CMAKE_SOURCE_DIR}/resources/builtin-tools.json)

set(OKAPI_FILEPREVIEW_ICONS
    application-x-gzip
    x-office-document
    x-office-presentation
    x-office-spreadsheet)
foreach(filepreview_icon ${OKAPI_FILEPREVIEW_ICONS})
    set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/${filepreview_icon}.svg
        PROPERTIES QT_RESOURCE_ALIAS "resources/icons/${filepreview_icon}.svg")
endforeach()
qt_add_resources(okapi-core "okapi_filepreview_resources"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/icons/application-x-gzip.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/x-office-document.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/x-office-presentation.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/x-office-spreadsheet.svg)

if(OKAPI_USE_POPPLER)
    target_compile_definitions(okapi-core PUBLIC OKAPI_HAVE_POPPLER=1)
    target_include_directories(okapi-core PUBLIC ${POPPLER_CPP_INCLUDE_DIRS})
    target_link_directories(okapi-core PUBLIC ${POPPLER_CPP_LIBRARY_DIRS})
    target_link_libraries(okapi-core PUBLIC ${POPPLER_CPP_LIBRARIES})
endif()
if(OKAPI_USE_TESSERACT)
    target_compile_definitions(okapi-core PUBLIC OKAPI_HAVE_TESSERACT=1)
    target_include_directories(okapi-core PUBLIC ${TESSERACT_INCLUDE_DIRS})
    target_link_directories(okapi-core PUBLIC ${TESSERACT_LIBRARY_DIRS})
    target_link_libraries(okapi-core PUBLIC ${TESSERACT_LIBRARIES})
endif()
if(OKAPI_USE_LIBARCHIVE)
    target_compile_definitions(okapi-core PUBLIC OKAPI_HAVE_LIBARCHIVE=1)
    target_include_directories(okapi-core PUBLIC ${LIBARCHIVE_INCLUDE_DIRS})
    target_link_directories(okapi-core PUBLIC ${LIBARCHIVE_LIBRARY_DIRS})
    target_link_libraries(okapi-core PUBLIC ${LIBARCHIVE_LIBRARIES})
endif()
if(OKAPI_USE_QALCULATE)
    target_compile_definitions(okapi-core PUBLIC OKAPI_HAVE_QALCULATE=1)
    target_include_directories(okapi-core PUBLIC ${QALCULATE_INCLUDE_DIRS})
    target_link_directories(okapi-core PUBLIC ${QALCULATE_LIBRARY_DIRS})
    target_link_libraries(okapi-core PUBLIC ${QALCULATE_LIBRARIES})
endif()
if(OKAPI_USE_KSYNTAXHIGHLIGHTING)
    target_compile_definitions(okapi-core PUBLIC OKAPI_HAVE_KSYNTAXHIGHLIGHTING=1)
    if(KF6SyntaxHighlighting_FOUND)
        target_link_libraries(okapi-core PUBLIC KF6::SyntaxHighlighting)
    else()
        target_include_directories(okapi-core PUBLIC ${KSYNTAXHIGHLIGHTING_INCLUDE_DIRS})
        target_link_directories(okapi-core PUBLIC ${KSYNTAXHIGHLIGHTING_LIBRARY_DIRS})
        target_link_libraries(okapi-core PUBLIC ${KSYNTAXHIGHLIGHTING_LIBRARIES})
    endif()
endif()

set(OKAPI_UI_SOURCES
    ui/builtinmanager.h
    ui/builtinmanager.cpp
    ui/browserview.h
    ui/browserview.cpp
    ui/builtinpage.h
    ui/builtinpage.cpp
    ui/builtinpage.ui
    ui/mainwindow.h
    ui/mainwindow.cpp
    ui/mainwindow.ui
    ui/chatview.h
    ui/chatview.cpp
    ui/webchatview.h
    ui/webchatview.cpp
    ui/chatdelegate.h
    ui/chatdelegate.cpp
    ui/composer.h
    ui/composer.cpp
    ui/composer.ui
    ui/topicdialog.h
    ui/topicdialog.cpp
    ui/topicpage.h
    ui/topicpage.cpp
    ui/topicspage.h
    ui/topicspage.cpp
    ui/followuppanel.h
    ui/followuppanel.cpp
    ui/sidebar.h
    ui/sidebar.cpp
    ui/sidebar.ui
    ui/backendpage.h
    ui/backendpage.cpp
    ui/backendpage.ui
    ui/defaultspage.h
    ui/defaultspage.cpp
    ui/defaultspage.ui
    ui/modelpickerbutton.h
    ui/modelpickerbutton.cpp
    ui/mcppage.ui
    ui/mcppage.h
    ui/mcppage.cpp
    ui/sttpage.h
    ui/sttpage.cpp
    ui/sttpage.ui
    ui/ttspage.ui
    ui/systempromptpage.h
    ui/systempromptpage.cpp
    ui/ttspage.h
    ui/ttspage.cpp
    ui/settingsdialog.h
    ui/settingsdialog.cpp
    ui/settingsdialog.ui
    ui/shortcutpage.h
    ui/shortcutpage.cpp
    ui/userinterfacepage.h
    ui/userinterfacepage.cpp
    ui/userinterfacepage.ui
    ui/systempromptpage.ui
    ui/shortcutpage.ui
    ui/theme.h
    ui/theme.cpp
    ui/prompttemplatespage.h
    ui/prompttemplatespage.cpp
    ui/prompttemplatespage.ui
)

# The UI sources live in their own static library so that both the app and
# the Qt Designer plugin (designer/) can link them.
add_library(okapi-ui STATIC ${OKAPI_UI_SOURCES})
target_include_directories(okapi-ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(okapi-ui PUBLIC okapi-core Qt6::Widgets Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Svg)

qt_add_executable(okapi
    main.cpp
)

target_compile_definitions(okapi PRIVATE OKAPI_VERSION="${OKAPI_VERSION}")
target_link_libraries(okapi PRIVATE okapi-ui)

qt_add_resources(okapi "okapi_resources"
    PREFIX "/"
    FILES
        ../resources/icons/okapi.png
        ../resources/icons/microphone.svg
        ../resources/icons/folder-new-symbolic.svg
        ../resources/icons/edit-copy-symbolic.svg
        ../resources/icons/edit-find-symbolic.svg
        ../resources/icons/document-new-symbolic.svg
        ../resources/icons/configure-symbolic.svg
        ../resources/icons/kmouth-phrase-new-symbolic.svg
        ../resources/icons/contact-new-symbolic.svg
        ../resources/icons/globe.svg
        ../resources/icons/edit-delete-symbolic.svg
        ../resources/icons/edit-entry-symbolic.svg
        ../resources/icons/pin-symbolic.svg
        ../resources/icons/date-symbolic.svg
        ../resources/icons/delete-symbolic-sidebar.svg
        ../resources/icons/document-open-folder-symbolic.svg
        ../resources/icons/settings-configure-symbolic.svg
        ../resources/icons/ai_chip.svg
        ../resources/icons/tools.svg
        ../resources/icons/general.svg
        ../resources/icons/audio-symbolic.svg
        ../resources/icons/keyboard.svg
        ../resources/icons/sidebar-expand-left-symbolic.svg
        ../resources/web/chat.html
        ../resources/web/preview.html
        ../resources/web/marked.min.js
        ../resources/web/katex.min.js
        ../resources/web/katex.min.css
        ../resources/web/auto-render.min.js
        ../resources/web/highlight.min.js
        ../resources/web/highlight-github.css
)

qt_add_resources(okapi "okapi_katex_fonts"
    PREFIX "/resources/web"
    FILES
        ../resources/web/katex-fonts/KaTeX_AMS-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Caligraphic-Bold.woff2
        ../resources/web/katex-fonts/KaTeX_Caligraphic-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Fraktur-Bold.woff2
        ../resources/web/katex-fonts/KaTeX_Fraktur-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Main-Bold.woff2
        ../resources/web/katex-fonts/KaTeX_Main-BoldItalic.woff2
        ../resources/web/katex-fonts/KaTeX_Main-Italic.woff2
        ../resources/web/katex-fonts/KaTeX_Main-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Math-BoldItalic.woff2
        ../resources/web/katex-fonts/KaTeX_Math-Italic.woff2
        ../resources/web/katex-fonts/KaTeX_SansSerif-Bold.woff2
        ../resources/web/katex-fonts/KaTeX_SansSerif-Italic.woff2
        ../resources/web/katex-fonts/KaTeX_SansSerif-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Script-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Size1-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Size2-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Size3-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Size4-Regular.woff2
        ../resources/web/katex-fonts/KaTeX_Typewriter-Regular.woff2
)

find_package(Qt6 6.5 REQUIRED COMPONENTS LinguistTools)
set(OKAPI_TRANSLATION_LANGUAGES de fr es zh_CN ja hi pt it nl hr tr)
set(OKAPI_TS_FILES)
foreach(language ${OKAPI_TRANSLATION_LANGUAGES})
    list(APPEND OKAPI_TS_FILES ${CMAKE_SOURCE_DIR}/translations/okapi_${language}.ts)
endforeach()
qt_add_lupdate(
    LUPDATE_TARGET okapi_lupdate
    TS_FILES ${OKAPI_TS_FILES}
    SOURCES ${OKAPI_CORE_SOURCES} ${OKAPI_UI_SOURCES} main.cpp
    INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}
    OPTIONS -locations none -no-ui-lines
)
qt_add_lrelease(okapi
    TS_FILES ${OKAPI_TS_FILES}
    QM_FILES_OUTPUT_VARIABLE OKAPI_QM_FILES
)
qt_add_resources(okapi "okapi_translations"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_BINARY_DIR}"
    FILES ${OKAPI_QM_FILES}
)
