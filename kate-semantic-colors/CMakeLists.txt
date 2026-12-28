cmake_minimum_required(VERSION 3.20)
project(kate_semantic_colors VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)

add_library(katesemanticcolorsplugin MODULE
    plugin.cpp
    semantictokens.cpp
    semantictokenclient.cpp
    fallbacktokenizer.cpp
    themepalette.cpp
)
set_target_properties(katesemanticcolorsplugin PROPERTIES PREFIX "")
target_link_libraries(katesemanticcolorsplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    KF6::SyntaxHighlighting
    Qt6::Widgets
    Qt6::Network
)
install(TARGETS katesemanticcolorsplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_semantic_colors
    tests/test_semantic_colors.cpp
    semantictokens.cpp
    fallbacktokenizer.cpp
    themepalette.cpp
)
target_include_directories(test_semantic_colors PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_semantic_colors PRIVATE PLUGIN_PATH="$<TARGET_FILE:katesemanticcolorsplugin>")
target_link_libraries(test_semantic_colors PRIVATE
    KF6::TextEditor
    KF6::SyntaxHighlighting
    Qt6::Core
    Qt6::Gui
    Qt6::Test
)
add_dependencies(test_semantic_colors katesemanticcolorsplugin)
add_test(NAME semantic_colors_tests COMMAND test_semantic_colors)
set_tests_properties(semantic_colors_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
