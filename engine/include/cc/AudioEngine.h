#pragma once

#include "cc/Types.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cc {

struct AudioDeviceInfo {
    std::string id;
    std::string friendlyName;
    bool isDefault = false;
};

enum class StingerSfx {
    None = 0,
    Whoosh = 1,
    Thunder = 2,
    BroadcastChime = 3,
    DrumHit = 4,
    LaserZip = 5
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    static std::vector<AudioDeviceInfo> enumerateInputDevices();
    static std::vector<AudioDeviceInfo> enumerateOutputDevices();

    bool initialize();
    void shutdown();

    std::string addInputChannel(const std::string& name, const std::string& deviceId);
    void setPrimaryInputDevice(const std::string& deviceId, const std::string& friendlyName);
    std::string primaryInputDeviceId() const;

    // Desktop / system loopback audio capture (mixes browser/media/stinger audio into stream)
    void setDesktopAudioEnabled(bool enabled);
    bool isDesktopAudioEnabled() const { return m_desktopEnabled.load(); }
    void setDesktopAudioGain(float gain);
    void setDesktopAudioMuted(bool muted);
    float desktopAudioPeakDb() const { return m_desktopPeakDb.load(); }

    // Wireless/USB Phone Camera Microphone bus (from CricketCore Cam)
    void pushPhoneAudioPcm(const float* monoSamples, size_t count, uint32_t sampleRate);
    void setPhoneAudioEnabled(bool enabled);
    bool isPhoneAudioEnabled() const { return m_phoneEnabled.load(); }
    void setPhoneAudioGain(float gain);
    void setPhoneAudioMuted(bool muted);
    float phoneAudioPeakDb() const { return m_phonePeakDb.load(); }

    // Live headphone monitoring (hear processed mic live)
    void setMonitorEnabled(bool enabled);
    bool isMonitorEnabled() const { return m_monitorEnabled.load(); }
    void setMonitorDeviceId(const std::string& deviceId);
    std::string monitorDeviceId() const;

    std::vector<AudioChannelState> channels() const;

    void setChannelGain(const std::string& channelId, float gain);
    void setChannelMuted(const std::string& channelId, bool muted);
    void setChannelDelayMs(const std::string& channelId, int delayMs);
    void setChannelFilters(const std::string& channelId, const AudioFilterConfig& filters);

    // Built-in Broadcast Stinger Sound Effects (synthesized 48kHz PCM mixed into stream + local audition)
    void playStingerSfx(StingerSfx sfx);
    void setStingerSfxEnabled(bool enabled) { m_sfxEnabled.store(enabled); }
    bool isStingerSfxEnabled() const { return m_sfxEnabled.load(); }
    void setStingerSfxVolume(float gain);
    float stingerSfxVolume() const { return m_sfxVolume.load(); }

    // Video / Audio Media File Playback Buses (per-source gain, mute, VU peak + parallel mixing)
    void pushMediaAudioPcm(const float* stereoSamples, size_t frameCount, uint32_t sampleRate);
    void pushSourceAudioPcm(const std::string& sourceId, const std::string& name,
                            const float* stereoSamples, size_t frameCount, uint32_t sampleRate);
    void setSourceAudioGain(const std::string& sourceId, float gain);
    float sourceAudioGain(const std::string& sourceId) const;
    void setSourceAudioMuted(const std::string& sourceId, bool muted);
    bool isSourceAudioMuted(const std::string& sourceId) const;
    float sourceAudioPeakDb(const std::string& sourceId) const;
    void removeSourceAudioBus(const std::string& sourceId);
    void clearSourceAudioBuses();

    // Register mixed stereo float32 PCM tap for AAC encoding
    void setAudioCallback(std::function<void(const float* stereoPcm, size_t frameCount, uint32_t sampleRate)> cb);

private:
    struct ChannelRuntime;
    void captureLoop();

    mutable std::mutex m_mutex;
    std::vector<std::unique_ptr<ChannelRuntime>> m_channels;
    std::function<void(const float*, size_t, uint32_t)> m_audioCallback;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_reopenPrimary{false};
    std::atomic<bool> m_reopenMonitor{false};
    std::atomic<bool> m_monitorEnabled{false};
    std::atomic<bool> m_desktopEnabled{true};
    std::atomic<float> m_desktopGain{0.8f};
    std::atomic<bool> m_desktopMuted{false};
    std::atomic<float> m_desktopPeakDb{-60.0f};
    std::atomic<bool> m_phoneEnabled{true};
    std::atomic<float> m_phoneGain{1.0f};
    std::atomic<bool> m_phoneMuted{false};
    std::atomic<float> m_phonePeakDb{-60.0f};
    std::mutex m_phoneAudioMutex;
    std::vector<float> m_phoneAudioQueue;
    uint32_t m_phoneSampleRate = 48000;
    std::atomic<bool> m_sfxEnabled{true};
    std::atomic<float> m_sfxVolume{0.75f};
    std::mutex m_sfxMutex;
    std::vector<float> m_sfxQueue; // interleaved stereo 48kHz float32
    std::vector<uint8_t> m_localSfxWav;
    struct MediaSourceBus {
        std::string name;
        std::vector<float> queue; // interleaved stereo float32
        uint32_t sampleRate = 48000;
        float gain = 1.0f;
        bool muted = false;
        float peakDb = -60.0f;
    };
    mutable std::mutex m_mediaAudioMutex;
    std::unordered_map<std::string, MediaSourceBus> m_mediaBuses;
    std::string m_selectedDeviceId;
    std::string m_monitorDeviceId;
    std::thread m_thread;
    uint64_t m_nextId = 1;
};

} // namespace cc
