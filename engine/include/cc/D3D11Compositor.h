#pragma once

#include "cc/Types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace cc {

class SceneGraph;
class IVideoSource;

class D3D11Compositor {
public:
    D3D11Compositor();
    ~D3D11Compositor();

    bool initialize();
    void shutdown();

    void attachPreviewWindow(void* hwnd, uint32_t width, uint32_t height);
    void attachProgramWindow(void* hwnd, uint32_t width, uint32_t height);
    void resizePreview(uint32_t width, uint32_t height);
    void resizeProgram(uint32_t width, uint32_t height);

    void setSceneGraph(SceneGraph* graph);
    void setSourceLookup(std::function<std::shared_ptr<IVideoSource>(const std::string&)> lookup);

    // Highlight selected item with GPU border & corner handles on Preview monitor only
    void setSelectedPreviewItem(const std::string& itemId);

    // Push a transparent BGRA8 overlay frame (from CricketCore overlay renderer) directly to GPU
    void updateOverlayFrame(const VideoFrame& overlayFrame);

    // Push a top-level animated stinger/event overlay frame (rendered above scorebar & web overlay)
    void updateStingerFrame(const VideoFrame& stingerFrame);
    void clearStingerFrame();

    // Fade-to-Black (FTB) amount for Program output (0.0 = live, 1.0 = full black)
    void setFadeToBlack(float amount);
    float fadeToBlack() const;

    // Register offscreen Program output tap (for hardware encoding / recording / replay)
    void setProgramFrameCallback(std::function<void(const VideoFrame&)> cb, uint32_t outWidth = 1280, uint32_t outHeight = 720, int targetFps = 30);

    // Zero-copy GPU Program output tap: receives the compositor's BGRA8 ID3D11Texture2D* directly in VRAM.
    // Return true if consumed on GPU; return false to fall back to CPU staging readback.
    void setProgramTextureCallback(std::function<bool(void* d3d11Texture2D, uint32_t width, uint32_t height, uint64_t timestampNs)> cb,
                                   uint32_t outWidth = 1280, uint32_t outHeight = 720, int targetFps = 30);

    // Native D3D11 device pointer (ID3D11Device*) for sharing with hardware encoders
    void* nativeD3D11Device() const;

    bool startRenderLoop(int targetFps = 60);
    void stopRenderLoop();

    EngineStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace cc
