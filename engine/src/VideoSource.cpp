#include "cc/VideoSource.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#endif

namespace cc {

namespace {

uint64_t nowNs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}

#ifdef _WIN32
std::string wideToUtf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& str) {
    if (str.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (size <= 1) return {};
    std::wstring out(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, out.data(), size);
    return out;
}
#endif

} // namespace

// ============================================================================
// ColorBarSource — SMPTE broadcast test pattern with subtle animated scanline
// ============================================================================

ColorBarSource::ColorBarSource(std::string id, std::string name, uint32_t width, uint32_t height)
    : m_id(std::move(id)), m_name(std::move(name)), m_width(width), m_height(height) {
    m_staticFrame.width = m_width;
    m_staticFrame.height = m_height;
    m_staticFrame.stride = m_width * 4;
    m_staticFrame.format = PixelFormat::BGRA8;
    m_staticFrame.data.resize(static_cast<size_t>(m_width) * m_height * 4);

    // 7 SMPTE top bars (B, G, R, A)
    const uint8_t bars[7][4] = {
        {192, 192, 192, 255}, // White/Gray
        {  0, 192, 192, 255}, // Yellow
        {192, 192,   0, 255}, // Cyan
        {  0, 192,   0, 255}, // Green
        {192,   0, 192, 255}, // Magenta
        {  0,   0, 192, 255}, // Red
        {192,   0,   0, 255}  // Blue
    };

    const uint32_t topH = (m_height * 72) / 100;
    for (uint32_t y = 0; y < m_height; ++y) {
        uint8_t* row = m_staticFrame.data.data() + static_cast<size_t>(y) * m_staticFrame.stride;
        for (uint32_t x = 0; x < m_width; ++x) {
            uint8_t* px = row + x * 4;
            if (y < topH) {
                const uint32_t idx = std::min<uint32_t>(6, (x * 7) / m_width);
                px[0] = bars[idx][0];
                px[1] = bars[idx][1];
                px[2] = bars[idx][2];
                px[3] = 255;
            } else {
                // Dark broadcast slate bottom band (CricketCore deep navy)
                px[0] = 36;
                px[1] = 24;
                px[2] = 16;
                px[3] = 255;
            }
        }
    }
}

bool ColorBarSource::start() {
    m_running.store(true);
    return true;
}

void ColorBarSource::stop() {
    m_running.store(false);
}

bool ColorBarSource::latestFrame(VideoFrame& outFrame) {
    if (!m_running.load()) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    outFrame = m_staticFrame;
    outFrame.timestampNs = nowNs();

    // Draw a crisp moving emerald-green motion bar at the bottom so FPS is visibly alive
    const uint32_t barY0 = (m_height * 82) / 100;
    const uint32_t barY1 = std::min(m_height, barY0 + 18);
    const uint32_t barW = m_width / 8;
    const uint32_t barX0 = (m_tick * 8) % std::max<uint32_t>(1, m_width - barW);
    ++m_tick;

    for (uint32_t y = barY0; y < barY1; ++y) {
        uint8_t* row = outFrame.data.data() + static_cast<size_t>(y) * outFrame.stride;
        for (uint32_t x = barX0; x < barX0 + barW && x < m_width; ++x) {
            uint8_t* px = row + x * 4;
            px[0] = 110; // B
            px[1] = 220; // G
            px[2] = 34;  // R
            px[3] = 255;
        }
    }
    return true;
}

// ============================================================================
// SolidColorSource
// ============================================================================

SolidColorSource::SolidColorSource(std::string id, std::string name, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    : m_id(std::move(id)), m_name(std::move(name)), m_r(r), m_g(g), m_b(b), m_a(a) {
    m_frame.width = 64;
    m_frame.height = 64;
    m_frame.stride = 64 * 4;
    m_frame.format = PixelFormat::BGRA8;
    m_frame.data.resize(64 * 64 * 4);
    for (size_t i = 0; i < m_frame.data.size(); i += 4) {
        m_frame.data[i + 0] = b;
        m_frame.data[i + 1] = g;
        m_frame.data[i + 2] = r;
        m_frame.data[i + 3] = a;
    }
}

bool SolidColorSource::start() {
    m_running.store(true);
    return true;
}

void SolidColorSource::stop() {
    m_running.store(false);
}

bool SolidColorSource::latestFrame(VideoFrame& outFrame) {
    if (!m_running.load()) return false;
    outFrame = m_frame;
    outFrame.timestampNs = nowNs();
    return true;
}

// ============================================================================
// MediaFoundationCameraSource — Native Windows USB/HDMI Camera Capture
// ============================================================================

MediaFoundationCameraSource::MediaFoundationCameraSource(std::string id, std::string name, std::string symbolicLink,
                                                         uint32_t reqWidth, uint32_t reqHeight, uint32_t reqFps)
    : m_id(std::move(id)),
      m_name(std::move(name)),
      m_symbolicLink(std::move(symbolicLink)),
      m_reqWidth(reqWidth),
      m_reqHeight(reqHeight),
      m_reqFps(reqFps) {}

MediaFoundationCameraSource::~MediaFoundationCameraSource() {
    stop();
}

void MediaFoundationCameraSource::setCaptureProperties(uint32_t width, uint32_t height, uint32_t fps) {
    m_reqWidth.store(width);
    m_reqHeight.store(height);
    m_reqFps.store(std::clamp<uint32_t>(fps, 15, 60));
    if (m_running.load()) {
        stop();
        start();
    }
}

std::vector<CameraDeviceInfo> MediaFoundationCameraSource::enumerateCameras() {
    std::vector<CameraDeviceInfo> result;
#ifdef _WIN32
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCom);
    if (SUCCEEDED(MFStartup(MF_VERSION))) {
        IMFAttributes* attrs = nullptr;
        if (SUCCEEDED(MFCreateAttributes(&attrs, 1))) {
            attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
            IMFActivate** devices = nullptr;
            UINT32 count = 0;
            if (SUCCEEDED(MFEnumDeviceSources(attrs, &devices, &count))) {
                for (UINT32 i = 0; i < count; ++i) {
                    WCHAR* friendly = nullptr;
                    UINT32 cchFriendly = 0;
                    WCHAR* symLink = nullptr;
                    UINT32 cchSym = 0;
                    devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &friendly, &cchFriendly);
                    devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &symLink, &cchSym);
                    CameraDeviceInfo info;
                    info.friendlyName = wideToUtf8(friendly);
                    info.id = wideToUtf8(symLink);
                    if (!info.id.empty()) {
                        result.push_back(std::move(info));
                    }
                    if (friendly) CoTaskMemFree(friendly);
                    if (symLink) CoTaskMemFree(symLink);
                    devices[i]->Release();
                }
                CoTaskMemFree(devices);
            }
            attrs->Release();
        }
        MFShutdown();
    }
    if (comInit) CoUninitialize();
#endif
    return result;
}

bool MediaFoundationCameraSource::start() {
    if (m_running.load()) return true;
    m_running.store(true);
    m_thread = std::thread(&MediaFoundationCameraSource::captureLoop, this);
    return true;
}

void MediaFoundationCameraSource::stop() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

bool MediaFoundationCameraSource::latestFrame(VideoFrame& outFrame) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_latest.isValid()) return false;
    outFrame = m_latest;
    return true;
}

void MediaFoundationCameraSource::captureLoop() {
#ifdef _WIN32
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCom);
    if (FAILED(MFStartup(MF_VERSION))) {
        m_running.store(false);
        if (comInit) CoUninitialize();
        return;
    }

    IMFAttributes* devAttrs = nullptr;
    IMFMediaSource* mediaSource = nullptr;
    IMFAttributes* readerAttrs = nullptr;
    IMFSourceReader* reader = nullptr;

    do {
        if (FAILED(MFCreateAttributes(&devAttrs, 2))) break;
        devAttrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        std::wstring wSym = utf8ToWide(m_symbolicLink);
        devAttrs->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, wSym.c_str());

        if (FAILED(MFCreateDeviceSource(devAttrs, &mediaSource))) break;

        if (FAILED(MFCreateAttributes(&readerAttrs, 1))) break;
        readerAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        if (FAILED(MFCreateSourceReaderFromMediaSource(mediaSource, readerAttrs, &reader))) break;

        IMFMediaType* outType = nullptr;
        if (SUCCEEDED(MFCreateMediaType(&outType))) {
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            const uint32_t rw = m_reqWidth.load();
            const uint32_t rh = m_reqHeight.load();
            const uint32_t rfps = m_reqFps.load();
            if (rw > 0 && rh > 0) {
                MFSetAttributeSize(outType, MF_MT_FRAME_SIZE, rw, rh);
            }
            if (rfps > 0) {
                MFSetAttributeRatio(outType, MF_MT_FRAME_RATE, rfps, 1);
            }
            // Try requested resolution/FPS first; fall back cleanly to device default RGB32 if unsupported
            if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outType))) {
                outType->DeleteItem(MF_MT_FRAME_SIZE);
                outType->DeleteItem(MF_MT_FRAME_RATE);
                reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outType);
            }
            outType->Release();
        }

        UINT32 width = 1280, height = 720;
        IMFMediaType* actualType = nullptr;
        if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &actualType))) {
            MFGetAttributeSize(actualType, MF_MT_FRAME_SIZE, &width, &height);
            actualType->Release();
        }

        while (m_running.load()) {
            DWORD streamIndex = 0;
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            IMFSample* sample = nullptr;
            HRESULT hr = reader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                0, &streamIndex, &flags, &timestamp, &sample);

            if (FAILED(hr)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                continue;
            }
            if (sample) {
                IMFMediaBuffer* buffer = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer))) {
                    BYTE* ptr = nullptr;
                    DWORD maxLen = 0, curLen = 0;
                    if (SUCCEEDED(buffer->Lock(&ptr, &maxLen, &curLen))) {
                        const size_t expected = static_cast<size_t>(width) * height * 4;
                        if (curLen >= expected) {
                            VideoFrame frame;
                            frame.width = width;
                            frame.height = height;
                            frame.stride = width * 4;
                            frame.format = PixelFormat::BGRA8;
                            frame.timestampNs = nowNs();
                            frame.data.resize(expected);
                            std::memcpy(frame.data.data(), ptr, expected);
                            // Ensure opaque alpha for RGB32 camera frames
                            for (size_t i = 3; i < expected; i += 4) {
                                frame.data[i] = 255;
                            }
                            std::lock_guard<std::mutex> lock(m_frameMutex);
                            m_latest = std::move(frame);
                            ++m_revision;
                        }
                        buffer->Unlock();
                    }
                    buffer->Release();
                }
                sample->Release();
            }
        }
    } while (false);

    if (reader) reader->Release();
    if (readerAttrs) readerAttrs->Release();
    if (mediaSource) {
        mediaSource->Shutdown();
        mediaSource->Release();
    }
    if (devAttrs) devAttrs->Release();

    MFShutdown();
    if (comInit) CoUninitialize();
#endif
    m_running.store(false);
}

} // namespace cc
