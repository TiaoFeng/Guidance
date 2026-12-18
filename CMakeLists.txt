cmake_minimum_required(VERSION 3.16)
project(Guidance LANGUAGES CXX)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
find_package(Qt6 REQUIRED COMPONENTS Widgets Svg PrintSupport GuiPrivate)
find_package(ICU REQUIRED COMPONENTS i18n uc)
# https://github.com/pbek/qmarkdowntextedit @ 1cf4547b33ab3dbb29f4cf76a3a0ecbf3f8e2a98 (MIT)
set(md third_party/qmarkdowntextedit)
add_executable(Guidance WIN32 main.cpp resources.qrc
    ${md}/qmarkdowntextedit.cpp
    ${md}/markdownhighlighter.cpp
    ${md}/qownlanguagedata.cpp
    ${md}/linenumberarea.h
    ${md}/qplaintexteditsearchwidget.cpp
    ${md}/qplaintexteditsearchwidget.ui
    ${md}/media.qrc)
if(WIN32)
    target_sources(Guidance PRIVATE resources/Guidance.rc)
endif()
set_target_properties(Guidance PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
target_include_directories(Guidance PRIVATE ${CMAKE_SOURCE_DIR} ${md})
target_link_libraries(Guidance PRIVATE Qt6::Widgets Qt6::Svg Qt6::PrintSupport Qt6::GuiPrivate ICU::i18n ICU::uc)
target_compile_features(Guidance PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(Guidance PRIVATE /W4
        $<$<CONFIG:Release>:/Zi>)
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

option(GUIDANCE_BUILD_TESTS "Build security regression tests" OFF)
if(GUIDANCE_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(security_tests tests/security_tests.cpp
        ${md}/qmarkdowntextedit.cpp
        ${md}/markdownhighlighter.cpp
        ${md}/qownlanguagedata.cpp
        ${md}/linenumberarea.h
        ${md}/qplaintexteditsearchwidget.cpp
        ${md}/qplaintexteditsearchwidget.ui
        ${md}/media.qrc)
    target_include_directories(security_tests PRIVATE ${CMAKE_SOURCE_DIR} ${md})
    set_target_properties(security_tests PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
    target_link_libraries(security_tests PRIVATE Qt6::Test Qt6::Widgets
                                                     Qt6::Svg Qt6::PrintSupport
                                                     Qt6::GuiPrivate ICU::i18n ICU::uc)
    target_compile_features(security_tests PRIVATE cxx_std_17)
    add_custom_command(TARGET security_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Test> $<TARGET_FILE_DIR:security_tests>)
    add_test(NAME security_tests COMMAND security_tests)
endif()
