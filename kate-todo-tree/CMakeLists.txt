cmake_minimum_required(VERSION 3.20)
project(kate_todo_tree VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katetodotreeplugin MODULE
    plugin.cpp
    todowidget.cpp
    todoscanner.cpp
)
set_target_properties(katetodotreeplugin PROPERTIES PREFIX "")
target_link_libraries(katetodotreeplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
)
install(TARGETS katetodotreeplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_todo_tree
    tests/test_todo_tree.cpp
    todoscanner.cpp
)
target_include_directories(test_todo_tree PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_todo_tree PRIVATE PLUGIN_PATH="$<TARGET_FILE:katetodotreeplugin>")
target_link_libraries(test_todo_tree PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Test
)
add_dependencies(test_todo_tree katetodotreeplugin)
add_test(NAME todo_tree_tests COMMAND test_todo_tree)
set_tests_properties(todo_tree_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
