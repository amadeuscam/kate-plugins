cmake_minimum_required(VERSION 3.20)
project(kate-ipynb-preview VERSION 1.0.0 LANGUAGES CXX)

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

add_library(notebookrenderer STATIC
    src/cellcardwidget.cpp
    src/cellcardwidget.h
    src/cellcodeeditor.cpp
    src/cellcodeeditor.h
    src/markdownrenderer.cpp
    src/markdownrenderer.h
    src/notebookansi.cpp
    src/notebookansi.h
    src/notebookkernel.cpp
    src/notebookkernel.h
    src/notebooklsp.cpp
    src/notebooklsp.h
    src/notebookpopups.cpp
    src/notebookpopups.h
    src/notebookrenderer.cpp
    src/notebookrenderer.h
    src/notebookwidget.cpp
    src/notebookwidget.h
)

target_link_libraries(notebookrenderer
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        KF6::SyntaxHighlighting
        KF6::I18n
        KF6::TextEditor
)

target_include_directories(notebookrenderer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(notebookrenderer PRIVATE TRANSLATION_DOMAIN="kateipynbpreview")
set_target_properties(notebookrenderer PROPERTIES POSITION_INDEPENDENT_CODE ON)

kcoreaddons_add_plugin(kateipynbpreview
    SOURCES
        src/notebookpreviewplugin.cpp
        src/notebookpreviewplugin.h
    INSTALL_NAMESPACE "kf6/ktexteditor"
)

target_link_libraries(kateipynbpreview
    PRIVATE
        notebookrenderer
        KF6::CoreAddons
        KF6::I18n
        KF6::SyntaxHighlighting
        KF6::TextEditor
        KF6::WidgetsAddons
        Qt6::Widgets
)

target_compile_definitions(kateipynbpreview PRIVATE TRANSLATION_DOMAIN="kateipynbpreview")

enable_testing()
add_executable(test_notebookrenderer tests/test_notebookrenderer.cpp)
target_link_libraries(test_notebookrenderer
    PRIVATE
        notebookrenderer
        Qt6::Test
)
add_test(NAME test_notebookrenderer COMMAND test_notebookrenderer)

add_executable(test_pluginload tests/test_pluginload.cpp)
target_link_libraries(test_pluginload
    PRIVATE
        KF6::CoreAddons
        KF6::TextEditor
        Qt6::Test
)
add_test(NAME test_pluginload COMMAND test_pluginload)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
