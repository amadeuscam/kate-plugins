cmake_minimum_required(VERSION 3.20)
project(kate_containers VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)
find_package(KF6Parts QUIET)

add_library(containers_core STATIC
    model.cpp
    engine.cpp
    ansi.cpp
    composeutil.cpp
    settings.cpp
    logpanel.cpp
    containerswidget.cpp
    terminalrunner.cpp
)
target_include_directories(containers_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(containers_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
)
if(TARGET KF6::Parts)
    target_link_libraries(containers_core PUBLIC KF6::Parts)
    target_compile_definitions(containers_core PUBLIC HAVE_KF6_TERMINAL_INTERFACE=1)
endif()

add_library(katecontainersplugin MODULE plugin.cpp icons.qrc)
set_target_properties(katecontainersplugin PROPERTIES PREFIX "")
target_link_libraries(katecontainersplugin PRIVATE containers_core)
install(TARGETS katecontainersplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_containers tests/test_containers.cpp icons.qrc)
target_compile_definitions(test_containers PRIVATE PLUGIN_PATH="$<TARGET_FILE:katecontainersplugin>")
target_link_libraries(test_containers PRIVATE containers_core Qt6::Test)
add_dependencies(test_containers katecontainersplugin)
add_test(NAME containers_tests COMMAND test_containers)
set_tests_properties(containers_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
