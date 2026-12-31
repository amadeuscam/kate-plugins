cmake_minimum_required(VERSION 3.20)
project(kate_python_env VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)
find_package(KF6Parts QUIET)

add_library(katepythonenvplugin MODULE
    plugin.cpp
    envdetector.cpp
)
set_target_properties(katepythonenvplugin PROPERTIES PREFIX "")
target_link_libraries(katepythonenvplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Concurrent
)
if(TARGET KF6::Parts)
    target_link_libraries(katepythonenvplugin PRIVATE KF6::Parts)
    target_compile_definitions(katepythonenvplugin PRIVATE HAVE_KF6_TERMINAL_INTERFACE=1)
endif()
install(TARGETS katepythonenvplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_python_env
    tests/test_python_env.cpp
    envdetector.cpp
)
target_include_directories(test_python_env PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_python_env PRIVATE PLUGIN_PATH="$<TARGET_FILE:katepythonenvplugin>")
target_link_libraries(test_python_env PRIVATE
    Qt6::Core
    Qt6::Widgets
    Qt6::Test
    KF6::CoreAddons
)
if(TARGET KF6::Parts)
    target_link_libraries(test_python_env PRIVATE KF6::Parts)
    target_compile_definitions(test_python_env PRIVATE HAVE_KF6_TERMINAL_INTERFACE=1)
endif()
add_dependencies(test_python_env katepythonenvplugin)
add_test(NAME python_env_tests COMMAND test_python_env)
set_tests_properties(python_env_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
