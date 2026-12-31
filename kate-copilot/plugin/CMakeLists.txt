kcoreaddons_add_plugin(katecopilotplugin
    INSTALL_NAMESPACE "kf6/ktexteditor"
    SOURCES
        copilotconfig.cpp
        copilotclient.cpp
        ghosttextprovider.cpp
        inlineeditwidget.cpp
        agentreview.cpp
        chatrenderer.cpp
        chatsessions.cpp
        chatwidget.cpp
        configpage.cpp
        copilotplugin.cpp
        icons.qrc
)

target_compile_definitions(katecopilotplugin PRIVATE
    KATE_COPILOT_BACKEND_SCRIPT="${CMAKE_SOURCE_DIR}/backend/server.py"
)

target_link_libraries(katecopilotplugin PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    KF6::CoreAddons
    KF6::SyntaxHighlighting
    KF6::TextEditor
    KF6::XmlGui
)
