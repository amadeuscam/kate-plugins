cmake_minimum_required(VERSION 3.20)
project(kate_cursor VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katecursorplugin MODULE
    plugin.cpp
    cursorsettings.cpp
    cursoranimator.cpp
    cursoroverlay.cpp
)
set_target_properties(katecursorplugin PROPERTIES PREFIX "")
target_link_libraries(katecursorplugin PRIVATE
    KF6::TextEditor
    KF6::SyntaxHighlighting
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
)
install(TARGETS katecursorplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_cursor
    tests/test_cursor.cpp
    cursorsettings.cpp
    cursoranimator.cpp
    cursoroverlay.cpp
)
target_include_directories(test_cursor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_cursor PRIVATE PLUGIN_PATH="$<TARGET_FILE:katecursorplugin>")
target_link_libraries(test_cursor PRIVATE
    KF6::CoreAddons
    KF6::SyntaxHighlighting
    KF6::TextEditor
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Test
)
add_dependencies(test_cursor katecursorplugin)
add_test(NAME cursor_tests COMMAND test_cursor)
set_tests_properties(cursor_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
