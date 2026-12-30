cmake_minimum_required(VERSION 3.20)
project(kate_welcome VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Network Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katewelcomeplugin MODULE
    plugin.cpp
    welcomesettings.cpp
    welcomestorage.cpp
    codingtracker.cpp
    envstatuscollector.cpp
    newsfeedfetcher.cpp
    activitychartwidget.cpp
    dashboardwidget.cpp
)
set_target_properties(katewelcomeplugin PROPERTIES PREFIX "")
target_link_libraries(katewelcomeplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Network
)
install(TARGETS katewelcomeplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()

add_executable(test_welcome
    tests/test_welcome.cpp
    welcomesettings.cpp
    welcomestorage.cpp
    codingtracker.cpp
    envstatuscollector.cpp
    newsfeedfetcher.cpp
)
target_include_directories(test_welcome PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test_welcome PRIVATE Qt6::Test Qt6::Gui Qt6::Concurrent Qt6::Network)
add_test(NAME welcome_unit COMMAND test_welcome)

add_executable(test_welcome_plugin tests/test_plugin.cpp)
target_link_libraries(test_welcome_plugin PRIVATE KF6::TextEditor KF6::CoreAddons Qt6::Test Qt6::Widgets)
target_compile_definitions(test_welcome_plugin PRIVATE PLUGIN_PATH="$<TARGET_FILE:katewelcomeplugin>")
add_dependencies(test_welcome_plugin katewelcomeplugin)
add_test(NAME welcome_plugin_integration COMMAND test_welcome_plugin)
set_tests_properties(welcome_plugin_integration PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
