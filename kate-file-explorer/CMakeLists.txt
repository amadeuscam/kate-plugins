cmake_minimum_required(VERSION 3.20)
project(kate_file_explorer VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)
find_package(KF6Parts QUIET)

add_library(katefileexplorerplugin MODULE
    plugin.cpp
    explorerwidget.cpp
    explorermodel.cpp
    explorersettings.cpp
    fileops.cpp
    gitstatus.cpp
)
set_target_properties(katefileexplorerplugin PROPERTIES PREFIX "")
target_link_libraries(katefileexplorerplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
)
if(TARGET KF6::Parts)
    target_link_libraries(katefileexplorerplugin PRIVATE KF6::Parts)
    target_compile_definitions(katefileexplorerplugin PRIVATE HAVE_KF6_TERMINAL_INTERFACE=1)
endif()
install(TARGETS katefileexplorerplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_file_explorer
    tests/test_file_explorer.cpp
    explorermodel.cpp
    explorersettings.cpp
    fileops.cpp
    gitstatus.cpp
)
target_include_directories(test_file_explorer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_file_explorer PRIVATE PLUGIN_PATH="$<TARGET_FILE:katefileexplorerplugin>")
target_link_libraries(test_file_explorer PRIVATE
    KF6::CoreAddons
    KF6::TextEditor
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Test
)
add_dependencies(test_file_explorer katefileexplorerplugin)
add_test(NAME file_explorer_tests COMMAND test_file_explorer)
set_tests_properties(file_explorer_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
