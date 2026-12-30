cmake_minimum_required(VERSION 3.20)
project(kate_line_blame VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Network Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katelineblameplugin MODULE
    plugin.cpp
    blameparser.cpp
    blamegutter.cpp
    gitengine.cpp
    gitgraph.cpp
    gitdelegates.cpp
    gitdiffparser.cpp
    gitdiffwidget.cpp
    gitlenswidget.cpp
    aicommitgenerator.cpp
)
set_target_properties(katelineblameplugin PROPERTIES PREFIX "")
target_link_libraries(katelineblameplugin PRIVATE
    KF6::TextEditor
    KF6::SyntaxHighlighting
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Network
)
install(TARGETS katelineblameplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_blame
    tests/test_blame.cpp
    blameparser.cpp
    gitengine.cpp
    gitgraph.cpp
    gitdiffparser.cpp
    aicommitgenerator.cpp
)
target_include_directories(test_blame PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_blame PRIVATE Qt6::Test Qt6::Gui Qt6::Network)
add_test(NAME blame_parser COMMAND test_blame)

add_executable(test_plugin tests/test_plugin.cpp)
target_link_libraries(test_plugin PRIVATE KF6::TextEditor KF6::CoreAddons Qt6::Test Qt6::Widgets)
target_compile_definitions(test_plugin PRIVATE PLUGIN_PATH="$<TARGET_FILE:katelineblameplugin>")
add_dependencies(test_plugin katelineblameplugin)
add_test(NAME plugin_integration COMMAND test_plugin)
set_tests_properties(plugin_integration PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
