cmake_minimum_required(VERSION 3.20)
project(kate_signature_help VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katesignaturehelpplugin MODULE
    plugin.cpp
    signaturepopup.cpp
    sighelpclient.cpp
    signatureparser.cpp
    completionstyler.cpp
)
set_target_properties(katesignaturehelpplugin PROPERTIES PREFIX "")
target_link_libraries(katesignaturehelpplugin PRIVATE
    KF6::TextEditor
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Network
)
install(TARGETS katesignaturehelpplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_signature_help
    tests/test_signature_help.cpp
    signatureparser.cpp
    completionstyler.cpp
)
target_include_directories(test_signature_help PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_signature_help PRIVATE PLUGIN_PATH="$<TARGET_FILE:katesignaturehelpplugin>")
target_link_libraries(test_signature_help PRIVATE
    KF6::TextEditor
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Test
)
add_dependencies(test_signature_help katesignaturehelpplugin)
add_test(NAME signature_help_tests COMMAND test_signature_help)
set_tests_properties(signature_help_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
