set(OKAPI_TESTS
    tst_backendconfig
    tst_markdown
    tst_message
    tst_imagemessage
    tst_attachmentopener
    tst_filepreview
    tst_chatsession
    tst_chatsession_tools
    tst_chattitlegenerator
    tst_sessiongrouper
    tst_backendregistry
    tst_backendfactory
    tst_ollamabackend
    tst_openaiapibackend
    tst_anthropicbackend
    tst_geminibackend
    tst_sseparser
    tst_chatdatabase
    tst_textextractor
    tst_mcpprotocol
    tst_mcplaunch
    tst_mcpserverconfig
    tst_mcpregistry
    tst_mcpserverdatabase
    tst_mcpclient
    tst_mcpmanager
    tst_sttconfig
    tst_sttregistry
    tst_systemprompt
    tst_topiccontext
    tst_voiceinput
    tst_audiochunker
    tst_sttclient
    tst_sttstreamclient
    tst_ttsconfig
    tst_ttsregistry
    tst_shortcutregistry
    tst_uisettings
    tst_translationmanager
    tst_builtinsettings
    tst_builtintoolcatalog
    tst_fileaccess
    tst_filetool
    tst_filetrash
    tst_searchtool
    tst_timetool
    tst_mathtool
    tst_followuptool
    tst_prompttemplateregistry
    tst_sentencesplitter
    tst_audioformat
    tst_ttsclient
    tst_ttsplayer
    tst_debuglog
    tst_cli
    tst_modeldefaults
    tst_uifiles)


foreach(test_name ${OKAPI_TESTS})
    add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE okapi-core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

target_compile_definitions(tst_translationmanager PRIVATE OKAPI_QM_DIR="${CMAKE_BINARY_DIR}/src")
add_dependencies(tst_translationmanager release_translations)
set(OKAPI_TEST_QM_FILE ${CMAKE_BINARY_DIR}/src/okapi_de.qm)
set_source_files_properties(${OKAPI_TEST_QM_FILE} PROPERTIES GENERATED TRUE)
qt_add_resources(tst_translationmanager "tst_translationmanager_catalogs"
    PREFIX "/i18n"
    BASE "${CMAKE_BINARY_DIR}/src"
    FILES ${OKAPI_TEST_QM_FILE})

add_executable(tst_builtinbrowser tst_builtinbrowser.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/builtinmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/browserview.cpp)
target_include_directories(tst_builtinbrowser PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_builtinbrowser PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::WebEngineWidgets)
set_source_files_properties(${CMAKE_SOURCE_DIR}/tests/fixtures/browser.html
    PROPERTIES QT_RESOURCE_ALIAS "resources/web/browser_fixture.html")
qt_add_resources(tst_builtinbrowser "tst_builtinbrowser_resources"
    PREFIX "/"
    FILES ${CMAKE_SOURCE_DIR}/tests/fixtures/browser.html)
add_test(NAME tst_builtinbrowser COMMAND tst_builtinbrowser)

add_executable(tst_followuppanel tst_followuppanel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/followuppanel.cpp)
target_include_directories(tst_followuppanel PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_followuppanel PRIVATE okapi-core Qt6::Test Qt6::Widgets)
add_test(NAME tst_followuppanel COMMAND tst_followuppanel)

add_executable(tst_topicpage tst_topicpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicpage.cpp)
target_include_directories(tst_topicpage PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_topicpage PRIVATE okapi-core Qt6::Test Qt6::Widgets)
add_test(NAME tst_topicpage COMMAND tst_topicpage)

add_executable(tst_topicspage tst_topicspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicspage.cpp)
target_include_directories(tst_topicspage PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_topicspage PRIVATE okapi-core Qt6::Test Qt6::Widgets)
add_test(NAME tst_topicspage COMMAND tst_topicspage)

add_executable(tst_topicdialog tst_topicdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicpage.cpp)
target_include_directories(tst_topicdialog PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_topicdialog PRIVATE okapi-core Qt6::Test Qt6::Widgets)
add_test(NAME tst_topicdialog COMMAND tst_topicdialog)

add_executable(tst_modelpickerbutton tst_modelpickerbutton.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/modelpickerbutton.cpp)
target_include_directories(tst_modelpickerbutton PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_modelpickerbutton PRIVATE okapi-core Qt6::Test Qt6::Widgets)
add_test(NAME tst_modelpickerbutton COMMAND tst_modelpickerbutton)

# tst_uifiles scans the .ui sources, so it needs the source dir at compile time.
target_compile_definitions(tst_uifiles PRIVATE OKAPI_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# The sidebar lives in the application target, so its test compiles the
# source directly and links against Qt Widgets. It uses themedIcon() for the
# badges and section icons, so it also compiles theme.cpp, links Qt6::Svg
# and embeds the icons like the app does.
add_executable(tst_sidebar tst_sidebar.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sidebar.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sidebar.ui
    ${CMAKE_SOURCE_DIR}/src/ui/theme.cpp)
target_include_directories(tst_sidebar PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_sidebar PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::Svg)
foreach(sidebar_icon edit-entry-symbolic pin-symbolic date-symbolic delete-symbolic-sidebar document-open-folder-symbolic edit-find-symbolic)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/${sidebar_icon}.svg
        PROPERTIES QT_RESOURCE_ALIAS "resources/icons/${sidebar_icon}.svg")
endforeach()
qt_add_resources(tst_sidebar "tst_sidebar_resources"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/icons/edit-entry-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/pin-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/date-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/delete-symbolic-sidebar.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/document-open-folder-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/edit-find-symbolic.svg)
add_test(NAME tst_sidebar COMMAND tst_sidebar)

# The chat view (and its delegate) also live in the application target; the
# test compiles them directly like tst_sidebar.
add_executable(tst_chatview tst_chatview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/chatview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/chatdelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme.cpp)
target_include_directories(tst_chatview PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_chatview PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::Svg)
add_test(NAME tst_chatview COMMAND tst_chatview)

add_executable(tst_webchatview tst_webchatview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/webchatview.cpp)
target_include_directories(tst_webchatview PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_webchatview PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::WebEngineWidgets Qt6::WebChannel)
foreach(web_asset chat.html marked.min.js katex.min.js katex.min.css highlight.min.js highlight-github.css)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/web/${web_asset}
        PROPERTIES QT_RESOURCE_ALIAS "resources/web/${web_asset}")
endforeach()
qt_add_resources(tst_webchatview "tst_webchatview_resources"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/web/chat.html
        ${CMAKE_SOURCE_DIR}/resources/web/marked.min.js
        ${CMAKE_SOURCE_DIR}/resources/web/katex.min.js
        ${CMAKE_SOURCE_DIR}/resources/web/katex.min.css
        ${CMAKE_SOURCE_DIR}/resources/web/highlight.min.js
        ${CMAKE_SOURCE_DIR}/resources/web/highlight-github.css)
add_test(NAME tst_webchatview COMMAND tst_webchatview)

# The settings dialog lives in the application target; the test compiles it
# directly like tst_sidebar and needs the page widgets it hosts.
add_executable(tst_settingsdialog tst_settingsdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/settingsdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/settingsdialog.ui
    ${CMAKE_SOURCE_DIR}/src/ui/builtinpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/builtinpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/backendpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/backendpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/defaultspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/defaultspage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/modelpickerbutton.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/mcppage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/mcppage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/shortcutpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sttpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sttpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/ttspage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/systempromptpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ttspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/userinterfacepage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/userinterfacepage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/systempromptpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/shortcutpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/prompttemplatespage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/prompttemplatespage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/theme.cpp)
target_include_directories(tst_settingsdialog PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_settingsdialog PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::WebEngineWidgets Qt6::Svg)
add_test(NAME tst_settingsdialog COMMAND tst_settingsdialog)

# The system prompt page's preview is a QWebEngineView loading
# qrc:/resources/web/preview.html, so the test embeds the web assets.
foreach(web_asset preview.html marked.min.js)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/web/${web_asset}
        PROPERTIES QT_RESOURCE_ALIAS "resources/web/${web_asset}")
endforeach()
qt_add_resources(tst_settingsdialog "tst_settingsdialog_web"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/web/preview.html
        ${CMAKE_SOURCE_DIR}/resources/web/marked.min.js)

# MainWindow lives in the application target; the test compiles it directly
# like tst_settingsdialog and needs the UI sources it pulls in.
add_executable(tst_mainwindow tst_mainwindow.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/builtinmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/browserview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/builtinpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/builtinpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/mainwindow.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/mainwindow.ui
    ${CMAKE_SOURCE_DIR}/src/ui/webchatview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/chatview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/chatdelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/composer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/composer.ui
    ${CMAKE_SOURCE_DIR}/src/ui/topicdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/topicspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/followuppanel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sidebar.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/backendpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/backendpage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/defaultspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/defaultspage.ui
    ${CMAKE_SOURCE_DIR}/src/ui/modelpickerbutton.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/mcppage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/shortcutpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sttpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/systempromptpage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ttspage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/userinterfacepage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/prompttemplatespage.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/settingsdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme.cpp)
target_include_directories(tst_mainwindow PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tst_mainwindow PRIVATE okapi-core Qt6::Test Qt6::Widgets Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Svg)
# MainWindow's bundled SVG icons must be embedded for icon assertions.
foreach(mainwindow_icon edit-entry-symbolic pin-symbolic date-symbolic delete-symbolic-sidebar document-open-folder-symbolic edit-find-symbolic globe)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/${mainwindow_icon}.svg
        PROPERTIES QT_RESOURCE_ALIAS "resources/icons/${mainwindow_icon}.svg")
endforeach()
qt_add_resources(tst_mainwindow "tst_mainwindow_resources"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/icons/edit-entry-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/pin-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/date-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/delete-symbolic-sidebar.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/document-open-folder-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/edit-find-symbolic.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/globe.svg)
add_test(NAME tst_mainwindow COMMAND tst_mainwindow)

# The settings dialog shows themed icons with bundled SVGs from the app's
# resource file; the test needs the same resources embedded to resolve them.
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/ai_chip.svg
    PROPERTIES QT_RESOURCE_ALIAS "resources/icons/ai_chip.svg")
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/tools.svg
    PROPERTIES QT_RESOURCE_ALIAS "resources/icons/tools.svg")
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/general.svg
    PROPERTIES QT_RESOURCE_ALIAS "resources/icons/general.svg")
set_source_files_properties(${CMAKE_SOURCE_DIR}/resources/icons/keyboard.svg
    PROPERTIES QT_RESOURCE_ALIAS "resources/icons/keyboard.svg")
qt_add_resources(tst_settingsdialog "okapi_resources"
    PREFIX "/"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/icons/ai_chip.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/tools.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/general.svg
        ${CMAKE_SOURCE_DIR}/resources/icons/keyboard.svg)
