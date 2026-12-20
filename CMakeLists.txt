cmake_minimum_required(VERSION 3.22)
set(GUIDANCE_VERSION "0.1.2" CACHE STRING
    "Application version (release tag without leading v; prerelease suffix allowed)")
if(NOT "${GUIDANCE_VERSION}" MATCHES
   "^v?[0-9]+(\\.[0-9]+)?(\\.[0-9]+)?(\\.[0-9]+)?([-+].+)?$")
    message(FATAL_ERROR
        "Invalid GUIDANCE_VERSION '${GUIDANCE_VERSION}': expected "
        "major[.minor[.patch[.tweak]]] with optional prerelease/build suffix")
endif()
# Release tags such as 0.1.3-beta.1 are accepted, but project(VERSION)
# and the Windows numeric resource fields require the numeric prefix.
string(REGEX REPLACE "^v" "" _guidance_version_numeric "${GUIDANCE_VERSION}")
string(REGEX REPLACE "[-+].*$" "" _guidance_version_numeric
    "${_guidance_version_numeric}")
project(Guidance VERSION ${_guidance_version_numeric} LANGUAGES CXX)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
find_package(Qt6 6.10.3 REQUIRED COMPONENTS Widgets Svg PrintSupport GuiPrivate)
find_package(ICU REQUIRED COMPONENTS i18n uc)

# https://github.com/pbek/qmarkdowntextedit @ 1cf4547b33ab3dbb29f4cf76a3a0ecbf3f8e2a98 (MIT)
# Local changes are documented in third_party/qmarkdowntextedit/PATCHES.md.
set(md third_party/qmarkdowntextedit)

function(guidance_target_defaults target)
    set_target_properties(${target} PROPERTIES
        AUTOMOC ON AUTOUIC ON AUTORCC ON
        CXX_EXTENSIONS OFF)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4
            $<$<CONFIG:Release>:/Zi>)
    endif()
endfunction()

# Layer boundaries are enforced by target visibility:
#   app -> ui -> storage -> core
# core has no UI/storage/vendored dependencies and no QtWidgets.
# The vendored Markdown editor is compiled exactly once, in guidance_ui.
add_library(guidance_core STATIC
    src/core/document.cpp
    src/core/image_utils.cpp
    src/core/markdown.cpp
    src/core/monometrics.cpp
    src/core/path_utils.cpp
    src/core/preference_keys.h
    src/core/preferences.cpp
    src/core/undohistory.cpp
    src/core/size_limits.h
    src/core/stale_lock.h)
guidance_target_defaults(guidance_core)
target_include_directories(guidance_core PUBLIC
    ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(guidance_core
    PUBLIC Qt6::Gui
    PRIVATE Qt6::GuiPrivate ICU::i18n ICU::uc)
target_precompile_headers(guidance_core PRIVATE <QtCore> <QtGui>)

# Storage owns the UI-independent EntryRecord tree; it depends only on core.
add_library(guidance_storage STATIC
    src/storage/assetrefs.cpp
    src/storage/diary_store.cpp
    src/storage/json_io.cpp)
guidance_target_defaults(guidance_storage)
target_include_directories(guidance_storage PUBLIC
    ${CMAKE_SOURCE_DIR}/src/storage)
target_link_libraries(guidance_storage PUBLIC
    guidance_core)

add_library(guidance_ui STATIC
    src/ui/editor.cpp
    src/ui/formatting.cpp
    src/ui/guidance_highlighter.cpp
    src/ui/office.cpp
    src/ui/tree.cpp
    src/ui/writing_page.cpp
    ${md}/qmarkdowntextedit.cpp
    ${md}/markdownhighlighter.cpp
    ${md}/qownlanguagedata.cpp
    ${md}/linenumberarea.h
    ${md}/qplaintexteditsearchwidget.cpp
    ${md}/qplaintexteditsearchwidget.ui)
guidance_target_defaults(guidance_ui)
target_include_directories(guidance_ui PUBLIC
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/${md})
target_link_libraries(guidance_ui
    PUBLIC guidance_storage Qt6::Widgets Qt6::PrintSupport
    PRIVATE Qt6::Svg ICU::i18n ICU::uc)
target_precompile_headers(guidance_ui PRIVATE
    <QtCore>
    <QtGui>
    <QtWidgets>
    <QtSvg>
    <QtPrintSupport>)

add_library(guidance_app STATIC src/app/diary_window.cpp)
guidance_target_defaults(guidance_app)
target_include_directories(guidance_app PUBLIC
    ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(guidance_app PUBLIC guidance_ui)

# Qt resources as an OBJECT library so the static libraries cannot
# cause the linker to drop .qrc initialisers from either final binary.
add_library(guidance_res OBJECT resources.qrc ${md}/media.qrc)
guidance_target_defaults(guidance_res)

add_executable(Guidance WIN32 src/app/main.cpp)
guidance_target_defaults(Guidance)
if(WIN32)
    # Generate the Windows version resource from project version
    # (GUIDANCE_VERSION / release tag), never from a hardcoded version.
    configure_file(resources/Guidance.rc.in
                   ${CMAKE_CURRENT_BINARY_DIR}/Guidance.rc @ONLY)
    target_sources(Guidance PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/Guidance.rc)
endif()
target_link_libraries(Guidance PRIVATE guidance_app guidance_res)
if(MSVC)
    target_link_options(Guidance PRIVATE
        $<$<CONFIG:Release>:/DEBUG>)
endif()
option(GUIDANCE_DEPLOY_RUNTIME
    "Copy the Qt runtime next to Guidance.exe (release packaging)" OFF)
if(GUIDANCE_DEPLOY_RUNTIME AND WIN32 AND TARGET Qt6::qmake)
    get_target_property(_guidance_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_guidance_qt_bin "${_guidance_qmake}" DIRECTORY)
    if(EXISTS "${_guidance_qt_bin}/windeployqt.exe")
        add_custom_command(TARGET Guidance POST_BUILD
            COMMAND "${_guidance_qt_bin}/windeployqt.exe" --no-translations
                    $<TARGET_FILE:Guidance>
            COMMENT "Deploying Qt runtime next to Guidance.exe")
    endif()
endif()

option(GUIDANCE_BUILD_TESTS "Build guidance regression tests" OFF)
if(GUIDANCE_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.10.3 REQUIRED COMPONENTS Test)
    add_executable(guidance_tests
        tests/test_main.cpp
        tests/test_assets_export.cpp
        tests/test_core.cpp
        tests/test_editor.cpp
        tests/test_markdown_document.cpp
        tests/test_mono_undo.cpp
        tests/test_naming.cpp
        tests/test_search_tables.cpp
        tests/test_storage_recovery.cpp
        tests/test_tree_order.cpp)
    guidance_target_defaults(guidance_tests)
    target_precompile_headers(guidance_tests PRIVATE
        <QtCore>
        <QtGui>
        <QtWidgets>
        <QtTest>)
    target_link_libraries(guidance_tests PRIVATE
        Qt6::Test Qt6::GuiPrivate guidance_app guidance_res)
    if(WIN32)
        add_custom_command(TARGET guidance_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Test> $<TARGET_FILE_DIR:guidance_tests>)
    endif()
    add_test(NAME guidance_tests COMMAND guidance_tests)

    if(WIN32 AND TARGET Qt6::qmake)
        # Derive the Qt/ICU runtime locations from imported targets so the
        # source tree never contains machine-specific paths.
        get_target_property(_guidance_test_qmake Qt6::qmake IMPORTED_LOCATION)
        get_filename_component(_guidance_qt_bin "${_guidance_test_qmake}" DIRECTORY)
        get_filename_component(_guidance_qt_prefix "${_guidance_qt_bin}" DIRECTORY)

        get_target_property(_guidance_icu_uc ICU::uc IMPORTED_LOCATION_RELEASE)
        if(NOT _guidance_icu_uc)
            get_target_property(_guidance_icu_uc ICU::uc IMPORTED_LOCATION)
        endif()
        if(_guidance_icu_uc)
            get_filename_component(_guidance_icu_lib_dir "${_guidance_icu_uc}" DIRECTORY)
            get_filename_component(_guidance_icu_prefix "${_guidance_icu_lib_dir}" DIRECTORY)
            set(_guidance_icu_bin "${_guidance_icu_prefix}/bin")
        endif()

        set(_guidance_font_dir "C:/Windows/Fonts")
        if(DEFINED ENV{WINDIR})
            file(TO_CMAKE_PATH "$ENV{WINDIR}/Fonts" _guidance_font_dir)
        endif()

        set(_guidance_test_env "")

        # ENVIRONMENT_MODIFICATION applies entries in order; prepend ICU first
        # so Qt stays ahead of it on PATH, matching the CI environment.
        if(_guidance_icu_bin AND EXISTS "${_guidance_icu_bin}")
            list(APPEND _guidance_test_env
                "PATH=path_list_prepend:${_guidance_icu_bin}")
        endif()
        list(APPEND _guidance_test_env
            "PATH=path_list_prepend:${_guidance_qt_bin}"
            "QT_PLUGIN_PATH=set:${_guidance_qt_prefix}/plugins"
            "QT_QPA_PLATFORM=set:offscreen"
            "QT_QPA_FONTDIR=set:${_guidance_font_dir}"
            "QT_FORCE_STDERR_LOGGING=set:1")

        set_tests_properties(guidance_tests PROPERTIES
            ENVIRONMENT_MODIFICATION "${_guidance_test_env}")
    endif()
endif()
