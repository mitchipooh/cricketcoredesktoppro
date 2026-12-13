#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cc {

enum class PixelFormat {
    BGRA8,
    RGBA8,
    NV12
};

struct VideoFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    PixelFormat format = PixelFormat::BGRA8;
    uint64_t timestampNs = 0;
    std::vector<uint8_t> data;

    bool isValid() const {
        return width > 0 && height > 0 && !data.empty();
    }
};

enum class SourceKind {
    ColorBars,
    SolidColor,
    CameraMediaFoundation,
    ImageFile,
    ScreenCapture,
    NetworkStream,
    MobileWebRTC
};

enum class TransitionType {
    Cut,
    Fade,
    SlideLeft,
    SlideRight,
    ZoomIn,
    DipToBlack
};

struct SceneItem {
    std::string id;
    std::string sourceId;
    std::string name;
    float x = 0.0f;       // normalized [0..1]
    float y = 0.0f;       // normalized [0..1]
    float width = 1.0f;   // normalized (can exceed 1.0 for overscan)
    float height = 1.0f;  // normalized (can exceed 1.0 for overscan)
    float cropLeft = 0.0f;   // [0..0.95] OBS-style Alt+drag edge crop
    float cropTop = 0.0f;
    float cropRight = 0.0f;
    float cropBottom = 0.0f;
    float opacity = 1.0f;
    bool visible = true;
    bool restartOnActivate = false;
    bool startAfterPrevious = false;
    bool randomOrder = false;
};

struct Scene {
    std::string id;
    std::string name;
    std::vector<SceneItem> items;
    bool replayCapture = false;
};

struct AudioFilterConfig {
    bool highPassWindCut = true;   // 80 Hz HPF for outdoor wind rumble
    bool noiseGate = false;
    float noiseGateThresholdDb = -42.0f;
    bool compressorLimiter = true; // prevents clipping on wicket cheers
};

struct AudioChannelState {
    std::string id;
    std::string name;
    std::string deviceId;
    float gain = 1.0f;             // linear 0.0 .. 2.0
    bool muted = false;
    bool monitor = false;
    int delayMs = 0;               // 0 .. 500ms sync offset
    float peakDb = -60.0f;
    float rmsDb = -60.0f;
    AudioFilterConfig filters;
};

struct StreamDestination {
    std::string id;
    std::string name;
    std::string rtmpUrl;
    std::string streamKey;
    bool enabled = true;
    bool connected = false;
    int reconnectAttempts = 0;
};

struct MatchSummary {
    std::string id;
    std::string title;
    std::string teamA;
    std::string teamB;
    std::string status;
    std::string scoreText;
};

struct HighlightBookmark {
    std::string id;
    std::string label;        // e.g. "WICKET", "SIX", "FOUR", "Manual"
    uint64_t sessionSeconds = 0;
    std::string scoreContext;
};

struct EngineStats {
    double fps = 0.0;
    double renderTimeMs = 0.0;
    uint64_t framesRendered = 0;
    uint64_t framesDropped = 0;
    std::string gpuAdapterName = "Initializing...";
    std::string activeVideoEncoder = "Auto (Probing...)";
    bool d3dHardware = false;
    bool recording = false;
    bool streaming = false;
    bool replayBufferActive = false;
    int replayBufferedSeconds = 0;
    double outputBitrateKbps = 0.0;
    uint64_t encodedVideoFrames = 0;
    uint64_t repeatedProgramFrames = 0;
    uint64_t totalStreamBytesSent = 0;
    int activeRtmpConnected = 0;
    int activeRtmpTotal = 0;
    std::string lastRecordingPath;
    std::string lastReplayPath;
};

} // namespace cc
