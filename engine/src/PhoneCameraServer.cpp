#include "cc/PhoneCameraServer.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

namespace cc {

namespace {

#pragma pack(push, 1)
struct CCamHeader {
    char magic[4];      // "CCAM"
    uint8_t version;    // 1
    uint8_t type;       // 1=HELLO, 2=VIDEO_H264, 3=TELEMETRY, 4=TALLY, 5=PING
    uint16_t flags;     // bit 0 = keyframe
    uint32_t payloadSize;
    uint64_t ptsUs;
};
#pragma pack(pop)
static_assert(sizeof(CCamHeader) == 20, "CCamHeader must be 20 bytes");

constexpr uint8_t kTypeHello = 1;
constexpr uint8_t kTypeVideoH264 = 2;
constexpr uint8_t kTypeTelemetry = 3;
constexpr uint8_t kTypeTally = 4;
constexpr uint8_t kTypePing = 5;
constexpr uint8_t kTypeAudioPcm = 6;

std::string extractJsonString(const std::string& json, const std::string& key, const std::string& fallback = {}) {
    const std::string pat = "\"" + key + "\"";
    const size_t kpos = json.find(pat);
    if (kpos == std::string::npos) return fallback;
    const size_t colon = json.find(':', kpos + pat.size());
    if (colon == std::string::npos) return fallback;
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return fallback;
    const size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return fallback;
    return json.substr(q1 + 1, q2 - q1 - 1);
}

int extractJsonInt(const std::string& json, const std::string& key, int fallback = -1) {
    const std::string pat = "\"" + key + "\"";
    const size_t kpos = json.find(pat);
    if (kpos == std::string::npos) return fallback;
    const size_t colon = json.find(':', kpos + pat.size());
    if (colon == std::string::npos) return fallback;
    size_t p = colon + 1;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
    if (p >= json.size()) return fallback;
    char* endPtr = nullptr;
    const long v = std::strtol(json.c_str() + p, &endPtr, 10);
    if (endPtr == json.c_str() + p) return fallback;
    return static_cast<int>(v);
}

std::string sanitizeId(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        }
    }
    return out.empty() ? "cam1" : out;
}

#ifdef _WIN32
bool recvExact(SOCKET s, void* dst, size_t bytes) {
    auto* p = static_cast<char*>(dst);
    size_t got = 0;
    while (got < bytes) {
        const int n = recv(s, p + got, static_cast<int>(bytes - got), 0);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

bool sendAll(SOCKET s, const void* src, size_t bytes) {
    const auto* p = static_cast<const char*>(src);
    size_t sent = 0;
    while (sent < bytes) {
        const int n = send(s, p + sent, static_cast<int>(bytes - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}
#endif

} // namespace

struct PhoneCameraSource::DecoderState {
    AVCodecContext* ctx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    SwsContext* sws = nullptr;
    int swsW = 0;
    int swsH = 0;
    AVPixelFormat swsFmt = AV_PIX_FMT_NONE;

    uint64_t framesInWin = 0;
    uint64_t bytesInWin = 0;
    std::chrono::steady_clock::time_point winStart = std::chrono::steady_clock::now();

    bool ensureOpen() {
        if (ctx) return true;
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        if (!codec) return false;
        ctx = avcodec_alloc_context3(codec);
        if (!ctx) return false;
        // Single-threaded + LOW_DELAY = zero multi-frame decode pipeline buffering!
        ctx->thread_count = 1;
        ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        ctx->flags2 |= AV_CODEC_FLAG2_FAST;
        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }
        frame = av_frame_alloc();
        pkt = av_packet_alloc();
        return frame != nullptr && pkt != nullptr;
    }

    ~DecoderState() {
        if (sws) sws_freeContext(sws);
        if (pkt) av_packet_free(&pkt);
        if (frame) av_frame_free(&frame);
        if (ctx) avcodec_free_context(&ctx);
    }
};

PhoneCameraSource::PhoneCameraSource(std::string sourceId, std::string deviceId, std::string displayName)
    : m_sourceId(std::move(sourceId)),
      m_deviceId(std::move(deviceId)),
      m_dec(std::make_unique<DecoderState>()) {
    m_info.sourceId = m_sourceId;
    m_info.deviceId = m_deviceId;
    m_info.displayName = displayName.empty() ? m_sourceId : std::move(displayName);
}

PhoneCameraSource::~PhoneCameraSource() {
    stop();
}

std::string PhoneCameraSource::name() const {
    std::lock_guard<std::mutex> lock(m_infoMutex);
    return m_info.displayName;
}

bool PhoneCameraSource::latestFrame(VideoFrame& outFrame) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_latest.isValid()) return false;
    outFrame = m_latest;
    return true;
}

PhoneCameraInfo PhoneCameraSource::info() const {
    std::lock_guard<std::mutex> lock(m_infoMutex);
    return m_info;
}

void PhoneCameraSource::attachSocket(intptr_t sock, const std::string& remoteIp) {
    uint8_t curTally = 0;
    {
        std::lock_guard<std::mutex> sl(m_sockMutex);
        m_activeSock = sock;
    }
    {
        std::lock_guard<std::mutex> il(m_infoMutex);
        m_info.remoteIp = remoteIp;
        m_info.connected = true;
        curTally = m_info.tallyState;
    }
    // Reset decoder cleanly for new connection stream
    {
        std::lock_guard<std::mutex> dl(m_decMutex);
        m_dec = std::make_unique<DecoderState>();
    }
    setTallyState(curTally);
}

void PhoneCameraSource::detachSocket(intptr_t sock) {
    std::lock_guard<std::mutex> sl(m_sockMutex);
    if (m_activeSock == sock) {
        m_activeSock = -1;
        std::lock_guard<std::mutex> il(m_infoMutex);
        m_info.connected = false;
        m_info.measuredFps = 0.0;
        m_info.bitrateKbps = 0.0;
    }
}

void PhoneCameraSource::forceCloseSocket() {
#ifdef _WIN32
    SOCKET toShutdown = INVALID_SOCKET;
    {
        std::lock_guard<std::mutex> sl(m_sockMutex);
        if (m_activeSock >= 0) {
            toShutdown = static_cast<SOCKET>(m_activeSock);
            m_activeSock = -1;
        }
    }
    // Only shutdown() here so handleClient() unblocks from recv() and performs the sole closesocket()
    if (toShutdown != INVALID_SOCKET) {
        shutdown(toShutdown, SD_BOTH);
    }
    std::lock_guard<std::mutex> il(m_infoMutex);
    m_info.connected = false;
    m_info.measuredFps = 0.0;
    m_info.bitrateKbps = 0.0;
#endif
}

void PhoneCameraSource::updateHello(const std::string& displayName, uint32_t w, uint32_t h,
                                    int batteryPct, const std::string& lens) {
    std::lock_guard<std::mutex> lock(m_infoMutex);
    if (!displayName.empty()) m_info.displayName = displayName;
    if (w > 0) m_info.width = w;
    if (h > 0) m_info.height = h;
    if (batteryPct >= 0) m_info.batteryPct = batteryPct;
    if (!lens.empty()) m_info.lens = lens;
}

void PhoneCameraSource::updateTelemetry(int batteryPct, const std::string& lens) {
    std::lock_guard<std::mutex> lock(m_infoMutex);
    if (batteryPct >= 0) m_info.batteryPct = batteryPct;
    if (!lens.empty()) m_info.lens = lens;
}

void PhoneCameraSource::pushEncodedH264(const uint8_t* data, size_t size, uint64_t ptsUs, bool isKeyframe) {
    (void)isKeyframe;
    if (!data || size == 0) return;

    std::lock_guard<std::mutex> dl(m_decMutex);
    if (!m_dec || !m_dec->ensureOpen()) return;

    m_dec->bytesInWin += size;

    av_packet_unref(m_dec->pkt);
    if (av_new_packet(m_dec->pkt, static_cast<int>(size)) < 0) return;
    std::memcpy(m_dec->pkt->data, data, size);
    m_dec->pkt->pts = static_cast<int64_t>(ptsUs);

    if (avcodec_send_packet(m_dec->ctx, m_dec->pkt) < 0) {
        av_packet_unref(m_dec->pkt);
        return;
    }
    av_packet_unref(m_dec->pkt);

    while (avcodec_receive_frame(m_dec->ctx, m_dec->frame) == 0) {
        // Never display a corrupted/smeared frame if a packet was lost; hold the last clean frame until next IDR
        if (m_dec->frame->decode_error_flags != 0 || (m_dec->frame->flags & AV_FRAME_FLAG_CORRUPT)) {
            continue;
        }
        const int w = m_dec->frame->width;
        const int h = m_dec->frame->height;
        const auto fmt = static_cast<AVPixelFormat>(m_dec->frame->format);
        if (w <= 0 || h <= 0) continue;

        if (!m_dec->sws || m_dec->swsW != w || m_dec->swsH != h || m_dec->swsFmt != fmt) {
            if (m_dec->sws) sws_freeContext(m_dec->sws);
            m_dec->sws = sws_getContext(w, h, fmt, w, h, AV_PIX_FMT_BGRA,
                                        SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            if (m_dec->sws) {
                const int* coeffs = sws_getCoefficients(SWS_CS_ITU709);
                sws_setColorspaceDetails(m_dec->sws, coeffs, 0, coeffs, 1, 0, 1 << 16, 1 << 16);
            }
            m_dec->swsW = w;
            m_dec->swsH = h;
            m_dec->swsFmt = fmt;
        }
        if (!m_dec->sws) continue;

        VideoFrame vf;
        vf.width = static_cast<uint32_t>(w);
        vf.height = static_cast<uint32_t>(h);
        vf.stride = static_cast<uint32_t>(w) * 4;
        vf.format = PixelFormat::BGRA8;
        vf.timestampNs = ptsUs * 1000ULL;
        vf.data.resize(static_cast<size_t>(vf.stride) * static_cast<size_t>(h));

        uint8_t* dstData[1] = {vf.data.data()};
        int dstStride[1] = {static_cast<int>(vf.stride)};
        sws_scale(m_dec->sws, m_dec->frame->data, m_dec->frame->linesize, 0, h, dstData, dstStride);

        {
            std::lock_guard<std::mutex> fl(m_frameMutex);
            m_latest = std::move(vf);
            ++m_revision;
        }

        ++m_dec->framesInWin;
        const auto now = std::chrono::steady_clock::now();
        const double sec = std::chrono::duration<double>(now - m_dec->winStart).count();
        if (sec >= 1.0) {
            std::lock_guard<std::mutex> il(m_infoMutex);
            m_info.width = static_cast<uint32_t>(w);
            m_info.height = static_cast<uint32_t>(h);
            m_info.measuredFps = static_cast<double>(m_dec->framesInWin) / sec;
            m_info.bitrateKbps = (static_cast<double>(m_dec->bytesInWin) * 8.0 / 1000.0) / sec;
            m_dec->framesInWin = 0;
            m_dec->bytesInWin = 0;
            m_dec->winStart = now;
        }
    }
}

void PhoneCameraSource::setTallyState(uint8_t state) {
    {
        std::lock_guard<std::mutex> il(m_infoMutex);
        m_info.tallyState = state;
    }
#ifdef _WIN32
    std::lock_guard<std::mutex> sl(m_sockMutex);
    if (m_activeSock < 0) return;
    CCamHeader hdr{};
    std::memcpy(hdr.magic, "CCAM", 4);
    hdr.version = 1;
    hdr.type = kTypeTally;
    hdr.flags = 0;
    hdr.payloadSize = 1;
    hdr.ptsUs = 0;
    uint8_t buf[sizeof(CCamHeader) + 1];
    std::memcpy(buf, &hdr, sizeof(CCamHeader));
    buf[sizeof(CCamHeader)] = state;
    sendAll(static_cast<SOCKET>(m_activeSock), buf, sizeof(buf));
#endif
}

struct PhoneCameraServer::Impl {
    std::mutex lifecycleMutex;
    std::atomic<bool> running{false};
    uint16_t streamPort = kDefaultStreamPort;
    uint16_t discoveryPort = kDefaultDiscoveryPort;
    std::string bindIp = "0.0.0.0";

#ifdef _WIN32
    bool wsaStarted = false;
    SOCKET listenSock = INVALID_SOCKET;
    SOCKET discoverySock = INVALID_SOCKET;
#endif

    std::thread acceptThread;
    std::thread discoveryThread;

    mutable std::mutex phonesMutex;
    std::unordered_map<std::string, std::shared_ptr<PhoneCameraSource>> sources; // sourceId -> source
    std::function<void()> onListChanged;
    std::function<void(const float*, size_t, uint32_t)> onAudioPcm;

    Impl() {
#ifdef _WIN32
        WSADATA wsa{};
        wsaStarted = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
    }

    ~Impl() {
        stopLocked();
#ifdef _WIN32
        if (wsaStarted) {
            WSACleanup();
            wsaStarted = false;
        }
#endif
    }

    void stopLocked() {
        running.store(false);
#ifdef _WIN32
        // Wake any active phone client threads first via shutdown()
        std::vector<std::shared_ptr<PhoneCameraSource>> srcs;
        {
            std::lock_guard<std::mutex> lock(phonesMutex);
            for (const auto& [_, s] : sources) if (s) srcs.push_back(s);
        }
        for (auto& s : srcs) s->forceCloseSocket();
#endif
        // Join accept & discovery threads cleanly (guaranteed <= 100ms via select() timeout)
        if (acceptThread.joinable()) acceptThread.join();
        if (discoveryThread.joinable()) discoveryThread.join();
#ifdef _WIN32
        if (listenSock != INVALID_SOCKET) {
            closesocket(listenSock);
            listenSock = INVALID_SOCKET;
        }
        if (discoverySock != INVALID_SOCKET) {
            closesocket(discoverySock);
            discoverySock = INVALID_SOCKET;
        }
#endif
    }

    void notifyListChanged() {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(phonesMutex);
            cb = onListChanged;
        }
        if (cb) cb();
    }

#ifdef _WIN32
    void handleClient(SOCKET clientSock, std::string remoteIp) {
        // Low-latency socket tuning
        int nodelay = 1;
        setsockopt(clientSock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
        int rcvBuf = 256 * 1024;
        setsockopt(clientSock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));
        DWORD timeoutMs = 15000;
        setsockopt(clientSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

        std::shared_ptr<PhoneCameraSource> src;
        std::vector<uint8_t> payload;

        while (running.load()) {
            CCamHeader hdr{};
            if (!recvExact(clientSock, &hdr, sizeof(hdr))) break;
            if (std::memcmp(hdr.magic, "CCAM", 4) != 0 || hdr.version != 1) break;
            if (hdr.payloadSize > 4 * 1024 * 1024) break;

            payload.resize(hdr.payloadSize);
            if (hdr.payloadSize > 0 && !recvExact(clientSock, payload.data(), hdr.payloadSize)) break;

            if (hdr.type == kTypeHello) {
                const std::string json(reinterpret_cast<const char*>(payload.data()), payload.size());
                const std::string devId = sanitizeId(extractJsonString(json, "id", remoteIp));
                const std::string name = extractJsonString(json, "name", "Phone Cam (" + remoteIp + ")");
                const uint32_t w = static_cast<uint32_t>(std::max(0, extractJsonInt(json, "width", 1280)));
                const uint32_t h = static_cast<uint32_t>(std::max(0, extractJsonInt(json, "height", 720)));
                const int batt = extractJsonInt(json, "battery", -1);
                const std::string lens = extractJsonString(json, "lens", "1x");
                const std::string sourceId = "phone_" + devId;

                {
                    std::lock_guard<std::mutex> lock(phonesMutex);
                    auto it = sources.find(sourceId);
                    if (it == sources.end()) {
                        src = std::make_shared<PhoneCameraSource>(sourceId, devId, name);
                        sources[sourceId] = src;
                    } else {
                        src = it->second;
                    }
                }
                src->attachSocket(static_cast<intptr_t>(clientSock), remoteIp);
                src->updateHello(name, w, h, batt, lens);
                notifyListChanged();
            } else if (hdr.type == kTypeVideoH264) {
                if (!src) {
                    // Auto-register if phone skipped HELLO
                    const std::string devId = sanitizeId(remoteIp);
                    const std::string sourceId = "phone_" + devId;
                    {
                        std::lock_guard<std::mutex> lock(phonesMutex);
                        auto it = sources.find(sourceId);
                        if (it == sources.end()) {
                            src = std::make_shared<PhoneCameraSource>(sourceId, devId, "Phone Cam (" + remoteIp + ")");
                            sources[sourceId] = src;
                        } else {
                            src = it->second;
                        }
                    }
                    src->attachSocket(static_cast<intptr_t>(clientSock), remoteIp);
                    notifyListChanged();
                }
                src->pushEncodedH264(payload.data(), payload.size(), hdr.ptsUs, (hdr.flags & 1) != 0);
            } else if (hdr.type == kTypeTelemetry && src) {
                const std::string json(reinterpret_cast<const char*>(payload.data()), payload.size());
                const int batt = extractJsonInt(json, "battery", -1);
                const std::string lens = extractJsonString(json, "lens", {});
                src->updateTelemetry(batt, lens);
            } else if (hdr.type == kTypeAudioPcm && payload.size() >= 2) {
                // 48 kHz mono signed 16-bit LE PCM from phone microphone
                std::function<void(const float*, size_t, uint32_t)> audioCb;
                {
                    std::lock_guard<std::mutex> lock(phonesMutex);
                    audioCb = onAudioPcm;
                }
                if (audioCb) {
                    const size_t sampleCount = payload.size() / 2;
                    std::vector<float> mono(sampleCount);
                    const auto* s16 = reinterpret_cast<const int16_t*>(payload.data());
                    for (size_t i = 0; i < sampleCount; ++i) {
                        mono[i] = static_cast<float>(s16[i]) / 32768.0f;
                    }
                    audioCb(mono.data(), sampleCount, 48000);
                }
            }
        }

        if (src) {
            src->detachSocket(static_cast<intptr_t>(clientSock));
            notifyListChanged();
        }
        closesocket(clientSock);
    }

    void acceptLoop(SOCKET s) {
        while (running.load() && s != INVALID_SOCKET) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(s, &rfds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 100000; // 100ms max wait so stop()/restart NEVER hangs the UI thread!
            const int sel = select(0, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0 || !running.load()) continue;
            if (!FD_ISSET(s, &rfds)) continue;

            sockaddr_in addr{};
            int addrLen = sizeof(addr);
            SOCKET c = accept(s, reinterpret_cast<sockaddr*>(&addr), &addrLen);
            if (c == INVALID_SOCKET) {
                if (!running.load()) break;
                continue;
            }
            SetHandleInformation(reinterpret_cast<HANDLE>(c), HANDLE_FLAG_INHERIT, 0);
            char ipBuf[64]{};
            inet_ntop(AF_INET, &addr.sin_addr, ipBuf, sizeof(ipBuf));
            std::string ip(ipBuf);
            std::thread(&Impl::handleClient, this, c, std::move(ip)).detach();
        }
    }

    void discoveryLoop(SOCKET ds, uint16_t sPort, uint16_t dPort) {
        char buf[256];
        auto lastBeacon = std::chrono::steady_clock::now() - std::chrono::seconds(5);
        while (running.load() && ds != INVALID_SOCKET) {
            // Periodically announce Studio presence so phones reconnect automatically even if IP/port changed
            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastBeacon).count() >= 2000) {
                lastBeacon = now;
                std::ostringstream oss;
                oss << "{\"type\":\"studio\",\"name\":\"CricketCore Studio\",\"port\":" << sPort << "}";
                const std::string beacon = oss.str();
                sockaddr_in bcast{};
                bcast.sin_family = AF_INET;
                bcast.sin_addr.s_addr = INADDR_BROADCAST;
                bcast.sin_port = htons(dPort);
                sendto(ds, beacon.data(), static_cast<int>(beacon.size()), 0,
                       reinterpret_cast<const sockaddr*>(&bcast), sizeof(bcast));
            }

            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(ds, &rfds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 100000; // 100ms max wait so stop()/restart NEVER hangs!
            const int sel = select(0, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0 || !running.load() || !FD_ISSET(ds, &rfds)) continue;

            sockaddr_in from{};
            int fromLen = sizeof(from);
            const int n = recvfrom(ds, buf, sizeof(buf) - 1, 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n <= 0) {
                if (!running.load()) break;
                continue;
            }
            buf[n] = '\0';
            if (std::strstr(buf, "CCAM_DISCOVER") != nullptr) {
                std::ostringstream oss;
                oss << "{\"type\":\"studio\",\"name\":\"CricketCore Studio\",\"port\":" << sPort << "}";
                const std::string reply = oss.str();
                sendto(ds, reply.data(), static_cast<int>(reply.size()), 0,
                       reinterpret_cast<const sockaddr*>(&from), fromLen);
            }
        }
    }
#endif
};

PhoneCameraServer::PhoneCameraServer() : m_impl(std::make_unique<Impl>()) {}

PhoneCameraServer::~PhoneCameraServer() {
    stop();
}

bool PhoneCameraServer::start(uint16_t streamPort, uint16_t discoveryPort, const std::string& bindIp) {
#ifdef _WIN32
    std::lock_guard<std::mutex> llock(m_impl->lifecycleMutex);
    // Always stop cleanly first so repeated Apply & Restart clicks can NEVER crash or double-spawn threads!
    m_impl->stopLocked();

    if (!m_impl->wsaStarted) return false;
    m_impl->streamPort = streamPort;
    m_impl->discoveryPort = discoveryPort;
    m_impl->bindIp = bindIp.empty() ? "0.0.0.0" : bindIp;

    // 1. TCP Stream Listener (default Port 9400) — NON-INHERITABLE so WebView2 child processes never hijack it!
    m_impl->listenSock = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (m_impl->listenSock == INVALID_SOCKET) {
        m_impl->listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (m_impl->listenSock == INVALID_SOCKET) {
            m_impl->stopLocked();
            return false;
        }
        SetHandleInformation(reinterpret_cast<HANDLE>(m_impl->listenSock), HANDLE_FLAG_INHERIT, 0);
    }
    int reuse = 1;
    setsockopt(m_impl->listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    if (m_impl->bindIp == "0.0.0.0" || inet_pton(AF_INET, m_impl->bindIp.c_str(), &bindAddr.sin_addr) != 1) {
        bindAddr.sin_addr.s_addr = INADDR_ANY;
    }
    bindAddr.sin_port = htons(streamPort);
    if (bind(m_impl->listenSock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR) {
        // Fallback to INADDR_ANY if a specific IP couldn't be bound
        bindAddr.sin_addr.s_addr = INADDR_ANY;
        m_impl->bindIp = "0.0.0.0";
        if (bind(m_impl->listenSock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) == SOCKET_ERROR) {
            m_impl->stopLocked();
            return false;
        }
    }
    if (listen(m_impl->listenSock, 8) == SOCKET_ERROR) {
        m_impl->stopLocked();
        return false;
    }

    // 2. UDP Auto-Discovery Responder (default Port 9401) — NON-INHERITABLE
    m_impl->discoverySock = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (m_impl->discoverySock == INVALID_SOCKET) {
        m_impl->discoverySock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m_impl->discoverySock != INVALID_SOCKET) {
            SetHandleInformation(reinterpret_cast<HANDLE>(m_impl->discoverySock), HANDLE_FLAG_INHERIT, 0);
        }
    }
    if (m_impl->discoverySock != INVALID_SOCKET) {
        setsockopt(m_impl->discoverySock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        int bcast = 1;
        setsockopt(m_impl->discoverySock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
        DWORD rcvTo = 500;
        setsockopt(m_impl->discoverySock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTo), sizeof(rcvTo));
        sockaddr_in dAddr{};
        dAddr.sin_family = AF_INET;
        dAddr.sin_addr.s_addr = INADDR_ANY;
        dAddr.sin_port = htons(discoveryPort);
        if (bind(m_impl->discoverySock, reinterpret_cast<sockaddr*>(&dAddr), sizeof(dAddr)) == SOCKET_ERROR) {
            closesocket(m_impl->discoverySock);
            m_impl->discoverySock = INVALID_SOCKET;
        }
    }

    m_impl->running.store(true);
    m_impl->acceptThread = std::thread(&Impl::acceptLoop, m_impl.get(), m_impl->listenSock);
    if (m_impl->discoverySock != INVALID_SOCKET) {
        m_impl->discoveryThread = std::thread(&Impl::discoveryLoop, m_impl.get(),
                                              m_impl->discoverySock, streamPort, discoveryPort);
    }
    return true;
#else
    (void)streamPort; (void)discoveryPort; (void)bindIp;
    return false;
#endif
}

void PhoneCameraServer::stop() {
    std::lock_guard<std::mutex> llock(m_impl->lifecycleMutex);
    m_impl->stopLocked();
}

bool PhoneCameraServer::isRunning() const {
    return m_impl->running.load();
}

uint16_t PhoneCameraServer::streamPort() const {
    return m_impl->streamPort;
}

uint16_t PhoneCameraServer::discoveryPort() const {
    return m_impl->discoveryPort;
}

std::string PhoneCameraServer::bindIp() const {
    return m_impl->bindIp;
}

std::vector<PhoneCameraInfo> PhoneCameraServer::listPhones() const {
    std::vector<PhoneCameraInfo> out;
    std::lock_guard<std::mutex> lock(m_impl->phonesMutex);
    out.reserve(m_impl->sources.size());
    for (const auto& [_, src] : m_impl->sources) {
        if (src) out.push_back(src->info());
    }
    return out;
}

std::shared_ptr<PhoneCameraSource> PhoneCameraServer::getOrCreateSource(const std::string& sourceId,
                                                                        const std::string& displayName) {
    std::lock_guard<std::mutex> lock(m_impl->phonesMutex);
    auto it = m_impl->sources.find(sourceId);
    if (it != m_impl->sources.end()) return it->second;
    std::string devId = sourceId;
    if (devId.rfind("phone_", 0) == 0) devId = devId.substr(6);
    auto src = std::make_shared<PhoneCameraSource>(sourceId, devId, displayName.empty() ? sourceId : displayName);
    m_impl->sources[sourceId] = src;
    return src;
}

void PhoneCameraServer::syncTallyStates(const std::vector<std::string>& previewSourceIds,
                                        const std::vector<std::string>& programSourceIds) {
    std::vector<std::shared_ptr<PhoneCameraSource>> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_impl->phonesMutex);
        for (const auto& [_, s] : m_impl->sources) {
            if (s) snapshot.push_back(s);
        }
    }
    for (const auto& src : snapshot) {
        const std::string sid = src->id();
        const bool inProgram = std::find(programSourceIds.begin(), programSourceIds.end(), sid) != programSourceIds.end();
        const bool inPreview = std::find(previewSourceIds.begin(), previewSourceIds.end(), sid) != previewSourceIds.end();
        const uint8_t desired = inProgram ? 2 : (inPreview ? 1 : 0);
        if (src->info().tallyState != desired) {
            src->setTallyState(desired);
        }
    }
}

void PhoneCameraServer::setPhoneListChangedCallback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(m_impl->phonesMutex);
    m_impl->onListChanged = std::move(cb);
}

void PhoneCameraServer::setAudioCallback(std::function<void(const float* monoSamples, size_t count, uint32_t sampleRate)> cb) {
    std::lock_guard<std::mutex> lock(m_impl->phonesMutex);
    m_impl->onAudioPcm = std::move(cb);
}

std::vector<std::string> PhoneCameraServer::localLanIpv4Addresses() {
    std::vector<std::string> ips;
#ifdef _WIN32
    ULONG bufLen = 16384;
    std::vector<uint8_t> buf(bufLen);
    auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                             nullptr, adapters, &bufLen) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    }
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                             nullptr, adapters, &bufLen) == NO_ERROR) {
        for (auto* a = adapters; a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
                char ipStr[64]{};
                if (inet_ntop(AF_INET, &sin->sin_addr, ipStr, sizeof(ipStr))) {
                    std::string s(ipStr);
                    if (s.rfind("169.254.", 0) != 0 && s != "127.0.0.1") {
                        ips.push_back(std::move(s));
                    }
                }
            }
        }
    }
#endif
    return ips;
}

} // namespace cc
