cmake_minimum_required(VERSION 3.16)
project(Guidance LANGUAGES CXX)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
find_package(Qt6 6.10 REQUIRED COMPONENTS Widgets Svg PrintSupport GuiPrivate)
find_package(ICU REQUIRED COMPONENTS i18n uc)

# https://github.com/pbek/qmarkdowntextedit @ 1cf4547b33ab3dbb29f4cf76a3a0ecbf3f8e2a98 (MIT)
# Local changes are documented in third_party/qmarkdowntextedit/PATCHES.md.
set(md third_party/qmarkdowntextedit)

function(guidance_target_defaults target)
    set_target_properties(${target} PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4
            $<$<CONFIG:Release>:/Zi>)
    endif()
endfunction()

# Shared core/storage library used by both the application and the tests.
# The vendored Markdown sources are compiled exactly once, here.
add_library(guidance_core STATIC
    src/core/document.cpp
    src/core/image_utils.cpp
    src/core/size_limits.h
    src/core/stale_lock.h
    src/core/markdown.cpp
    src/core/path_utils.cpp
    src/core/preferences.cpp
    src/core/undohistory.cpp
    src/storage/assetrefs.cpp
    src/storage/diary_store.cpp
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
guidance_target_defaults(guidance_core)
target_include_directories(guidance_core PUBLIC
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/storage
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/app
    ${CMAKE_SOURCE_DIR}
    ${md})
target_link_libraries(guidance_core PUBLIC
    Qt6::Widgets Qt6::Svg Qt6::PrintSupport Qt6::GuiPrivate ICU::i18n ICU::uc)

# Qt resources as an OBJECT library so the static guidance_core cannot
# cause the linker to drop .qrc initialisers from either final binary.
add_library(guidance_res OBJECT resources.qrc ${md}/media.qrc)
guidance_target_defaults(guidance_res)

add_executable(Guidance WIN32 src/app/main.cpp src/app/diary_window.cpp)
guidance_target_defaults(Guidance)
if(WIN32)
    target_sources(Guidance PRIVATE resources/Guidance.rc)
endif()
target_link_libraries(Guidance PRIVATE guidance_core guidance_res)
if(MSVC)
    target_link_options(Guidance PRIVATE
        $<$<CONFIG:Release>:/DEBUG>)
endif()
if(WIN32 AND TARGET Qt6::qmake)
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
    find_package(Qt6 6.10 REQUIRED COMPONENTS Test)
    add_executable(guidance_tests
        tests/test_main.cpp
        tests/test_assets_export.cpp
        tests/test_core.cpp
        tests/test_editor.cpp
        tests/test_markdown_document.cpp
        tests/test_mono_undo.cpp
        tests/test_naming.cpp
        tests/test_search_tables.cpp
        tests/test_storage_recovery.cpp)
    guidance_target_defaults(guidance_tests)
    target_link_libraries(guidance_tests PRIVATE Qt6::Test guidance_core guidance_res)
    add_custom_command(TARGET guidance_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Test> $<TARGET_FILE_DIR:guidance_tests>)
    add_test(NAME guidance_tests COMMAND guidance_tests)
endif()
