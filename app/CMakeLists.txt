find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

set(CMAKE_AUTOMOC ON)
set(WEBVIEW2_ROOT "E:/DevTools/webview2/build/native" CACHE PATH "Microsoft WebView2 SDK root")

add_executable(CricketCoreDesktopPro WIN32
    main.cpp
    D3D11ViewportWidget.h
    D3D11ViewportWidget.cpp
    PocketBaseSession.h
    PocketBaseSession.cpp
    OverlayRenderer.h
    OverlayRenderer.cpp
    WebOverlayHost.h
    WebOverlayHost.cpp
    SocialWebDockWidget.h
    SocialWebDockWidget.cpp
    VideoSwitcherWidget.h
    VideoSwitcherWidget.cpp
    StudioConfig.h
    StudioConfig.cpp
    AuthDialog.h
    AuthDialog.cpp
    YouTubeBroadcastDialog.h
    YouTubeBroadcastDialog.cpp
    MainWindow.h
    MainWindow.cpp
)

target_include_directories(CricketCoreDesktopPro PRIVATE
    ${WEBVIEW2_ROOT}/include
)

target_link_libraries(CricketCoreDesktopPro PRIVATE
    cc_engine
    Qt6::Widgets
    Qt6::Network
)

add_custom_command(TARGET CricketCoreDesktopPro POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:CricketCoreDesktopPro>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cricket_core_pro_transparent.png"
        "$<TARGET_FILE_DIR:CricketCoreDesktopPro>/assets/cricket_core_pro_transparent.png"
)
