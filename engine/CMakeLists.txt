set(FFMPEG_ROOT "E:/DevTools/ffmpeg/ffmpeg-master-latest-win64-lgpl-shared" CACHE PATH "LGPL FFmpeg shared root")

add_library(cc_engine STATIC
    src/VideoSource.cpp
    src/FFmpegMediaSource.cpp
    src/ScreenCaptureSource.cpp
    src/SceneGraph.cpp
    src/D3D11Compositor.cpp
    src/AudioEngine.cpp
    src/OutputPipeline.cpp
    src/PhoneCameraServer.cpp
    src/Engine.cpp
)

target_include_directories(cc_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${FFMPEG_ROOT}/include
)

target_link_directories(cc_engine PUBLIC
    ${FFMPEG_ROOT}/lib
)

if(WIN32)
    target_link_libraries(cc_engine PUBLIC
        avcodec
        avformat
        avutil
        swresample
        swscale
        d3d11
        dxgi
        d3dcompiler
        mf
        mfplat
        mfreadwrite
        mfuuid
        ole32
        uuid
        mmdevapi
        ksuser
        winmm
        advapi32
        crypt32
        shell32
        ws2_32
        iphlpapi
    )
endif()
