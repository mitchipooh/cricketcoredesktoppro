#pragma once

#include "cc/Types.h"
#include "cc/VideoSource.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cc {

struct PhoneCameraInfo {
    std::string sourceId;     // e.g. "phone_pixel8_1"
    std::string deviceId;     // stable device id from phone HELLO
    std::string displayName;  // e.g. "Pixel 8"
    std::string remoteIp;
    uint32_t width = 0;
    uint32_t height = 0;
    double measuredFps = 0.0;
    double bitrateKbps = 0.0;
    int batteryPct = -1;
    std::string lens = "1x";
    uint8_t tallyState = 0;   // 0=Idle, 1=Preview (Green), 2=Program (Red)
    bool connected = false;
};

class PhoneCameraSource final : public IVideoSource {
public:
    PhoneCameraSource(std::string sourceId, std::string deviceId, std::string displayName);
    ~PhoneCameraSource() override;

    std::string id() const override { return m_sourceId; }
    std::string name() const override;
    SourceKind kind() const override { return SourceKind::NetworkStream; }

    bool start() override { m_running.store(true); return true; }
    void stop() override { m_running.store(false); }
    bool isRunning() const override { return m_running.load(); }

    uint64_t frameRevision() const override { return m_revision.load(); }
    bool latestFrame(VideoFrame& outFrame) override;

    PhoneCameraInfo info() const;

    // Internal hooks driven by PhoneCameraServer
    void attachSocket(intptr_t sock, const std::string& remoteIp);
    void detachSocket(intptr_t sock);
    void forceCloseSocket();
    void updateHello(const std::string& displayName, uint32_t w, uint32_t h, int batteryPct, const std::string& lens);
    void updateTelemetry(int batteryPct, const std::string& lens);
    void pushEncodedH264(const uint8_t* data, size_t size, uint64_t ptsUs, bool isKeyframe);
    void setTallyState(uint8_t state);

private:
    struct DecoderState;
    std::string m_sourceId;
    std::string m_deviceId;
    std::atomic<bool> m_running{true};
    std::atomic<uint64_t> m_revision{0};

    mutable std::mutex m_infoMutex;
    PhoneCameraInfo m_info;

    std::mutex m_sockMutex;
    intptr_t m_activeSock = -1;

    std::mutex m_frameMutex;
    VideoFrame m_latest;

    std::mutex m_decMutex;
    std::unique_ptr<DecoderState> m_dec;
};

class PhoneCameraServer {
public:
    static constexpr uint16_t kDefaultStreamPort = 9400;
    static constexpr uint16_t kDefaultDiscoveryPort = 9401;

    PhoneCameraServer();
    ~PhoneCameraServer();

    bool start(uint16_t streamPort = kDefaultStreamPort,
               uint16_t discoveryPort = kDefaultDiscoveryPort,
               const std::string& bindIp = "0.0.0.0");
    void stop();
    bool isRunning() const;

    uint16_t streamPort() const;
    uint16_t discoveryPort() const;
    std::string bindIp() const;

    // Lists all currently connected (or previously seen) phone cameras
    std::vector<PhoneCameraInfo> listPhones() const;

    // Returns the live IVideoSource for a phone sourceId (creates a placeholder if not yet connected)
    std::shared_ptr<PhoneCameraSource> getOrCreateSource(const std::string& sourceId,
                                                         const std::string& displayName = {});

    // Updates green/red Tally borders on all connected phones
    void syncTallyStates(const std::vector<std::string>& previewSourceIds,
                         const std::vector<std::string>& programSourceIds);

    // Optional callback fired whenever a new phone connects or disconnects
    void setPhoneListChangedCallback(std::function<void()> cb);

    // Optional callback receiving 48kHz mono float32 PCM from connected CricketCore Cam microphones
    void setAudioCallback(std::function<void(const float* monoSamples, size_t count, uint32_t sampleRate)> cb);

    // Returns local IPv4 LAN addresses (e.g. "192.168.1.42") for display & QR pairing
    static std::vector<std::string> localLanIpv4Addresses();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace cc
