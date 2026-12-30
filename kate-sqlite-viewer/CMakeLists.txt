cmake_minimum_required(VERSION 3.20)
project(kate_sqlite_viewer VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Sql Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katesqliteviewerplugin MODULE
    plugin.cpp
    sqlitebackend.cpp
    sqliteviewerwidget.cpp
)
set_target_properties(katesqliteviewerplugin PROPERTIES PREFIX "")
target_link_libraries(katesqliteviewerplugin PRIVATE
    KF6::TextEditor
    KF6::SyntaxHighlighting
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Sql
)
install(TARGETS katesqliteviewerplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()

add_executable(test_sqlite_viewer
    tests/test_sqlite_viewer.cpp
    sqlitebackend.cpp
)
target_include_directories(test_sqlite_viewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_sqlite_viewer PRIVATE Qt6::Test Qt6::Sql)
add_test(NAME sqlite_backend_unit COMMAND test_sqlite_viewer)

add_executable(test_sqlite_plugin
    tests/test_plugin.cpp
    sqlitebackend.cpp
    sqliteviewerwidget.cpp
)
target_include_directories(test_sqlite_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_sqlite_plugin PRIVATE KF6::TextEditor KF6::SyntaxHighlighting KF6::CoreAddons Qt6::Test Qt6::Widgets Qt6::Sql)
target_compile_definitions(test_sqlite_plugin PRIVATE PLUGIN_PATH="$<TARGET_FILE:katesqliteviewerplugin>")
add_dependencies(test_sqlite_plugin katesqliteviewerplugin)
add_test(NAME sqlite_plugin_integration COMMAND test_sqlite_plugin)
set_tests_properties(sqlite_plugin_integration PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
