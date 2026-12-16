cmake_minimum_required(VERSION 3.16)
project(Guidance LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Widgets Svg PrintSupport Network GuiPrivate)
find_package(ICU REQUIRED COMPONENTS i18n uc)
# https://github.com/pbek/qmarkdowntextedit @ 1cf4547b33ab3dbb29f4cf76a3a0ecbf3f8e2a98 (MIT)
set(md third_party/qmarkdowntextedit)
add_executable(Guidance main.cpp resources.qrc
    ${md}/qmarkdowntextedit.cpp
    ${md}/markdownhighlighter.cpp
    ${md}/qownlanguagedata.cpp
    ${md}/linenumberarea.h
    ${md}/qplaintexteditsearchwidget.cpp
    ${md}/qplaintexteditsearchwidget.ui
    ${md}/media.qrc)
set_target_properties(Guidance PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON)
target_include_directories(Guidance PRIVATE ${md})
target_link_libraries(Guidance PRIVATE Qt6::Widgets Qt6::Svg Qt6::PrintSupport Qt6::Network Qt6::GuiPrivate ICU::i18n ICU::uc)
target_compile_features(Guidance PRIVATE cxx_std_17)

option(GUIDANCE_BUILD_TESTS "Build security regression tests" OFF)
if(GUIDANCE_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(security_tests tests/security_tests.cpp)
    target_include_directories(security_tests PRIVATE ${CMAKE_SOURCE_DIR})
    set_target_properties(security_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(security_tests PRIVATE Qt6::Test Qt6::Widgets
                                                     Qt6::Network)
    target_compile_features(security_tests PRIVATE cxx_std_17)
    add_test(NAME security_tests COMMAND security_tests)
endif()
