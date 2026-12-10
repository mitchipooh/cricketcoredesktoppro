#pragma once

#include "cc/Types.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cc {

struct OutputConfig {
    uint32_t width = 1280;
    uint32_t height = 720;
    int fps = 30;
    int videoBitrateKbps = 4500;
    int audioBitrateKbps = 128;
    int replayDurationSeconds = 20;
    bool streamDelayEnabled = true;
    int streamDelaySeconds = 5;
    std::string outputDirectory; // defaults to %USERPROFILE%\Videos\CricketCoreDesktopPro
    void* d3d11Device = nullptr; // optional shared ID3D11Device* for zero-copy GPU encoding
};

struct OutputTelemetry {
    std::string activeVideoEncoder = "Not started";
    bool gpuZeroCopyActive = false;
    double bitrateKbps = 0.0;
    uint64_t encodedVideoFrames = 0;
    uint64_t repeatedProgramFrames = 0;
    uint64_t droppedVideoFrames = 0;
    uint64_t totalStreamBytesSent = 0;
    int rtmpConnectedCount = 0;
    int rtmpTotalCount = 0;
    bool recordingActive = false;
    bool streamingActive = false;
    bool replayBufferActive = false;
    int replayBufferedSeconds = 0;
    std::string lastRecordingPath;
    std::string lastReplayPath;
};

class OutputPipeline {
public:
    OutputPipeline();
    ~OutputPipeline();

    bool initialize(const OutputConfig& config);
    void shutdown();

    // Non-blocking frame/audio ingestion from D3D11Compositor and AudioEngine
    void pushVideoFrame(const VideoFrame& bgraFrame);
    // Zero-copy GPU ingestion: converts BGRA8 ID3D11Texture2D* directly to NV12 VRAM surface for hardware encoder.
    // Returns true if handled on GPU; returns false if GPU-direct encoding is inactive (caller may fall back to pushVideoFrame).
    bool pushD3D11Texture(void* d3d11Texture2D, uint32_t width, uint32_t height, uint64_t timestampNs);
    void pushAudioPcm(const float* stereoFloat, size_t frameCount, uint32_t sampleRate);

    // Decoupled output controls
    bool startRecording(std::string& outFilePath);
    void stopRecording();

    bool startStreaming(const std::vector<StreamDestination>& destinations);
    void stopStreaming();

    void setReplayBufferEnabled(bool enabled, int durationSeconds = 20);
    void setStreamDelay(bool enabled, int durationSeconds = 5);
    bool saveReplayClip(std::string& outFilePath, const std::string& nameSuffix = "");

    void setOutputDirectory(const std::string& dir);
    std::string outputDirectory() const;
    OutputTelemetry telemetry() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace cc
