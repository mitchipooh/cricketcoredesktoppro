#pragma once

#include "cc/AudioEngine.h"
#include "cc/D3D11Compositor.h"
#include "cc/OutputPipeline.h"
#include "cc/PhoneCameraServer.h"
#include "cc/SceneGraph.h"
#include "cc/Types.h"
#include "cc/VideoSource.h"

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cc {

class BroadcastEngine {
public:
    BroadcastEngine();
    ~BroadcastEngine();

    bool initialize();
    void shutdown();

    SceneGraph& sceneGraph() { return m_sceneGraph; }
    D3D11Compositor& compositor() { return m_compositor; }
    AudioEngine& audio() { return m_audio; }
    PhoneCameraServer& phoneCameras() { return m_phoneServer; }

    std::string registerSource(std::shared_ptr<IVideoSource> source);
    void removeSource(const std::string& sourceId);
    void clearSources();
    void resetToDefaultScenes();
    std::shared_ptr<IVideoSource> getSource(const std::string& sourceId) const;
    std::vector<std::shared_ptr<IVideoSource>> listSources() const;

    // Replay buffer, multi-scene replay capture, on-air replay playback & highlight bookmarks
    void setReplayBufferEnabled(bool enabled, int durationSeconds = 20);
    void syncMultiSceneReplayBuffers();
    std::string ensureInstantReplayScene();
    bool triggerInstantReplay(std::string& outMessage, const std::string& contextLabel = "");
    bool playLastReplayOnAir(float playbackSpeed, std::string& outMessage);
    bool playClipBatchOnAir(const std::vector<std::string>& clipPaths, float playbackSpeed, std::string& outMessage);
    bool playReplayFileOnAir(const std::string& clipPath, float playbackSpeed, std::string& outMessage);
    bool previewReplayFile(const std::string& clipPath, float playbackSpeed);
    std::string previewReplayPath() const;
    void stopReplayOnAir();
    bool isReplayOnAir() const;
    bool replayPlaybackState(double& outPosSec, double& outDurSec, bool& outPaused) const;
    void setReplayPaused(bool paused);
    void setReplayPlaybackSpeed(float speed);
    void seekReplayFraction(float fraction);
    void setReplayTrimOutSeconds(double outSec);
    bool trimReplayClipMkv(const std::string& inputPath, double startSec, double endSec,
                           const std::string& outputPath, std::string& outMessage) const;
    bool exportCompilationMkv(const std::vector<std::string>& clipPaths,
                              const std::string& outputPath,
                              std::string& outMessage) const;
    void addHighlightBookmark(const std::string& label, const std::string& scoreContext);
    std::vector<HighlightBookmark> highlights() const;

    // Multi-RTMP & decoupled MKV recording controls
    std::vector<StreamDestination> destinations() const;
    void setDestinations(const std::vector<StreamDestination>& dests);
    void addDestination(const StreamDestination& dest);
    void removeDestination(const std::string& id);
    bool setRecording(bool active, std::string* outFilePath = nullptr);
    bool setStreaming(bool active);
    void setStreamDelay(bool enabled, int durationSeconds);
    // Output resolution, FPS & bitrate control (reconfigures D3D11 tap + FFmpeg hardware encoder)
    bool setOutputProfile(uint32_t width, uint32_t height, int fps, int videoBitrateKbps);

    void setRecordingsDirectory(const std::string& dir);
    std::string recordingsDirectory() const;

    EngineStats stats() const;

private:
    SceneGraph m_sceneGraph;
    D3D11Compositor m_compositor;
    AudioEngine m_audio;
    OutputPipeline m_output;
    PhoneCameraServer m_phoneServer;

    struct SceneReplayBuffer {
        std::string sceneId;
        std::string sceneName;
        std::unique_ptr<OutputPipeline> pipeline;
        std::atomic<bool> running{false};
        std::thread feederThread;
    };
    void stopAllSceneReplayBuffers();
    bool startNextQueuedReplayClip(float playbackSpeed, std::string& outMessage);
    std::string mainBroadcastSceneId() const;

    mutable std::mutex m_replayBufMutex;
    std::unordered_map<std::string, std::shared_ptr<SceneReplayBuffer>> m_sceneReplayBuffers;
    std::vector<std::string> m_lastReplayBatchPaths;
    std::deque<std::string> m_replayQueue;
    float m_activeReplaySpeed = 1.0f;

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<IVideoSource>> m_sources;
    std::vector<StreamDestination> m_destinations;
    std::vector<HighlightBookmark> m_highlights;
    bool m_recording = false;
    bool m_streaming = false;
    bool m_replayEnabled = true;
    int m_replaySeconds = 20;
    bool m_streamDelayEnabled = true;
    int m_streamDelaySeconds = 5;
    bool m_replayOnAir = false;
    std::string m_replaySceneId;
    std::string m_preReplayProgramSceneId;
    std::string m_activeReplaySourceId;
    std::string m_previewReplayPath;
    uint64_t m_sessionStartSec = 0;
    uint64_t m_nextBookmarkId = 1;
};

} // namespace cc
