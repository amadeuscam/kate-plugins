cmake_minimum_required(VERSION 3.20)
project(kate-vscode-keybindings LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
find_package(Qt6 REQUIRED COMPONENTS Widgets Test)
find_package(KF6 REQUIRED COMPONENTS CoreAddons I18n SyntaxHighlighting TextEditor XmlGui)

add_library(vscodekeymap STATIC src/keymap.cpp src/keymap.h)
set_target_properties(vscodekeymap PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(vscodekeymap PUBLIC src)
target_link_libraries(vscodekeymap PUBLIC Qt6::Widgets KF6::I18n KF6::SyntaxHighlighting KF6::TextEditor KF6::XmlGui)

kcoreaddons_add_plugin(katevscodekeybindings
    SOURCES src/plugin.cpp
    INSTALL_NAMESPACE "kf6/ktexteditor")
target_link_libraries(katevscodekeybindings PRIVATE vscodekeymap KF6::CoreAddons)
target_compile_definitions(vscodekeymap PRIVATE TRANSLATION_DOMAIN="katevscodekeybindings")

enable_testing()
add_executable(test_keymap tests/test_keymap.cpp)
target_link_libraries(test_keymap PRIVATE vscodekeymap Qt6::Test KF6::CoreAddons)
add_dependencies(test_keymap katevscodekeybindings)
add_test(NAME keymap COMMAND test_keymap)
