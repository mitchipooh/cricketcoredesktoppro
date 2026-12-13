#include "cc/D3D11Compositor.h"
#include "cc/SceneGraph.h"
#include "cc/VideoSource.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#endif

namespace cc {

namespace {

#ifdef _WIN32
const char* kQuadVertexShader = R"(
struct VSInput {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
};
struct PSInput {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
cbuffer QuadParams : register(b0) {
    float4 rect;    // x, y, w, h in normalized [0..1] top-left coords
    float4 color;   // r, g, b, alpha multiplier
    float4 uvRect;  // u0, v0, uW, vH for OBS-style edge cropping
};
PSInput main(VSInput input) {
    PSInput output;
    float nx = rect.x + input.pos.x * rect.z;
    float ny = rect.y + input.pos.y * rect.w;
    output.pos = float4(nx * 2.0f - 1.0f, 1.0f - ny * 2.0f, 0.0f, 1.0f);
    output.uv = uvRect.xy + input.uv * uvRect.zw;
    return output;
}
)";

const char* kQuadPixelShader = R"(
Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);
cbuffer QuadParams : register(b0) {
    float4 rect;
    float4 color;
    float4 uvRect;
};
struct PSInput {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
float4 main(PSInput input) : SV_TARGET {
    float4 sampleColor = tex0.Sample(samp0, input.uv);
    return float4(sampleColor.rgb * color.rgb, sampleColor.a * color.a);
}
)";

struct QuadVertex {
    float x, y;
    float u, v;
};

struct alignas(16) QuadConstants {
    float rect[4];
    float color[4];
    float uvRect[4];
};

std::string wideToUtf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), size, nullptr, nullptr);
    return out;
}

template <typename T>
void safeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}
#endif

} // namespace

struct D3D11Compositor::Impl {
#ifdef _WIN32
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIFactory* factory = nullptr;

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* inputLayout = nullptr;
    ID3D11Buffer* vertexBuffer = nullptr;
    ID3D11Buffer* constantBuffer = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11BlendState* blendState = nullptr;

    struct ViewportTarget {
        HWND hwnd = nullptr;
        IDXGISwapChain* swapChain = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        bool pendingAttach = false;
        bool pendingResize = false;
    };

    ViewportTarget preview;
    ViewportTarget program;

    struct GpuTexture {
        std::weak_ptr<IVideoSource> owner;
        uint64_t revision = 0;
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    std::unordered_map<std::string, GpuTexture> sourceTextures;
    GpuTexture overlayTexture;
    GpuTexture stingerTexture;
    GpuTexture whitePixelTexture;
    std::string selectedPreviewItemId;

    // Offscreen Program output tap (1280x720 BGRA8 -> Encoder)
    ID3D11Texture2D* offscreenTex = nullptr;
    ID3D11RenderTargetView* offscreenRtv = nullptr;
    ID3D11Texture2D* stagingTex = nullptr;
    uint32_t outWidth = 1280;
    uint32_t outHeight = 720;
    int outFps = 30;
    std::function<void(const VideoFrame&)> programFrameCallback;
    std::function<bool(void*, uint32_t, uint32_t, uint64_t)> programTextureCallback;
#endif

    std::mutex stateMutex;
    std::mutex overlayMutex;
    VideoFrame pendingOverlay;
    bool overlayDirty = false;
    bool hasOverlay = false;

    std::mutex stingerMutex;
    VideoFrame pendingStinger;
    bool stingerDirty = false;
    bool stingerClearRequested = false;
    bool hasStinger = false;
    std::atomic<float> fadeToBlack{0.0f};

    SceneGraph* sceneGraph = nullptr;
    std::function<std::shared_ptr<IVideoSource>(const std::string&)> sourceLookup;

    std::atomic<bool> running{false};
    std::thread renderThread;
    int targetFps = 60;

    mutable std::mutex statsMutex;
    EngineStats stats;

#ifdef _WIN32
    bool createSwapChainForTarget(ViewportTarget& target, HWND hwnd, uint32_t w, uint32_t h) {
        safeRelease(target.rtv);
        safeRelease(target.swapChain);
        target.hwnd = hwnd;
        target.width = std::max<uint32_t>(w, 16);
        target.height = std::max<uint32_t>(h, 16);
        target.pendingResize = false;

        if (!device || !factory || !hwnd) return false;

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = target.width;
        sd.BufferDesc.Height = target.height;
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        if (FAILED(factory->CreateSwapChain(device, &sd, &target.swapChain))) {
            return false;
        }
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);

        ID3D11Texture2D* backBuffer = nullptr;
        if (SUCCEEDED(target.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer)))) {
            device->CreateRenderTargetView(backBuffer, nullptr, &target.rtv);
            backBuffer->Release();
        }
        return target.rtv != nullptr;
    }

    void handlePendingResize(ViewportTarget& target) {
        if (!target.pendingResize || !target.swapChain) return;
        target.pendingResize = false;
        if (context) {
            ID3D11RenderTargetView* nullRtv = nullptr;
            context->OMSetRenderTargets(1, &nullRtv, nullptr);
            context->Flush();
        }
        safeRelease(target.rtv);
        const uint32_t w = std::max<uint32_t>(target.width, 16);
        const uint32_t h = std::max<uint32_t>(target.height, 16);
        if (SUCCEEDED(target.swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) {
            ID3D11Texture2D* backBuffer = nullptr;
            if (SUCCEEDED(target.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer)))) {
                device->CreateRenderTargetView(backBuffer, nullptr, &target.rtv);
                backBuffer->Release();
            }
        }
        if (!target.rtv && target.hwnd) {
            // Fallback: recreate swap chain if ResizeBuffers failed so viewport never goes blank/white
            createSwapChainForTarget(target, target.hwnd, w, h);
        }
    }

    bool uploadFrameToTexture(GpuTexture& gpuTex, const VideoFrame& frame) {
        if (!device || !context || !frame.isValid()) return false;
        if (!gpuTex.tex || gpuTex.width != frame.width || gpuTex.height != frame.height) {
            safeRelease(gpuTex.srv);
            safeRelease(gpuTex.tex);

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = frame.width;
            desc.Height = frame.height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

            if (FAILED(device->CreateTexture2D(&desc, nullptr, &gpuTex.tex))) {
                return false;
            }
            if (FAILED(device->CreateShaderResourceView(gpuTex.tex, nullptr, &gpuTex.srv))) {
                safeRelease(gpuTex.tex);
                return false;
            }
            gpuTex.width = frame.width;
            gpuTex.height = frame.height;
        }

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context->Map(gpuTex.tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            const uint32_t rowBytes = frame.width * 4;
            for (uint32_t y = 0; y < frame.height; ++y) {
                std::memcpy(
                    static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                    frame.data.data() + static_cast<size_t>(y) * frame.stride,
                    rowBytes);
            }
            context->Unmap(gpuTex.tex, 0);
            return true;
        }
        return false;
    }

    void drawTexturedQuad(ID3D11ShaderResourceView* srv, float x, float y, float w, float h, float alpha,
                          float r = 1.0f, float g = 1.0f, float b = 1.0f,
                          float u0 = 0.0f, float v0 = 0.0f, float uW = 1.0f, float vH = 1.0f) {
        if (!srv || !context) return;

        QuadConstants cb{};
        cb.rect[0] = x;
        cb.rect[1] = y;
        cb.rect[2] = w;
        cb.rect[3] = h;
        cb.color[0] = r;
        cb.color[1] = g;
        cb.color[2] = b;
        cb.color[3] = alpha;
        cb.uvRect[0] = u0;
        cb.uvRect[1] = v0;
        cb.uvRect[2] = uW;
        cb.uvRect[3] = vH;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context->Map(constantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            context->Unmap(constantBuffer, 0);
        }

        context->VSSetConstantBuffers(0, 1, &constantBuffer);
        context->PSSetConstantBuffers(0, 1, &constantBuffer);
        context->PSSetShaderResources(0, 1, &srv);
        context->Draw(4, 0);

        ID3D11ShaderResourceView* nullSrv = nullptr;
        context->PSSetShaderResources(0, 1, &nullSrv);
    }

    void renderSceneItems(const Scene& scene, float masterAlpha,
                          float offsetX = 0.0f, float offsetY = 0.0f, float scale = 1.0f) {
        if (!sourceLookup || masterAlpha <= 0.001f) return;
        for (const auto& item : scene.items) {
            if (!item.visible) continue;
            auto src = sourceLookup(item.sourceId);
            if (!src) continue;

            VideoFrame frame;
            auto& gpuTex = sourceTextures[item.sourceId];
            const auto revision = src->frameRevision();
            if (!revision || revision != gpuTex.revision || gpuTex.owner.lock() != src) {
                if (src->latestFrame(frame) && uploadFrameToTexture(gpuTex, frame)) {
                    gpuTex.revision = revision;
                    gpuTex.owner = src;
                }
            }
            auto it = sourceTextures.find(item.sourceId);
            if (it != sourceTextures.end() && it->second.srv) {
                const float cx = 0.5f;
                const float cy = 0.5f;
                const float sx = cx + (item.x - cx) * scale + offsetX;
                const float sy = cy + (item.y - cy) * scale + offsetY;
                const float sw = item.width * scale;
                const float sh = item.height * scale;
                const float cl = std::clamp(item.cropLeft, 0.0f, 0.92f);
                const float cr = std::clamp(item.cropRight, 0.0f, 0.92f - cl);
                const float ct = std::clamp(item.cropTop, 0.0f, 0.92f);
                const float cb = std::clamp(item.cropBottom, 0.0f, 0.92f - ct);
                const float qx = sx + sw * cl;
                const float qy = sy + sh * ct;
                const float qw = sw * (1.0f - cl - cr);
                const float qh = sh * (1.0f - ct - cb);
                drawTexturedQuad(it->second.srv, qx, qy, qw, qh, item.opacity * masterAlpha,
                                 1.0f, 1.0f, 1.0f, cl, ct, 1.0f - cl - cr, 1.0f - ct - cb);
            }
        }
    }

    void renderTransitionedScenes(const std::optional<Scene>& fromOpt, const std::optional<Scene>& toOpt,
                                  TransitionType type, float progress) {
        const float p = std::clamp(progress, 0.0f, 1.0f);
        const float t = p * p * (3.0f - 2.0f * p); // smoothstep ease

        switch (type) {
        case TransitionType::SlideLeft:
            if (fromOpt) renderSceneItems(*fromOpt, 1.0f, -t, 0.0f, 1.0f);
            if (toOpt) renderSceneItems(*toOpt, 1.0f, 1.0f - t, 0.0f, 1.0f);
            break;
        case TransitionType::SlideRight:
            if (fromOpt) renderSceneItems(*fromOpt, 1.0f, t, 0.0f, 1.0f);
            if (toOpt) renderSceneItems(*toOpt, 1.0f, t - 1.0f, 0.0f, 1.0f);
            break;
        case TransitionType::ZoomIn:
            if (fromOpt) renderSceneItems(*fromOpt, 1.0f - t, 0.0f, 0.0f, 1.0f + 0.08f * t);
            if (toOpt) renderSceneItems(*toOpt, t, 0.0f, 0.0f, 0.76f + 0.24f * t);
            break;
        case TransitionType::DipToBlack:
            if (t < 0.5f) {
                if (fromOpt) renderSceneItems(*fromOpt, 1.0f - t * 2.0f);
            } else {
                if (toOpt) renderSceneItems(*toOpt, (t - 0.5f) * 2.0f);
            }
            break;
        case TransitionType::Fade:
        case TransitionType::Cut:
        default:
            if (fromOpt) renderSceneItems(*fromOpt, 1.0f - t);
            if (toOpt) renderSceneItems(*toOpt, t);
            break;
        }
    }

    void drawSelectionHandles(const Scene& scene) {
        if (selectedPreviewItemId.empty() || !whitePixelTexture.srv) return;
        for (const auto& item : scene.items) {
            if (item.id != selectedPreviewItemId || !item.visible) continue;
            const float bw = 0.004f;
            const float bh = 0.007f;
            // Emerald selection rectangle (#10B981)
            drawTexturedQuad(whitePixelTexture.srv, item.x, item.y, item.width, bh, 0.95f, 0.06f, 0.73f, 0.51f);
            drawTexturedQuad(whitePixelTexture.srv, item.x, item.y + item.height - bh, item.width, bh, 0.95f, 0.06f, 0.73f, 0.51f);
            drawTexturedQuad(whitePixelTexture.srv, item.x, item.y, bw, item.height, 0.95f, 0.06f, 0.73f, 0.51f);
            drawTexturedQuad(whitePixelTexture.srv, item.x + item.width - bw, item.y, bw, item.height, 0.95f, 0.06f, 0.73f, 0.51f);

            // 4 bright white corner resize handles
            const float hw = 0.018f;
            const float hh = 0.032f;
            const float cx[2] = {item.x - hw * 0.5f, item.x + item.width - hw * 0.5f};
            const float cy[2] = {item.y - hh * 0.5f, item.y + item.height - hh * 0.5f};
            for (float hx : cx) {
                for (float hy : cy) {
                    drawTexturedQuad(whitePixelTexture.srv, hx, hy, hw, hh, 1.0f, 1.0f, 1.0f, 1.0f);
                }
            }
            break;
        }
    }

    void renderViewport(ViewportTarget& target, const std::string& sceneId,
                        bool applyTransition, const std::string& fromSceneId, float progress,
                        bool drawOverlay, bool drawSelection = false) {
        if (target.pendingAttach && target.hwnd) {
            target.pendingAttach = false;
            createSwapChainForTarget(target, target.hwnd, target.width, target.height);
        }
        handlePendingResize(target);
        if (!target.rtv || !target.swapChain || !context) return;

        const float clearColor[4] = {0.05f, 0.07f, 0.11f, 1.0f};
        context->OMSetRenderTargets(1, &target.rtv, nullptr);
        context->ClearRenderTargetView(target.rtv, clearColor);

        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>(target.width);
        vp.Height = static_cast<float>(target.height);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        context->RSSetViewports(1, &vp);

        UINT stride = sizeof(QuadVertex);
        UINT offset = 0;
        context->IASetInputLayout(inputLayout);
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        context->PSSetSamplers(0, 1, &sampler);
        const float blendFactor[4] = {0, 0, 0, 0};
        context->OMSetBlendState(blendState, blendFactor, 0xFFFFFFFF);

        if (sceneGraph) {
            if (applyTransition && !fromSceneId.empty()) {
                renderTransitionedScenes(sceneGraph->getTransitionFromSceneCopy(),
                                         sceneGraph->getProgramSceneCopy(),
                                         sceneGraph->transitionType(), progress);
            } else if (auto scene = drawOverlay ? sceneGraph->getProgramSceneCopy()
                                                : sceneGraph->getSceneCopy(sceneId)) {
                renderSceneItems(*scene, 1.0f);
                if (drawSelection) {
                    drawSelectionHandles(*scene);
                }
            }
        }

        if (drawOverlay && hasOverlay && overlayTexture.srv) {
            drawTexturedQuad(overlayTexture.srv, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
        }
        if (drawOverlay && hasStinger && stingerTexture.srv) {
            drawTexturedQuad(stingerTexture.srv, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
        }
        if (drawOverlay && whitePixelTexture.srv) {
            const float ftb = std::clamp(fadeToBlack.load(), 0.0f, 1.0f);
            if (ftb > 0.001f) {
                drawTexturedQuad(whitePixelTexture.srv, 0.0f, 0.0f, 1.0f, 1.0f, ftb, 0.0f, 0.0f, 0.0f);
            }
        }

        target.swapChain->Present(0, 0);

        // Unbind RTV after Present so a subsequent ResizeBuffers never fails with DXGI_ERROR_INVALID_CALL
        ID3D11RenderTargetView* nullRtv = nullptr;
        context->OMSetRenderTargets(1, &nullRtv, nullptr);
    }

    bool ensureOffscreenTap(bool needStaging) {
        if (!device) return false;
        if (!offscreenTex || !offscreenRtv) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = outWidth;
            td.Height = outHeight;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &offscreenTex))) return false;
            if (FAILED(device->CreateRenderTargetView(offscreenTex, nullptr, &offscreenRtv))) return false;
        }
        if (needStaging && !stagingTex) {
            D3D11_TEXTURE2D_DESC sd{};
            sd.Width = outWidth;
            sd.Height = outHeight;
            sd.MipLevels = 1;
            sd.ArraySize = 1;
            sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&sd, nullptr, &stagingTex))) return false;
        }
        return true;
    }

    bool renderProgramOffscreenTexture(const std::string& sceneId, bool applyTransition,
                                       const std::string& fromSceneId, float progress) {
        if (!ensureOffscreenTap(false) || !context) return false;

        const float clearColor[4] = {0.05f, 0.07f, 0.11f, 1.0f};
        context->OMSetRenderTargets(1, &offscreenRtv, nullptr);
        context->ClearRenderTargetView(offscreenRtv, clearColor);

        D3D11_VIEWPORT vp{};
        vp.Width = static_cast<float>(outWidth);
        vp.Height = static_cast<float>(outHeight);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        context->RSSetViewports(1, &vp);

        UINT stride = sizeof(QuadVertex);
        UINT offset = 0;
        context->IASetInputLayout(inputLayout);
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        context->PSSetSamplers(0, 1, &sampler);
        const float blendFactor[4] = {0, 0, 0, 0};
        context->OMSetBlendState(blendState, blendFactor, 0xFFFFFFFF);

        if (sceneGraph) {
            if (applyTransition && !fromSceneId.empty()) {
                renderTransitionedScenes(sceneGraph->getTransitionFromSceneCopy(),
                                         sceneGraph->getProgramSceneCopy(),
                                         sceneGraph->transitionType(), progress);
            } else if (auto scene = sceneGraph->getProgramSceneCopy()) {
                renderSceneItems(*scene, 1.0f);
            }
        }
        if (hasOverlay && overlayTexture.srv) {
            drawTexturedQuad(overlayTexture.srv, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
        }
        if (hasStinger && stingerTexture.srv) {
            drawTexturedQuad(stingerTexture.srv, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
        }

        // Unbind RTV so VideoProcessorBlt can read offscreenTex cleanly without D3D11 hazard
        ID3D11RenderTargetView* nullRtv = nullptr;
        context->OMSetRenderTargets(1, &nullRtv, nullptr);
        return true;
    }

    bool readbackOffscreenToCpu(VideoFrame& outFrame) {
        if (!ensureOffscreenTap(true) || !context || !stagingTex || !offscreenTex) return false;
        context->CopyResource(stagingTex, offscreenTex);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(stagingTex, 0, D3D11_MAP_READ, 0, &mapped))) return false;

        outFrame.width = outWidth;
        outFrame.height = outHeight;
        outFrame.stride = outWidth * 4;
        outFrame.format = PixelFormat::BGRA8;
        outFrame.timestampNs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        outFrame.data.resize(static_cast<size_t>(outWidth) * outHeight * 4);

        const uint32_t rowBytes = outWidth * 4;
        for (uint32_t y = 0; y < outHeight; ++y) {
            std::memcpy(
                outFrame.data.data() + static_cast<size_t>(y) * rowBytes,
                static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                rowBytes);
        }
        context->Unmap(stagingTex, 0);
        return true;
    }
#endif

    void loop() {
#ifdef _WIN32
        timeBeginPeriod(1); // 1ms Windows timer precision for rock-solid 30/60 FPS render & capture clock
#endif
        using clock = std::chrono::steady_clock;
        auto lastFrameTime = clock::now();
        auto nextFrameTick = lastFrameTime;
        auto nextTapTick = lastFrameTime;
        auto fpsWindowStart = lastFrameTime;
        uint64_t framesInWindow = 0;

        while (running.load()) {
            const auto frameStart = clock::now();
            const double deltaMs = std::chrono::duration<double, std::milli>(frameStart - lastFrameTime).count();
            lastFrameTime = frameStart;

            if (sceneGraph) {
                sceneGraph->updateTransition(deltaMs);
            }

#ifdef _WIN32
            VideoFrame tappedFrame;
            std::function<void(const VideoFrame&)> tapCb;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                {
                    std::lock_guard<std::mutex> olock(overlayMutex);
                    if (overlayDirty && pendingOverlay.isValid()) {
                        hasOverlay = uploadFrameToTexture(overlayTexture, pendingOverlay);
                        overlayDirty = false;
                    }
                }
                {
                    std::lock_guard<std::mutex> slock(stingerMutex);
                    if (stingerClearRequested) {
                        hasStinger = false;
                        stingerDirty = false;
                        stingerClearRequested = false;
                        pendingStinger.data.clear();
                    } else if (stingerDirty && pendingStinger.isValid()) {
                        hasStinger = uploadFrameToTexture(stingerTexture, pendingStinger);
                        stingerDirty = false;
                    }
                }

                if (sceneGraph) {
                    const std::string previewId = sceneGraph->previewSceneId();
                    const std::string programId = sceneGraph->programSceneId();
                    const bool transitioning = sceneGraph->isTransitioning();
                    const std::string fromId = sceneGraph->transitionFromSceneId();
                    const float progress = static_cast<float>(sceneGraph->transitionProgress());

                    renderViewport(preview, previewId, false, {}, 1.0f, false, true);
                    renderViewport(program, programId, transitioning, fromId, progress, true, false);

                    if (programTextureCallback || programFrameCallback) {
                        const auto tapPeriod = std::chrono::microseconds(1000000 / std::clamp(outFps, 15, 60));
                        if (frameStart + std::chrono::microseconds(1500) >= nextTapTick) {
                            if (renderProgramOffscreenTexture(programId, transitioning, fromId, progress)) {
                                const uint64_t tsNs = static_cast<uint64_t>(
                                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        clock::now().time_since_epoch()).count());
                                bool handledOnGpu = false;
                                if (programTextureCallback) {
                                    handledOnGpu = programTextureCallback(offscreenTex, outWidth, outHeight, tsNs);
                                }
                                if (!handledOnGpu && programFrameCallback) {
                                    if (readbackOffscreenToCpu(tappedFrame)) {
                                        tapCb = programFrameCallback;
                                    }
                                }
                                if (handledOnGpu || tapCb) {
                                    nextTapTick += tapPeriod;
                                    if (frameStart - nextTapTick > tapPeriod * 3) {
                                        nextTapTick = frameStart + tapPeriod;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (tapCb && tappedFrame.isValid()) {
                tapCb(tappedFrame);
            }
#endif

            const auto frameEnd = clock::now();
            const double renderMs = std::chrono::duration<double, std::milli>(frameEnd - frameStart).count();
            ++framesInWindow;

            const double windowSec = std::chrono::duration<double>(frameEnd - fpsWindowStart).count();
            {
                std::lock_guard<std::mutex> lock(statsMutex);
                stats.renderTimeMs = renderMs;
                ++stats.framesRendered;
                if (windowSec >= 0.5) {
                    stats.fps = static_cast<double>(framesInWindow) / windowSec;
                    framesInWindow = 0;
                    fpsWindowStart = frameEnd;
                }
            }

            const auto framePeriod = std::chrono::microseconds(1000000 / std::max(1, targetFps));
            nextFrameTick += framePeriod;
            const auto afterStats = clock::now();
            if (nextFrameTick > afterStats) {
                std::this_thread::sleep_until(nextFrameTick);
            } else if (afterStats - nextFrameTick > framePeriod * 4) {
                nextFrameTick = afterStats;
            }
        }
#ifdef _WIN32
        timeEndPeriod(1);
#endif
    }
};

D3D11Compositor::D3D11Compositor() : m_impl(std::make_unique<Impl>()) {}

D3D11Compositor::~D3D11Compositor() {
    shutdown();
}

bool D3D11Compositor::initialize() {
#ifdef _WIN32
    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1
    };
    D3D_FEATURE_LEVEL createdLevel{};
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        featureLevels, 3, D3D11_SDK_VERSION,
        &m_impl->device, &createdLevel, &m_impl->context);

    if (FAILED(hr)) {
        flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            featureLevels, 3, D3D11_SDK_VERSION,
            &m_impl->device, &createdLevel, &m_impl->context);
    }

    bool isHardware = SUCCEEDED(hr);
    if (!isHardware) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            featureLevels, 3, D3D11_SDK_VERSION,
            &m_impl->device, &createdLevel, &m_impl->context);
        if (FAILED(hr)) return false;
    }

    // Enable D3D11 multithread protection so hardware encoders (QSV/NVENC/AMF) can share this device safely
    ID3D10Multithread* mt = nullptr;
    if (SUCCEEDED(m_impl->device->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&mt))) && mt) {
        mt->SetMultithreadProtected(TRUE);
        mt->Release();
    }

    IDXGIDevice* dxgiDevice = nullptr;
    if (SUCCEEDED(m_impl->device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice)))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                std::lock_guard<std::mutex> lock(m_impl->statsMutex);
                m_impl->stats.gpuAdapterName = wideToUtf8(desc.Description);
                m_impl->stats.d3dHardware = isHardware;
            }
            adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&m_impl->factory));
            adapter->Release();
        }
        dxgiDevice->Release();
    }

    // Compile shaders
    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* errBlob = nullptr;

    hr = D3DCompile(kQuadVertexShader, std::strlen(kQuadVertexShader), "QuadVS",
                    nullptr, nullptr, "main", "vs_4_0", 0, 0, &vsBlob, &errBlob);
    safeRelease(errBlob);
    if (FAILED(hr)) return false;

    hr = D3DCompile(kQuadPixelShader, std::strlen(kQuadPixelShader), "QuadPS",
                    nullptr, nullptr, "main", "ps_4_0", 0, 0, &psBlob, &errBlob);
    safeRelease(errBlob);
    if (FAILED(hr)) {
        safeRelease(vsBlob);
        return false;
    }

    m_impl->device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_impl->vs);
    m_impl->device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_impl->ps);

    D3D11_INPUT_ELEMENT_DESC layoutDesc[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    m_impl->device->CreateInputLayout(layoutDesc, 2, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &m_impl->inputLayout);
    safeRelease(vsBlob);
    safeRelease(psBlob);

    const QuadVertex quad[4] = {
        {0.0f, 0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 1.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 1.0f},
        {1.0f, 1.0f, 1.0f, 1.0f},
    };
    D3D11_BUFFER_DESC vbd{};
    vbd.Usage = D3D11_USAGE_IMMUTABLE;
    vbd.ByteWidth = sizeof(quad);
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA initData{quad, 0, 0};
    m_impl->device->CreateBuffer(&vbd, &initData, &m_impl->vertexBuffer);

    D3D11_BUFFER_DESC cbd{};
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.ByteWidth = sizeof(QuadConstants);
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    m_impl->device->CreateBuffer(&cbd, nullptr, &m_impl->constantBuffer);

    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    m_impl->device->CreateSamplerState(&sampDesc, &m_impl->sampler);

    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    m_impl->device->CreateBlendState(&blendDesc, &m_impl->blendState);

    // 1x1 white pixel texture for GPU selection outline & corner resize handles
    VideoFrame wp;
    wp.width = 1;
    wp.height = 1;
    wp.stride = 4;
    wp.format = PixelFormat::BGRA8;
    wp.data = {255, 255, 255, 255};
    m_impl->uploadFrameToTexture(m_impl->whitePixelTexture, wp);

    return true;
#else
    return false;
#endif
}

void D3D11Compositor::shutdown() {
    stopRenderLoop();
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    for (auto& [_, tex] : m_impl->sourceTextures) {
        safeRelease(tex.srv);
        safeRelease(tex.tex);
    }
    m_impl->sourceTextures.clear();
    safeRelease(m_impl->overlayTexture.srv);
    safeRelease(m_impl->overlayTexture.tex);
    safeRelease(m_impl->stingerTexture.srv);
    safeRelease(m_impl->stingerTexture.tex);
    safeRelease(m_impl->whitePixelTexture.srv);
    safeRelease(m_impl->whitePixelTexture.tex);
    safeRelease(m_impl->stagingTex);
    safeRelease(m_impl->offscreenRtv);
    safeRelease(m_impl->offscreenTex);

    safeRelease(m_impl->preview.rtv);
    safeRelease(m_impl->preview.swapChain);
    safeRelease(m_impl->program.rtv);
    safeRelease(m_impl->program.swapChain);

    safeRelease(m_impl->blendState);
    safeRelease(m_impl->sampler);
    safeRelease(m_impl->constantBuffer);
    safeRelease(m_impl->vertexBuffer);
    safeRelease(m_impl->inputLayout);
    safeRelease(m_impl->ps);
    safeRelease(m_impl->vs);
    safeRelease(m_impl->factory);
    safeRelease(m_impl->context);
    safeRelease(m_impl->device);
#endif
}

void D3D11Compositor::attachPreviewWindow(void* hwnd, uint32_t width, uint32_t height) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->preview.hwnd = static_cast<HWND>(hwnd);
    m_impl->preview.width = std::max<uint32_t>(width, 16);
    m_impl->preview.height = std::max<uint32_t>(height, 16);
    m_impl->preview.pendingAttach = true;
#endif
}

void D3D11Compositor::attachProgramWindow(void* hwnd, uint32_t width, uint32_t height) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->program.hwnd = static_cast<HWND>(hwnd);
    m_impl->program.width = std::max<uint32_t>(width, 16);
    m_impl->program.height = std::max<uint32_t>(height, 16);
    m_impl->program.pendingAttach = true;
#endif
}

void D3D11Compositor::resizePreview(uint32_t width, uint32_t height) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->preview.width = std::max<uint32_t>(width, 16);
    m_impl->preview.height = std::max<uint32_t>(height, 16);
    m_impl->preview.pendingResize = true;
#endif
}

void D3D11Compositor::resizeProgram(uint32_t width, uint32_t height) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->program.width = std::max<uint32_t>(width, 16);
    m_impl->program.height = std::max<uint32_t>(height, 16);
    m_impl->program.pendingResize = true;
#endif
}

void D3D11Compositor::setSceneGraph(SceneGraph* graph) {
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->sceneGraph = graph;
}

void D3D11Compositor::setSourceLookup(std::function<std::shared_ptr<IVideoSource>(const std::string&)> lookup) {
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->sourceLookup = std::move(lookup);
}

void D3D11Compositor::setSelectedPreviewItem(const std::string& itemId) {
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
    m_impl->selectedPreviewItemId = itemId;
}

void D3D11Compositor::updateOverlayFrame(const VideoFrame& overlayFrame) {
    std::lock_guard<std::mutex> lock(m_impl->overlayMutex);
    m_impl->pendingOverlay = overlayFrame;
    m_impl->overlayDirty = true;
}

void D3D11Compositor::updateStingerFrame(const VideoFrame& stingerFrame) {
    std::lock_guard<std::mutex> lock(m_impl->stingerMutex);
    m_impl->pendingStinger = stingerFrame;
    m_impl->stingerClearRequested = false;
    m_impl->stingerDirty = true;
}

void D3D11Compositor::clearStingerFrame() {
    std::lock_guard<std::mutex> lock(m_impl->stingerMutex);
    m_impl->stingerClearRequested = true;
    m_impl->stingerDirty = false;
}

void D3D11Compositor::setFadeToBlack(float amount) {
    m_impl->fadeToBlack.store(std::clamp(amount, 0.0f, 1.0f));
}

float D3D11Compositor::fadeToBlack() const {
    return m_impl->fadeToBlack.load();
}

void D3D11Compositor::setProgramFrameCallback(std::function<void(const VideoFrame&)> cb, uint32_t outWidth, uint32_t outHeight, int targetFps) {
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
#ifdef _WIN32
    if (m_impl->outWidth != outWidth || m_impl->outHeight != outHeight) {
        safeRelease(m_impl->stagingTex);
        safeRelease(m_impl->offscreenRtv);
        safeRelease(m_impl->offscreenTex);
        m_impl->outWidth = std::max<uint32_t>(320, outWidth);
        m_impl->outHeight = std::max<uint32_t>(180, outHeight);
    }
    m_impl->outFps = std::clamp(targetFps, 15, 60);
    m_impl->programFrameCallback = std::move(cb);
#else
    (void)cb; (void)outWidth; (void)outHeight; (void)targetFps;
#endif
}

void D3D11Compositor::setProgramTextureCallback(
    std::function<bool(void* d3d11Texture2D, uint32_t width, uint32_t height, uint64_t timestampNs)> cb,
    uint32_t outWidth, uint32_t outHeight, int targetFps) {
    std::lock_guard<std::mutex> lock(m_impl->stateMutex);
#ifdef _WIN32
    if (m_impl->outWidth != outWidth || m_impl->outHeight != outHeight) {
        safeRelease(m_impl->stagingTex);
        safeRelease(m_impl->offscreenRtv);
        safeRelease(m_impl->offscreenTex);
        m_impl->outWidth = std::max<uint32_t>(320, outWidth);
        m_impl->outHeight = std::max<uint32_t>(180, outHeight);
    }
    m_impl->outFps = std::clamp(targetFps, 15, 60);
    m_impl->programTextureCallback = std::move(cb);
#else
    (void)cb; (void)outWidth; (void)outHeight; (void)targetFps;
#endif
}

void* D3D11Compositor::nativeD3D11Device() const {
#ifdef _WIN32
    return m_impl->device;
#else
    return nullptr;
#endif
}

bool D3D11Compositor::startRenderLoop(int targetFps) {
    if (m_impl->running.load()) return true;
    m_impl->targetFps = std::clamp(targetFps, 15, 120);
    m_impl->running.store(true);
    m_impl->renderThread = std::thread(&Impl::loop, m_impl.get());
    return true;
}

void D3D11Compositor::stopRenderLoop() {
    m_impl->running.store(false);
    if (m_impl->renderThread.joinable()) {
        m_impl->renderThread.join();
    }
}

EngineStats D3D11Compositor::stats() const {
    std::lock_guard<std::mutex> lock(m_impl->statsMutex);
    return m_impl->stats;
}

} // namespace cc
