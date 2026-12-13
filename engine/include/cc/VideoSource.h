#pragma once

#include "cc/Types.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cc {

struct CameraDeviceInfo {
    std::string id;
    std::string friendlyName;
};

class IVideoSource {
public:
    virtual ~IVideoSource() = default;

    virtual std::string id() const = 0;
    virtual std::string name() const = 0;
    virtual SourceKind kind() const = 0;

    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;

    // Thread-safe snapshot of the latest BGRA8 frame for GPU upload.
    virtual bool latestFrame(VideoFrame& outFrame) = 0;
    // Zero means this source cannot identify a cached frame.
    virtual uint64_t frameRevision() const { return 0; }
};

class ColorBarSource final : public IVideoSource {
public:
    ColorBarSource(std::string id, std::string name, uint32_t width = 1280, uint32_t height = 720);
    ~ColorBarSource() override = default;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    SourceKind kind() const override { return SourceKind::ColorBars; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

private:
    std::string m_id;
    std::string m_name;
    uint32_t m_width;
    uint32_t m_height;
    std::atomic<bool> m_running{false};
    VideoFrame m_staticFrame;
    std::mutex m_mutex;
    uint32_t m_tick = 0;
};

class SolidColorSource final : public IVideoSource {
public:
    SolidColorSource(std::string id, std::string name, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
    ~SolidColorSource() override = default;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    SourceKind kind() const override { return SourceKind::SolidColor; }
    uint64_t frameRevision() const override { return 1; }
    uint8_t r() const { return m_r; }
    uint8_t g() const { return m_g; }
    uint8_t b() const { return m_b; }
    uint8_t a() const { return m_a; }

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

private:
    std::string m_id;
    std::string m_name;
    uint8_t m_r = 0;
    uint8_t m_g = 0;
    uint8_t m_b = 0;
    uint8_t m_a = 255;
    std::atomic<bool> m_running{false};
    VideoFrame m_frame;
};

class MediaFoundationCameraSource final : public IVideoSource {
public:
    MediaFoundationCameraSource(std::string id, std::string name, std::string symbolicLink,
                                uint32_t reqWidth = 1280, uint32_t reqHeight = 720, uint32_t reqFps = 30);
    ~MediaFoundationCameraSource() override;

    static std::vector<CameraDeviceInfo> enumerateCameras();

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    SourceKind kind() const override { return SourceKind::CameraMediaFoundation; }

    // OBS-style per-camera properties (reconfigures Media Foundation capture cleanly)
    void setCaptureProperties(uint32_t width, uint32_t height, uint32_t fps);
    std::string symbolicLink() const { return m_symbolicLink; }
    uint32_t requestedWidth() const { return m_reqWidth.load(); }
    uint32_t requestedHeight() const { return m_reqHeight.load(); }
    uint32_t requestedFps() const { return m_reqFps.load(); }

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running.load(); }
    uint64_t frameRevision() const override { return m_revision.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

private:
    void captureLoop();

    std::string m_id;
    std::string m_name;
    std::string m_symbolicLink;
    std::atomic<uint32_t> m_reqWidth{1280};
    std::atomic<uint32_t> m_reqHeight{720};
    std::atomic<uint32_t> m_reqFps{30};
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<float> m_pendingSeekFraction{-1.0f};
    std::atomic<double> m_positionSec{0.0};
    std::atomic<double> m_durationSec{0.0};
    std::thread m_thread;
    std::mutex m_frameMutex;
    std::atomic<uint64_t> m_revision{0};
    VideoFrame m_latest;
};

class FFmpegMediaSource final : public IVideoSource {
public:
    FFmpegMediaSource(std::string id, std::string name, std::string urlOrPath,
                      SourceKind kind = SourceKind::ImageFile,
                      bool loop = true, float playbackSpeed = 1.0f);
    ~FFmpegMediaSource() override;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    SourceKind kind() const override { return m_kind; }
    std::string urlOrPath() const { return m_urlOrPath; }
    bool loop() const { return m_loop.load(); }
    void setLoop(bool loop) { m_loop.store(loop); }
    float playbackSpeed() const { return m_playbackSpeed.load(); }
    void setPlaybackSpeed(float speed) { m_playbackSpeed.store(std::clamp(speed, 0.25f, 2.0f)); }
    void stepFrame(int dir);

    void setPlaybackFinishedCallback(std::function<void()> cb);
    void setAudioCallback(std::function<void(const float* stereoPcm, size_t frameCount, uint32_t sampleRate)> cb);
    void setPaused(bool paused) { m_paused.store(paused); }
    bool isPaused() const { return m_paused.load(); }
    void seekToFraction(float fraction);
    void restart();
    void setTrimOutSeconds(double outSec) { m_trimOutSec.store(outSec); }
    double positionSeconds() const { return m_positionSec.load(); }
    double durationSeconds() const { return m_durationSec.load(); }
    bool hasAudio() const { return m_hasAudio.load(); }

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running.load(); }
    uint64_t frameRevision() const override { return m_revision.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

private:
    void decodeLoop();

    std::string m_id;
    std::string m_name;
    std::string m_urlOrPath;
    SourceKind m_kind;
    std::atomic<bool> m_loop{true};
    std::atomic<float> m_playbackSpeed{1.0f};
    std::atomic<double> m_fps{30.0};
    std::atomic<int> m_stepBudget{0};
    std::mutex m_cbMutex;
    std::function<void()> m_onFinished;
    std::function<void(const float*, size_t, uint32_t)> m_onAudio;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_hasAudio{false};
    std::atomic<float> m_pendingSeekFraction{-1.0f};
    std::atomic<double> m_positionSec{0.0};
    std::atomic<double> m_durationSec{0.0};
    std::atomic<double> m_trimOutSec{-1.0};
    std::thread m_thread;
    std::mutex m_frameMutex;
    std::atomic<uint64_t> m_revision{0};
    VideoFrame m_latest;
};

class ScreenCaptureSource final : public IVideoSource {
public:
    ScreenCaptureSource(std::string id, std::string name, int targetFps = 30);
    ~ScreenCaptureSource() override;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    SourceKind kind() const override { return SourceKind::ScreenCapture; }
    int targetFps() const { return m_targetFps; }

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running.load(); }
    uint64_t frameRevision() const override { return m_revision.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

private:
    void captureLoop();

    std::string m_id;
    std::string m_name;
    int m_targetFps = 30;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<float> m_pendingSeekFraction{-1.0f};
    std::atomic<double> m_positionSec{0.0};
    std::atomic<double> m_durationSec{0.0};
    std::thread m_thread;
    std::mutex m_frameMutex;
    std::atomic<uint64_t> m_revision{0};
    VideoFrame m_latest;
};

} // namespace cc
