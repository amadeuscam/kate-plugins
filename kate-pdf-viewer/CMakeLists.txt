cmake_minimum_required(VERSION 3.20)
project(kate_pdf_viewer VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Test)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
find_package(KF6TextEditor REQUIRED)
find_package(KF6XmlGui REQUIRED)

add_library(katepdfviewerplugin MODULE
    plugin.cpp
    pdfbackend.cpp
    pdfviewerwidget.cpp
)
set_target_properties(katepdfviewerplugin PROPERTIES PREFIX "")
target_link_libraries(katepdfviewerplugin PRIVATE
    KF6::TextEditor
    KF6::SyntaxHighlighting
    KF6::CoreAddons
    KF6::XmlGui
    Qt6::Widgets
    Qt6::Concurrent
)
install(TARGETS katepdfviewerplugin LIBRARY DESTINATION lib64/qt6/plugins/kf6/ktexteditor)

enable_testing()
add_executable(test_pdf_viewer
    tests/test_pdf_viewer.cpp
    pdfbackend.cpp
    pdfviewerwidget.cpp
)
target_include_directories(test_pdf_viewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(test_pdf_viewer PRIVATE PLUGIN_PATH="$<TARGET_FILE:katepdfviewerplugin>")
target_link_libraries(test_pdf_viewer PRIVATE
    KF6::CoreAddons
    KF6::SyntaxHighlighting
    KF6::TextEditor
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Test
)
add_dependencies(test_pdf_viewer katepdfviewerplugin)
add_test(NAME pdf_viewer_tests COMMAND test_pdf_viewer)
set_tests_properties(pdf_viewer_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
