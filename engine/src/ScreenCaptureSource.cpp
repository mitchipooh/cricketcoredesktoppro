#include "cc/VideoSource.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace cc {

namespace {
uint64_t nowNs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace

ScreenCaptureSource::ScreenCaptureSource(std::string id, std::string name, int targetFps)
    : m_id(std::move(id)), m_name(std::move(name)), m_targetFps(std::clamp(targetFps, 10, 60)) {}

ScreenCaptureSource::~ScreenCaptureSource() {
    stop();
}

bool ScreenCaptureSource::start() {
    if (m_running.load()) return true;
    m_running.store(true);
    m_thread = std::thread(&ScreenCaptureSource::captureLoop, this);
    return true;
}

void ScreenCaptureSource::stop() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

bool ScreenCaptureSource::latestFrame(VideoFrame& outFrame) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_latest.isValid()) return false;
    outFrame = m_latest;
    return true;
}

void ScreenCaptureSource::captureLoop() {
#ifdef _WIN32
    const int srcW = GetSystemMetrics(SM_CXSCREEN);
    const int srcH = GetSystemMetrics(SM_CYSCREEN);
    if (srcW <= 0 || srcH <= 0) {
        m_running.store(false);
        return;
    }

    // Scale down to 1280x720 if screen is larger so GPU upload stays feather-light
    const int dstW = std::min(srcW, 1280);
    const int dstH = std::min(srcH, 720);

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    SetStretchBltMode(memDc, HALFTONE);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = dstW;
    bmi.bmiHeader.biHeight = -dstH; // top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    HGDIOBJ oldObj = dib ? SelectObject(memDc, dib) : nullptr;

    const double frameMs = 1000.0 / static_cast<double>(m_targetFps);

    while (m_running.load() && dib && dibBits) {
        const auto t0 = std::chrono::steady_clock::now();

        StretchBlt(memDc, 0, 0, dstW, dstH, screenDc, 0, 0, srcW, srcH, SRCCOPY | CAPTUREBLT);

        VideoFrame frame;
        frame.width = static_cast<uint32_t>(dstW);
        frame.height = static_cast<uint32_t>(dstH);
        frame.stride = frame.width * 4;
        frame.format = PixelFormat::BGRA8;
        frame.timestampNs = nowNs();
        frame.data.resize(static_cast<size_t>(frame.stride) * frame.height);
        std::memcpy(frame.data.data(), dibBits, frame.data.size());
        for (size_t i = 3; i < frame.data.size(); i += 4) {
            frame.data[i] = 255;
        }

        {
            std::lock_guard<std::mutex> lock(m_frameMutex);
            m_latest = std::move(frame);
            ++m_revision;
        }

        const double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        if (elapsed < frameMs) {
            std::this_thread::sleep_for(
                std::chrono::microseconds(static_cast<int64_t>((frameMs - elapsed) * 1000.0)));
        }
    }

    if (oldObj) SelectObject(memDc, oldObj);
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
#endif
    m_running.store(false);
}

} // namespace cc
