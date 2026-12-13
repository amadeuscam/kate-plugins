cmake_minimum_required(VERSION 3.20)
project(kate-markdown-preview VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)
find_package(KF6 REQUIRED COMPONENTS
    CoreAddons
    I18n
    SyntaxHighlighting
    TextEditor
    WidgetsAddons
)

add_library(markdownrenderer STATIC
    src/markdownrenderer.cpp
    src/markdownrenderer.h
)

target_link_libraries(markdownrenderer
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        KF6::SyntaxHighlighting
)

target_include_directories(markdownrenderer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
set_target_properties(markdownrenderer PROPERTIES POSITION_INDEPENDENT_CODE ON)

kcoreaddons_add_plugin(katemarkdownpreview
    SOURCES
        src/markdownpreviewplugin.cpp
        src/markdownpreviewplugin.h
    INSTALL_NAMESPACE "kf6/ktexteditor"
)

target_link_libraries(katemarkdownpreview
    PRIVATE
        markdownrenderer
        KF6::CoreAddons
        KF6::I18n
        KF6::SyntaxHighlighting
        KF6::TextEditor
        KF6::WidgetsAddons
        Qt6::Widgets
)

target_compile_definitions(katemarkdownpreview PRIVATE TRANSLATION_DOMAIN="katemarkdownpreview")

enable_testing()
add_executable(test_markdownrenderer tests/test_markdownrenderer.cpp)
target_link_libraries(test_markdownrenderer
    PRIVATE
        markdownrenderer
        Qt6::Test
)
add_test(NAME test_markdownrenderer COMMAND test_markdownrenderer)

add_executable(test_pluginload tests/test_pluginload.cpp)
target_link_libraries(test_pluginload
    PRIVATE
        KF6::CoreAddons
        KF6::TextEditor
        Qt6::Test
)
add_test(NAME test_pluginload COMMAND test_pluginload)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
