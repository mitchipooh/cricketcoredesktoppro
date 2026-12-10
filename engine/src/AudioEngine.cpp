#include "cc/AudioEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#endif

namespace cc {

namespace {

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

float linearToDb(float v) {
    if (v <= 1e-6f) return -60.0f;
    return std::max(-60.0f, 20.0f * std::log10(v));
}

} // namespace

struct AudioEngine::ChannelRuntime {
    AudioChannelState state;

    // 1st-order high-pass wind filter state (80 Hz @ 48 kHz)
    float hpfPrevIn = 0.0f;
    float hpfPrevOut = 0.0f;

    // Delay ring buffer (up to 500ms @ 48kHz mono)
    std::vector<float> delayRing = std::vector<float>(24000, 0.0f);
    size_t delayWritePos = 0;

    float processSample(float x, uint32_t sampleRate) {
        // 1. 80 Hz High-Pass Wind Rumble Filter
        if (state.filters.highPassWindCut) {
            const float rc = 1.0f / (2.0f * 3.14159265f * 80.0f);
            const float dt = 1.0f / static_cast<float>(std::max<uint32_t>(sampleRate, 8000));
            const float alpha = rc / (rc + dt);
            const float y = alpha * (hpfPrevOut + x - hpfPrevIn);
            hpfPrevIn = x;
            hpfPrevOut = y;
            x = y;
        }

        // 2. Per-source sync delay ring buffer (0..500ms)
        const size_t delaySamples = std::min<size_t>(
            delayRing.size() - 1,
            static_cast<size_t>((static_cast<uint64_t>(std::max(0, state.delayMs)) * sampleRate) / 1000));
        delayRing[delayWritePos] = x;
        const size_t readPos = (delayWritePos + delayRing.size() - delaySamples) % delayRing.size();
        x = delayRing[readPos];
        delayWritePos = (delayWritePos + 1) % delayRing.size();

        // 3. Gain & mute
        if (state.muted) return 0.0f;
        x *= state.gain;

        // 4. Noise gate
        if (state.filters.noiseGate) {
            const float thresh = std::pow(10.0f, state.filters.noiseGateThresholdDb / 20.0f);
            if (std::fabs(x) < thresh) {
                x *= 0.05f;
            }
        }

        // 5. Soft-knee compressor / brickwall limiter (prevents clipping on wicket cheers)
        if (state.filters.compressorLimiter) {
            const float absX = std::fabs(x);
            if (absX > 0.7f) {
                const float compressed = 0.7f + (absX - 0.7f) / (1.0f + (absX - 0.7f) * 4.0f);
                x = std::copysign(std::min(0.98f, compressed), x);
            }
        }

        return std::clamp(x, -1.0f, 1.0f);
    }
};

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
    shutdown();
}

std::vector<AudioDeviceInfo> AudioEngine::enumerateInputDevices() {
    std::vector<AudioDeviceInfo> out;
#ifdef _WIN32
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCom);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
        std::string defaultId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &defDev))) {
            LPWSTR defIdW = nullptr;
            if (SUCCEEDED(defDev->GetId(&defIdW))) {
                defaultId = wideToUtf8(defIdW);
                CoTaskMemFree(defIdW);
            }
            defDev->Release();
        }

        IMMDeviceCollection* collection = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection))) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev))) {
                    AudioDeviceInfo info;
                    LPWSTR idW = nullptr;
                    if (SUCCEEDED(dev->GetId(&idW))) {
                        info.id = wideToUtf8(idW);
                        CoTaskMemFree(idW);
                    }
                    IPropertyStore* props = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                        PROPVARIANT varName;
                        PropVariantInit(&varName);
                        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR) {
                            info.friendlyName = wideToUtf8(varName.pwszVal);
                        }
                        PropVariantClear(&varName);
                        props->Release();
                    }
                    info.isDefault = (!defaultId.empty() && info.id == defaultId);
                    if (!info.id.empty()) {
                        out.push_back(std::move(info));
                    }
                    dev->Release();
                }
            }
            collection->Release();
        }
        enumerator->Release();
    }

    if (comInit) CoUninitialize();
#endif
    return out;
}

std::vector<AudioDeviceInfo> AudioEngine::enumerateOutputDevices() {
    std::vector<AudioDeviceInfo> out;
#ifdef _WIN32
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCom);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
        std::string defaultId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev))) {
            LPWSTR defIdW = nullptr;
            if (SUCCEEDED(defDev->GetId(&defIdW))) {
                defaultId = wideToUtf8(defIdW);
                CoTaskMemFree(defIdW);
            }
            defDev->Release();
        }

        IMMDeviceCollection* collection = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev))) {
                    AudioDeviceInfo info;
                    LPWSTR idW = nullptr;
                    if (SUCCEEDED(dev->GetId(&idW))) {
                        info.id = wideToUtf8(idW);
                        CoTaskMemFree(idW);
                    }
                    IPropertyStore* props = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                        PROPVARIANT varName;
                        PropVariantInit(&varName);
                        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR) {
                            info.friendlyName = wideToUtf8(varName.pwszVal);
                        }
                        PropVariantClear(&varName);
                        props->Release();
                    }
                    info.isDefault = (!defaultId.empty() && info.id == defaultId);
                    if (!info.id.empty()) {
                        out.push_back(std::move(info));
                    }
                    dev->Release();
                }
            }
            collection->Release();
        }
        enumerator->Release();
    }

    if (comInit) CoUninitialize();
#endif
    return out;
}

bool AudioEngine::initialize() {
    if (m_running.load()) return true;
    m_running.store(true);
    m_thread = std::thread(&AudioEngine::captureLoop, this);
    return true;
}

void AudioEngine::shutdown() {
    m_running.store(false);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

std::string AudioEngine::addInputChannel(const std::string& name, const std::string& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto rt = std::make_unique<ChannelRuntime>();
    rt->state.id = "aud_" + std::to_string(m_nextId++);
    rt->state.name = name;
    rt->state.deviceId = deviceId;
    if (m_channels.empty() && !deviceId.empty()) {
        m_selectedDeviceId = deviceId;
    }
    std::string id = rt->state.id;
    m_channels.push_back(std::move(rt));
    return id;
}

void AudioEngine::setPrimaryInputDevice(const std::string& deviceId, const std::string& friendlyName) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_selectedDeviceId = deviceId;
        if (!m_channels.empty()) {
            m_channels.front()->state.deviceId = deviceId;
            if (!friendlyName.empty()) {
                m_channels.front()->state.name = "Mic (" + friendlyName + ")";
            }
        }
    }
    m_reopenPrimary.store(true);
}

std::string AudioEngine::primaryInputDeviceId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_selectedDeviceId;
}

void AudioEngine::setDesktopAudioEnabled(bool enabled) {
    m_desktopEnabled.store(enabled);
}

void AudioEngine::setDesktopAudioGain(float gain) {
    m_desktopGain.store(std::clamp(gain, 0.0f, 2.0f));
}

void AudioEngine::setDesktopAudioMuted(bool muted) {
    m_desktopMuted.store(muted);
}

void AudioEngine::pushPhoneAudioPcm(const float* monoSamples, size_t count, uint32_t sampleRate) {
    if (!monoSamples || count == 0 || !m_running.load()) return;
    if (!m_phoneEnabled.load() || m_phoneMuted.load()) {
        m_phonePeakDb.store(-60.0f);
        return;
    }
    std::lock_guard<std::mutex> lock(m_phoneAudioMutex);
    m_phoneSampleRate = (sampleRate >= 8000 && sampleRate <= 96000) ? sampleRate : 48000;
    // Keep ring bounded to ~150ms for ultra-low latency (never drift behind live video)
    const size_t maxSamples = static_cast<size_t>(m_phoneSampleRate) / 6;
    if (m_phoneAudioQueue.size() > maxSamples) {
        const size_t drop = m_phoneAudioQueue.size() - maxSamples / 2;
        m_phoneAudioQueue.erase(m_phoneAudioQueue.begin(), m_phoneAudioQueue.begin() + static_cast<ptrdiff_t>(drop));
    }
    m_phoneAudioQueue.insert(m_phoneAudioQueue.end(), monoSamples, monoSamples + count);
}

void AudioEngine::setPhoneAudioEnabled(bool enabled) {
    m_phoneEnabled.store(enabled);
}

void AudioEngine::setPhoneAudioGain(float gain) {
    m_phoneGain.store(std::clamp(gain, 0.0f, 2.0f));
}

void AudioEngine::setPhoneAudioMuted(bool muted) {
    m_phoneMuted.store(muted);
    if (muted) m_phonePeakDb.store(-60.0f);
}

void AudioEngine::setStingerSfxVolume(float gain) {
    m_sfxVolume.store(std::clamp(gain, 0.0f, 1.5f));
}

void AudioEngine::pushMediaAudioPcm(const float* stereoSamples, size_t frameCount, uint32_t sampleRate) {
    pushSourceAudioPcm("__default_media__", "Media", stereoSamples, frameCount, sampleRate);
}

void AudioEngine::pushSourceAudioPcm(const std::string& sourceId, const std::string& name,
                                     const float* stereoSamples, size_t frameCount, uint32_t sampleRate) {
    if (sourceId.empty() || !stereoSamples || frameCount == 0 || !m_running.load()) return;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    auto& bus = m_mediaBuses[sourceId];
    if (!name.empty()) bus.name = name;
    bus.sampleRate = (sampleRate >= 8000 && sampleRate <= 96000) ? sampleRate : 48000;
    if (bus.muted) {
        bus.queue.clear();
        bus.peakDb = -60.0f;
        return;
    }
    // Keep ring bounded to ~350ms so video & audio stay tightly in sync
    const size_t maxSamples = static_cast<size_t>(bus.sampleRate) * 2 / 3;
    if (bus.queue.size() > maxSamples) {
        const size_t drop = (bus.queue.size() - maxSamples / 2) & ~size_t{1};
        bus.queue.erase(bus.queue.begin(), bus.queue.begin() + static_cast<ptrdiff_t>(drop));
    }
    bus.queue.insert(bus.queue.end(), stereoSamples, stereoSamples + frameCount * 2);
}

void AudioEngine::setSourceAudioGain(const std::string& sourceId, float gain) {
    if (sourceId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    m_mediaBuses[sourceId].gain = std::clamp(gain, 0.0f, 2.0f);
}

float AudioEngine::sourceAudioGain(const std::string& sourceId) const {
    if (sourceId.empty()) return 1.0f;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    auto it = m_mediaBuses.find(sourceId);
    return (it != m_mediaBuses.end()) ? it->second.gain : 1.0f;
}

void AudioEngine::setSourceAudioMuted(const std::string& sourceId, bool muted) {
    if (sourceId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    auto& bus = m_mediaBuses[sourceId];
    bus.muted = muted;
    if (muted) {
        bus.queue.clear();
        bus.peakDb = -60.0f;
    }
}

bool AudioEngine::isSourceAudioMuted(const std::string& sourceId) const {
    if (sourceId.empty()) return false;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    auto it = m_mediaBuses.find(sourceId);
    return (it != m_mediaBuses.end()) ? it->second.muted : false;
}

float AudioEngine::sourceAudioPeakDb(const std::string& sourceId) const {
    if (sourceId.empty()) return -60.0f;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    auto it = m_mediaBuses.find(sourceId);
    return (it != m_mediaBuses.end()) ? it->second.peakDb : -60.0f;
}

void AudioEngine::removeSourceAudioBus(const std::string& sourceId) {
    if (sourceId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    m_mediaBuses.erase(sourceId);
}

void AudioEngine::clearSourceAudioBuses() {
    std::lock_guard<std::mutex> lock(m_mediaAudioMutex);
    m_mediaBuses.clear();
}

void AudioEngine::playStingerSfx(StingerSfx sfx) {
    if (sfx == StingerSfx::None || !m_sfxEnabled.load()) return;

    constexpr uint32_t sr = 48000;
    constexpr double kPi = 3.14159265358979323846;
    const float vol = m_sfxVolume.load();
    if (vol <= 0.01f) return;

    double durSec = 0.65;
    switch (sfx) {
    case StingerSfx::Whoosh:         durSec = 0.68; break;
    case StingerSfx::Thunder:        durSec = 0.85; break;
    case StingerSfx::BroadcastChime: durSec = 0.65; break;
    case StingerSfx::DrumHit:        durSec = 0.72; break;
    case StingerSfx::LaserZip:       durSec = 0.55; break;
    default: return;
    }

    const size_t frames = static_cast<size_t>(sr * durSec);
    std::vector<float> stereo(frames * 2, 0.0f);

    uint32_t rng = 0x12345678u ^ static_cast<uint32_t>(static_cast<int>(sfx) * 2654435761u);
    auto nextNoise = [&rng]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<float>(rng & 0xFFFFu) / 32768.0f) - 1.0f;
    };

    float lpL = 0.0f, lpR = 0.0f;
    float bpL = 0.0f, bpR = 0.0f;
    double phase1 = 0.0, phase2 = 0.0;

    for (size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(sr);
        const double u = t / durSec; // 0..1
        float sL = 0.0f, sR = 0.0f;

        if (sfx == StingerSfx::Whoosh) {
            const float env = static_cast<float>(std::sin(u * kPi) * std::pow(std::sin(u * kPi), 0.6));
            const float cutoff = static_cast<float>(0.02 + 0.24 * std::sin(u * kPi));
            const float nL = nextNoise();
            const float nR = nextNoise();
            lpL += cutoff * (nL - lpL);
            lpR += cutoff * (nR - lpR);
            bpL += (cutoff * 0.5f) * (lpL - bpL);
            bpR += (cutoff * 0.5f) * (lpR - bpR);
            const double subFreq = 110.0 + 90.0 * std::sin(u * kPi);
            phase1 += 2.0 * kPi * subFreq / sr;
            const float sub = static_cast<float>(std::sin(phase1)) * 0.35f * env;
            const float panR = static_cast<float>(0.35 + 0.65 * u);
            const float panL = static_cast<float>(1.0 - 0.65 * u);
            sL = ((lpL - bpL) * 1.45f * env * panL) + sub;
            sR = ((lpR - bpR) * 1.45f * env * panR) + sub;
        } else if (sfx == StingerSfx::Thunder) {
            const float crackEnv = static_cast<float>(std::exp(-t * 18.0));
            const float boomEnv = static_cast<float>(std::exp(-t * 4.2));
            const double boomFreq = 95.0 * std::exp(-t * 2.5) + 42.0;
            phase1 += 2.0 * kPi * boomFreq / sr;
            phase2 += 2.0 * kPi * 523.25 / sr;
            const float n = nextNoise();
            lpL += 0.08f * (n - lpL);
            const float crack = n * crackEnv * 0.65f + lpL * boomEnv * 0.75f;
            const float boom = static_cast<float>(std::sin(phase1)) * boomEnv * 0.65f;
            const float chime = static_cast<float>(std::sin(phase2) + 0.5 * std::sin(phase2 * 1.5)) *
                                static_cast<float>(std::exp(-t * 5.5)) * 0.22f;
            sL = crack + boom + chime;
            sR = crack * 0.92f + boom + chime * 1.05f;
        } else if (sfx == StingerSfx::BroadcastChime) {
            const double f1 = (t < 0.14) ? 783.99 : 1046.50;
            const double f2 = (t < 0.14) ? 1174.66 : 1567.98;
            phase1 += 2.0 * kPi * f1 / sr;
            phase2 += 2.0 * kPi * f2 / sr;
            const double noteT = (t < 0.14) ? t : (t - 0.14);
            const float env = static_cast<float>(std::min(1.0, noteT * 90.0) * std::exp(-noteT * 7.5));
            const float tone = static_cast<float>(0.55 * std::sin(phase1) + 0.22 * std::sin(phase2)) * env;
            const float n = nextNoise();
            lpL += 0.12f * (n - lpL);
            const float air = lpL * static_cast<float>(std::sin(u * kPi)) * 0.25f;
            sL = tone + air;
            sR = tone * 0.96f + air * 1.04f;
        } else if (sfx == StingerSfx::DrumHit) {
            const float hitEnv = static_cast<float>(std::exp(-t * 6.5));
            const double pitch = 135.0 * std::exp(-t * 14.0) + 48.0;
            phase1 += 2.0 * kPi * pitch / sr;
            phase2 += 2.0 * kPi * 880.0 / sr;
            const float drum = static_cast<float>(std::tanh(std::sin(phase1) * 1.8)) * hitEnv * 0.78f;
            const float ping = static_cast<float>(std::sin(phase2)) * static_cast<float>(std::exp(-t * 9.0)) * 0.24f;
            sL = drum + ping;
            sR = drum + ping * 0.92f;
        } else if (sfx == StingerSfx::LaserZip) {
            const float env = static_cast<float>(std::sin(u * kPi));
            const double sweep = 240.0 + 1850.0 * std::pow(1.0 - u, 2.2);
            phase1 += 2.0 * kPi * sweep / sr;
            phase2 += 2.0 * kPi * (85.0 + 60.0 * (1.0 - u)) / sr;
            const float n = nextNoise();
            lpL += 0.18f * (n - lpL);
            const float zip = static_cast<float>(std::sin(phase1)) * env * 0.42f + lpL * env * 0.55f;
            const float thump = static_cast<float>(std::sin(phase2)) * static_cast<float>(std::exp(-t * 7.0)) * 0.45f;
            sL = zip + thump;
            sR = zip * 0.94f + thump;
        }

        stereo[i * 2 + 0] = std::clamp(sL * vol, -0.95f, 0.95f);
        stereo[i * 2 + 1] = std::clamp(sR * vol, -0.95f, 0.95f);
    }

    {
        std::lock_guard<std::mutex> lock(m_sfxMutex);
        if (m_sfxQueue.size() > sr * 4) {
            m_sfxQueue.clear();
        }
        m_sfxQueue.insert(m_sfxQueue.end(), stereo.begin(), stereo.end());
    }

#ifdef _WIN32
    if (!m_monitorEnabled.load()) {
        const uint32_t dataBytes = static_cast<uint32_t>(frames * 2 * sizeof(int16_t));
        const uint32_t riffSize = 36 + dataBytes;
        std::vector<uint8_t> wav(44 + dataBytes);
        auto w32 = [&](size_t off, uint32_t v) { std::memcpy(wav.data() + off, &v, 4); };
        auto w16 = [&](size_t off, uint16_t v) { std::memcpy(wav.data() + off, &v, 2); };
        std::memcpy(wav.data() + 0, "RIFF", 4);
        w32(4, riffSize);
        std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
        w32(16, 16);
        w16(20, 1);
        w16(22, 2);
        w32(24, sr);
        w32(28, sr * 4);
        w16(32, 4);
        w16(34, 16);
        std::memcpy(wav.data() + 36, "data", 4);
        w32(40, dataBytes);
        auto* pcm = reinterpret_cast<int16_t*>(wav.data() + 44);
        for (size_t i = 0; i < frames * 2; ++i) {
            pcm[i] = static_cast<int16_t>(std::clamp(stereo[i], -1.0f, 1.0f) * 30000.0f);
        }
        std::lock_guard<std::mutex> lock(m_sfxMutex);
        m_localSfxWav = std::move(wav);
        PlaySoundW(reinterpret_cast<LPCWSTR>(m_localSfxWav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
#endif
}

void AudioEngine::setMonitorEnabled(bool enabled) {
    m_monitorEnabled.store(enabled);
}

void AudioEngine::setMonitorDeviceId(const std::string& deviceId) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_monitorDeviceId = deviceId;
    }
    m_reopenMonitor.store(true);
}

std::string AudioEngine::monitorDeviceId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_monitorDeviceId;
}

std::vector<AudioChannelState> AudioEngine::channels() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<AudioChannelState> out;
    out.reserve(m_channels.size());
    for (const auto& c : m_channels) {
        out.push_back(c->state);
    }
    return out;
}

void AudioEngine::setChannelGain(const std::string& channelId, float gain) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& c : m_channels) {
        if (c->state.id == channelId) {
            c->state.gain = std::clamp(gain, 0.0f, 2.0f);
            break;
        }
    }
}

void AudioEngine::setChannelMuted(const std::string& channelId, bool muted) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& c : m_channels) {
        if (c->state.id == channelId) {
            c->state.muted = muted;
            break;
        }
    }
}

void AudioEngine::setChannelDelayMs(const std::string& channelId, int delayMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& c : m_channels) {
        if (c->state.id == channelId) {
            c->state.delayMs = std::clamp(delayMs, 0, 500);
            break;
        }
    }
}

void AudioEngine::setChannelFilters(const std::string& channelId, const AudioFilterConfig& filters) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& c : m_channels) {
        if (c->state.id == channelId) {
            c->state.filters = filters;
            break;
        }
    }
}

void AudioEngine::setAudioCallback(std::function<void(const float* stereoPcm, size_t frameCount, uint32_t sampleRate)> cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_audioCallback = std::move(cb);
}

void AudioEngine::captureLoop() {
#ifdef _WIN32
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCom);

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* audioClient = nullptr;
    IAudioCaptureClient* captureClient = nullptr;
    WAVEFORMATEX* mixFormat = nullptr;

    // Optional WASAPI loopback (Desktop / Browser / Video Audio)
    IMMDevice* loopDevice = nullptr;
    IAudioClient* loopClient = nullptr;
    IAudioCaptureClient* loopCapture = nullptr;
    WAVEFORMATEX* loopFormat = nullptr;

    // Optional WASAPI Headphone Monitor output (hear processed mic live)
    IMMDevice* monDevice = nullptr;
    IAudioClient* monClient = nullptr;
    IAudioRenderClient* monRender = nullptr;
    WAVEFORMATEX* monFormat = nullptr;
    UINT32 monBufferFrames = 0;
    bool monitorWasActive = false;

    auto releaseMonitor = [&]() {
        if (monClient) { monClient->Stop(); monClient->Release(); monClient = nullptr; }
        if (monRender) { monRender->Release(); monRender = nullptr; }
        if (monFormat) { CoTaskMemFree(monFormat); monFormat = nullptr; }
        if (monDevice) { monDevice->Release(); monDevice = nullptr; }
        monBufferFrames = 0;
    };

    auto openMonitor = [&]() {
        releaseMonitor();
        if (!enumerator) return;
        std::string wantedMonId;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            wantedMonId = m_monitorDeviceId;
        }
        HRESULT hrMon = E_FAIL;
        if (!wantedMonId.empty()) {
            const std::wstring wid = utf8ToWide(wantedMonId);
            hrMon = enumerator->GetDevice(wid.c_str(), &monDevice);
        }
        if (FAILED(hrMon) || !monDevice) {
            hrMon = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &monDevice);
        }
        if (SUCCEEDED(hrMon) && monDevice) {
            if (SUCCEEDED(monDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&monClient)))) {
                // Match the microphone's exact sample rate (or 48kHz fallback) using WASAPI's high-quality PCM auto-converter
                // so there is zero sample-rate mismatch, muffling, or pitch-shifting!
                const uint32_t targetRate = (mixFormat && mixFormat->nSamplesPerSec >= 8000)
                    ? mixFormat->nSamplesPerSec
                    : 48000u;

                WAVEFORMATEX* reqFmt = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
                if (reqFmt) {
                    reqFmt->wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
                    reqFmt->nChannels = 2;
                    reqFmt->nSamplesPerSec = targetRate;
                    reqFmt->wBitsPerSample = 32;
                    reqFmt->nBlockAlign = reqFmt->nChannels * (reqFmt->wBitsPerSample / 8);
                    reqFmt->nAvgBytesPerSec = reqFmt->nSamplesPerSec * reqFmt->nBlockAlign;
                    reqFmt->cbSize = 0;

                    const DWORD monFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                    const REFERENCE_TIME hnsDuration = 1000000; // 100ms jitter-free monitor buffer
                    if (SUCCEEDED(monClient->Initialize(AUDCLNT_SHAREMODE_SHARED, monFlags, hnsDuration, 0, reqFmt, nullptr))) {
                        monFormat = reqFmt;
                        monClient->GetBufferSize(&monBufferFrames);
                        if (SUCCEEDED(monClient->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&monRender)))) {
                            monClient->Start();
                        }
                    } else {
                        CoTaskMemFree(reqFmt);
                        if (SUCCEEDED(monClient->GetMixFormat(&monFormat))) {
                            if (SUCCEEDED(monClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsDuration, 0, monFormat, nullptr))) {
                                monClient->GetBufferSize(&monBufferFrames);
                                if (SUCCEEDED(monClient->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&monRender)))) {
                                    monClient->Start();
                                }
                            }
                        }
                    }
                }
            }
        }
    };

    auto releasePrimary = [&]() {
        if (audioClient) { audioClient->Stop(); audioClient->Release(); audioClient = nullptr; }
        if (captureClient) { captureClient->Release(); captureClient = nullptr; }
        if (mixFormat) { CoTaskMemFree(mixFormat); mixFormat = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    };

    auto openPrimary = [&]() {
        releasePrimary();
        if (!enumerator) return;
        std::string wantedId;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            wantedId = m_selectedDeviceId;
        }
        HRESULT hrDev = E_FAIL;
        if (!wantedId.empty()) {
            const std::wstring wid = utf8ToWide(wantedId);
            hrDev = enumerator->GetDevice(wid.c_str(), &device);
        }
        if (FAILED(hrDev) || !device) {
            hrDev = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
        }
        if (SUCCEEDED(hrDev) && device) {
            if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audioClient)))) {
                if (SUCCEEDED(audioClient->GetMixFormat(&mixFormat))) {
                    const REFERENCE_TIME hnsDuration = 200000;
                    if (SUCCEEDED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsDuration, 0, mixFormat, nullptr))) {
                        if (SUCCEEDED(audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&captureClient)))) {
                            audioClient->Start();
                        }
                    }
                }
            }
        }
    };

    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
        openPrimary();
        openMonitor();

        // Open default render endpoint in WASAPI Loopback mode for Desktop / Browser audio
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &loopDevice)) && loopDevice) {
            if (SUCCEEDED(loopDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&loopClient)))) {
                if (SUCCEEDED(loopClient->GetMixFormat(&loopFormat))) {
                    const REFERENCE_TIME hnsDuration = 200000;
                    if (SUCCEEDED(loopClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, hnsDuration, 0, loopFormat, nullptr))) {
                        if (SUCCEEDED(loopClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&loopCapture)))) {
                            loopClient->Start();
                        }
                    }
                }
            }
        }
    }

    std::vector<float> desktopScratch;

    while (m_running.load()) {
        if (m_reopenPrimary.exchange(false)) {
            openPrimary();
            openMonitor(); // Re-sync monitor sample rate to the newly selected mic
        }
        if (m_reopenMonitor.exchange(false)) {
            openMonitor();
        }

        // Pull latest desktop loopback stereo samples (if enabled)
        desktopScratch.clear();
        float deskPeak = 0.0f;
        if (loopCapture && loopFormat) {
            UINT32 loopPkt = 0;
            while (SUCCEEDED(loopCapture->GetNextPacketSize(&loopPkt)) && loopPkt > 0) {
                BYTE* lData = nullptr;
                UINT32 lFrames = 0;
                DWORD lFlags = 0;
                if (SUCCEEDED(loopCapture->GetBuffer(&lData, &lFrames, &lFlags, nullptr, nullptr))) {
                    const bool lFloat = (loopFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                                         (loopFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE && loopFormat->wBitsPerSample == 32));
                    const uint32_t lCh = std::max<uint32_t>(1, loopFormat->nChannels);
                    const bool enabled = m_desktopEnabled.load() && !m_desktopMuted.load();
                    const float gain = m_desktopGain.load();
                    if (enabled && !(lFlags & AUDCLNT_BUFFERFLAGS_SILENT) && lData) {
                        const size_t baseIdx = desktopScratch.size();
                        desktopScratch.resize(baseIdx + static_cast<size_t>(lFrames) * 2);
                        for (UINT32 i = 0; i < lFrames; ++i) {
                            float sL = 0.0f, sR = 0.0f;
                            if (lFloat) {
                                const float* fp = reinterpret_cast<const float*>(lData) + i * lCh;
                                sL = fp[0];
                                sR = (lCh > 1) ? fp[1] : sL;
                            } else if (loopFormat->wBitsPerSample == 16) {
                                const int16_t* ip = reinterpret_cast<const int16_t*>(lData) + i * lCh;
                                sL = static_cast<float>(ip[0]) / 32768.0f;
                                sR = (lCh > 1) ? (static_cast<float>(ip[1]) / 32768.0f) : sL;
                            }
                            sL = std::clamp(sL * gain, -1.0f, 1.0f);
                            sR = std::clamp(sR * gain, -1.0f, 1.0f);
                            desktopScratch[baseIdx + i * 2 + 0] = sL;
                            desktopScratch[baseIdx + i * 2 + 1] = sR;
                            deskPeak = std::max(deskPeak, std::max(std::fabs(sL), std::fabs(sR)));
                        }
                    }
                    loopCapture->ReleaseBuffer(lFrames);
                } else {
                    break;
                }
            }
        }
        m_desktopPeakDb.store(linearToDb(deskPeak));

        if (captureClient && mixFormat) {
            UINT32 packetLength = 0;
            while (SUCCEEDED(captureClient->GetNextPacketSize(&packetLength)) && packetLength > 0) {
                BYTE* data = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;
                if (SUCCEEDED(captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr))) {
                    float peak = 0.0f;
                    double sumSq = 0.0;
                    const bool isFloat = (mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                                          (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFormat->wBitsPerSample == 32));
                    const uint32_t chCount = std::max<uint32_t>(1, mixFormat->nChannels);

                    std::vector<float> mixedStereo;
                    std::vector<float> micMonitorSamples;
                    bool hasMediaAudioOut = false;
                    const bool wantMonitor = m_monitorEnabled.load();
                    std::function<void(const float*, size_t, uint32_t)> cbCopy;
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        cbCopy = m_audioCallback;
                        if (!m_channels.empty()) {
                            auto& ch = *m_channels.front();
                            if (cbCopy) mixedStereo.resize(static_cast<size_t>(numFrames) * 2);
                            const size_t deskFrames = desktopScratch.size() / 2;

                            // Pull matching phone mic samples (resampled if WASAPI mix rate != 48kHz)
                            std::vector<float> phoneScratch(numFrames, 0.0f);
                            float phonePeak = 0.0f;
                            const bool phoneActive = m_phoneEnabled.load() && !m_phoneMuted.load();
                            const float phoneGain = m_phoneGain.load();
                            if (phoneActive && numFrames > 0) {
                                std::lock_guard<std::mutex> plock(m_phoneAudioMutex);
                                if (!m_phoneAudioQueue.empty()) {
                                    const double ratio = static_cast<double>(m_phoneSampleRate) /
                                                         static_cast<double>(std::max<uint32_t>(8000, mixFormat->nSamplesPerSec));
                                    const size_t needed = std::min<size_t>(
                                        m_phoneAudioQueue.size(),
                                        static_cast<size_t>(std::ceil(numFrames * ratio)));
                                    for (UINT32 i = 0; i < numFrames; ++i) {
                                        const size_t srcIdx = static_cast<size_t>(i * ratio);
                                        if (srcIdx < needed) {
                                            const float ps = std::clamp(m_phoneAudioQueue[srcIdx] * phoneGain, -1.0f, 1.0f);
                                            phoneScratch[i] = ps;
                                            phonePeak = std::max(phonePeak, std::fabs(ps));
                                        }
                                    }
                                    m_phoneAudioQueue.erase(m_phoneAudioQueue.begin(),
                                                            m_phoneAudioQueue.begin() + static_cast<ptrdiff_t>(needed));
                                }
                            }
                            m_phonePeakDb.store(linearToDb(phonePeak));

                            // Pull matching stinger SFX stereo samples (48kHz resampled to WASAPI mix rate)
                            std::vector<float> sfxScratch(static_cast<size_t>(numFrames) * 2, 0.0f);
                            if (numFrames > 0) {
                                std::lock_guard<std::mutex> slock(m_sfxMutex);
                                if (!m_sfxQueue.empty()) {
                                    const size_t availFrames = m_sfxQueue.size() / 2;
                                    const double ratio = 48000.0 /
                                                         static_cast<double>(std::max<uint32_t>(8000, mixFormat->nSamplesPerSec));
                                    const size_t needed = std::min<size_t>(
                                        availFrames,
                                        static_cast<size_t>(std::ceil(numFrames * ratio)));
                                    for (UINT32 i = 0; i < numFrames; ++i) {
                                        const size_t srcIdx = static_cast<size_t>(i * ratio);
                                        if (srcIdx < needed) {
                                            sfxScratch[i * 2 + 0] = m_sfxQueue[srcIdx * 2 + 0];
                                            sfxScratch[i * 2 + 1] = m_sfxQueue[srcIdx * 2 + 1];
                                        }
                                    }
                                    m_sfxQueue.erase(m_sfxQueue.begin(),
                                                     m_sfxQueue.begin() + static_cast<ptrdiff_t>(needed * 2));
                                }
                            }

                            // Pull & sum matching per-source media stereo samples (video/audio/stream sources)
                            std::vector<float> mediaScratch(static_cast<size_t>(numFrames) * 2, 0.0f);
                            if (numFrames > 0) {
                                std::lock_guard<std::mutex> mlock(m_mediaAudioMutex);
                                const double outSr = static_cast<double>(std::max<uint32_t>(8000, mixFormat->nSamplesPerSec));
                                for (auto& [srcId, bus] : m_mediaBuses) {
                                    if (bus.muted || bus.queue.empty()) {
                                        bus.peakDb = -60.0f;
                                        continue;
                                    }
                                    hasMediaAudioOut = true;
                                    const size_t availFrames = bus.queue.size() / 2;
                                    const double ratio = static_cast<double>(bus.sampleRate) / outSr;
                                    const size_t needed = std::min<size_t>(
                                        availFrames,
                                        static_cast<size_t>(std::ceil(numFrames * ratio)));
                                    const float g = bus.gain;
                                    float busPeak = 0.0f;
                                    for (UINT32 i = 0; i < numFrames; ++i) {
                                        const size_t srcIdx = static_cast<size_t>(i * ratio);
                                        if (srcIdx < needed) {
                                            const float l = bus.queue[srcIdx * 2 + 0] * g;
                                            const float r = bus.queue[srcIdx * 2 + 1] * g;
                                            mediaScratch[i * 2 + 0] += l;
                                            mediaScratch[i * 2 + 1] += r;
                                            busPeak = std::max(busPeak, std::max(std::fabs(l), std::fabs(r)));
                                        }
                                    }
                                    bus.peakDb = linearToDb(busPeak);
                                    bus.queue.erase(bus.queue.begin(),
                                                    bus.queue.begin() + static_cast<ptrdiff_t>(needed * 2));
                                }
                            }
                            if (wantMonitor || hasMediaAudioOut) {
                                micMonitorSamples.resize(numFrames, 0.0f);
                            }

                            for (UINT32 i = 0; i < numFrames; ++i) {
                                float sample = 0.0f;
                                if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                                    if (isFloat) {
                                        sample = reinterpret_cast<const float*>(data)[i * chCount];
                                    } else if (mixFormat->wBitsPerSample == 16) {
                                        sample = static_cast<float>(reinterpret_cast<const int16_t*>(data)[i * chCount]) / 32768.0f;
                                    }
                                }
                                const float processed = ch.processSample(sample, mixFormat->nSamplesPerSec);
                                const float pMic = phoneScratch[i];
                                const float sfxL = sfxScratch[i * 2 + 0];
                                const float sfxR = sfxScratch[i * 2 + 1];
                                const float medL = mediaScratch[i * 2 + 0];
                                const float medR = mediaScratch[i * 2 + 1];
                                if (wantMonitor) {
                                    micMonitorSamples[i] = std::clamp(processed + pMic + (sfxL + sfxR + medL + medR) * 0.5f, -1.0f, 1.0f);
                                } else if (hasMediaAudioOut) {
                                    micMonitorSamples[i] = std::clamp((medL + medR) * 0.5f, -1.0f, 1.0f);
                                }
                                if (cbCopy) {
                                    const float dL = (i < deskFrames) ? desktopScratch[i * 2 + 0] : 0.0f;
                                    const float dR = (i < deskFrames) ? desktopScratch[i * 2 + 1] : 0.0f;
                                    mixedStereo[i * 2 + 0] = std::clamp(processed + dL + pMic + sfxL + medL, -1.0f, 1.0f);
                                    mixedStereo[i * 2 + 1] = std::clamp(processed + dR + pMic + sfxR + medR, -1.0f, 1.0f);
                                }
                                const float a = std::fabs(processed);
                                if (a > peak) peak = a;
                                sumSq += static_cast<double>(processed) * processed;
                            }
                            const float rms = numFrames > 0 ? static_cast<float>(std::sqrt(sumSq / numFrames)) : 0.0f;
                            ch.state.peakDb = linearToDb(peak);
                            ch.state.rmsDb = linearToDb(rms);
                        }
                    }
                    if ((wantMonitor || hasMediaAudioOut) && !micMonitorSamples.empty() && monRender && monClient && monFormat && monBufferFrames > 0) {
                        monitorWasActive = true;
                        UINT32 padding = 0;
                        if (SUCCEEDED(monClient->GetCurrentPadding(&padding)) && monBufferFrames > padding) {
                            const UINT32 avail = monBufferFrames - padding;
                            const UINT32 toWrite = std::min<UINT32>(avail, static_cast<UINT32>(micMonitorSamples.size()));
                            BYTE* outBuf = nullptr;
                            if (toWrite > 0 && SUCCEEDED(monRender->GetBuffer(toWrite, &outBuf)) && outBuf) {
                                const bool monFloat = (monFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                                                       (monFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE && monFormat->wBitsPerSample == 32));
                                const uint32_t monCh = std::max<uint32_t>(1, monFormat->nChannels);
                                if (monFloat) {
                                    float* fp = reinterpret_cast<float*>(outBuf);
                                    for (UINT32 i = 0; i < toWrite; ++i) {
                                        const float s = micMonitorSamples[i];
                                        for (uint32_t c = 0; c < monCh; ++c) fp[i * monCh + c] = s;
                                    }
                                } else if (monFormat->wBitsPerSample == 16) {
                                    int16_t* ip = reinterpret_cast<int16_t*>(outBuf);
                                    for (UINT32 i = 0; i < toWrite; ++i) {
                                        const int16_t s = static_cast<int16_t>(std::clamp(micMonitorSamples[i], -1.0f, 1.0f) * 32767.0f);
                                        for (uint32_t c = 0; c < monCh; ++c) ip[i * monCh + c] = s;
                                    }
                                }
                                monRender->ReleaseBuffer(toWrite, 0);
                            }
                        }
                    } else if (monitorWasActive && monRender && monClient && monBufferFrames > 0) {
                        // Immediately flush WASAPI render buffer to silence when muted / stopped
                        monitorWasActive = false;
                        monClient->Stop();
                        monClient->Reset();
                        BYTE* outBuf = nullptr;
                        if (SUCCEEDED(monRender->GetBuffer(monBufferFrames, &outBuf)) && outBuf) {
                            monRender->ReleaseBuffer(monBufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
                        }
                        monClient->Start();
                    }
                    if (cbCopy && !mixedStereo.empty()) {
                        cbCopy(mixedStereo.data(), numFrames, mixFormat->nSamplesPerSec);
                    }
                    captureClient->ReleaseBuffer(numFrames);
                } else {
                    break;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }

    releasePrimary();
    releaseMonitor();
    if (loopClient) { loopClient->Stop(); loopClient->Release(); }
    if (loopCapture) loopCapture->Release();
    if (loopFormat) CoTaskMemFree(loopFormat);
    if (loopDevice) loopDevice->Release();
    if (enumerator) enumerator->Release();
    if (comInit) CoUninitialize();
#endif
}

} // namespace cc
