cmake_minimum_required(VERSION 3.20)
project(kate-copilot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
find_package(KF6 REQUIRED COMPONENTS CoreAddons SyntaxHighlighting TextEditor XmlGui)

add_subdirectory(plugin)

# Install Python backend into share/kate-copilot/backend
install(
    DIRECTORY ${CMAKE_SOURCE_DIR}/backend/
    DESTINATION ${KDE_INSTALL_DATADIR}/kate-copilot/backend
    FILES_MATCHING
    PATTERN "*.py"
    PATTERN "__pycache__" EXCLUDE
    PATTERN "tests" EXCLUDE
)

install(
    FILES ${CMAKE_SOURCE_DIR}/plugin/icons/kate-copilot.svg
    DESTINATION ${KDE_INSTALL_ICONDIR}/hicolor/scalable/apps
)
