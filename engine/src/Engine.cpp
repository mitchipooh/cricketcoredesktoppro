#include "cc/Engine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

namespace cc {

namespace {
uint64_t nowSeconds() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<seconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace

BroadcastEngine::BroadcastEngine() = default;

BroadcastEngine::~BroadcastEngine() {
    shutdown();
}

bool BroadcastEngine::initialize() {
    m_sessionStartSec = nowSeconds();

    if (!m_compositor.initialize()) {
        return false;
    }

    m_compositor.setSceneGraph(&m_sceneGraph);
    m_compositor.setSourceLookup([this](const std::string& id) {
        return this->getSource(id);
    });

    // Seed default broadcast scenes & sources so the studio is immediately alive
    resetToDefaultScenes();

    // Initialize native WASAPI audio engine and register default capture device
    m_audio.initialize();
    auto audioDevices = AudioEngine::enumerateInputDevices();
    if (!audioDevices.empty()) {
        m_audio.addInputChannel("Commentary Mic (" + audioDevices.front().friendlyName + ")", audioDevices.front().id);
    } else {
        m_audio.addInputChannel("Commentary Mic (No Device)", "");
    }

    // Default RTMP destination placeholder
    StreamDestination yt;
    yt.id = "dest_youtube";
    yt.name = "YouTube Live (Primary)";
    yt.rtmpUrl = "rtmps://a.rtmps.youtube.com/live2";
    yt.enabled = true;
    m_destinations.push_back(yt);

    // Initialize LGPL FFmpeg hardware OutputPipeline (Intel QSV / NVENC / AMF / OpenH264)
    OutputConfig outCfg;
    outCfg.width = 1280;
    outCfg.height = 720;
    outCfg.fps = 30;
    outCfg.videoBitrateKbps = 4500;
    outCfg.audioBitrateKbps = 128;
    outCfg.replayDurationSeconds = m_replaySeconds;
    outCfg.streamDelayEnabled = m_streamDelayEnabled;
    outCfg.streamDelaySeconds = m_streamDelaySeconds;
    outCfg.d3d11Device = m_compositor.nativeD3D11Device();
    m_output.initialize(outCfg);

    // Wire zero-copy D3D11 VRAM Program tap (with automatic CPU fallback) & WASAPI PCM audio tap into OutputPipeline
    m_compositor.setProgramTextureCallback([this](void* d3d11Tex, uint32_t w, uint32_t h, uint64_t tsNs) {
        return m_output.pushD3D11Texture(d3d11Tex, w, h, tsNs);
    }, outCfg.width, outCfg.height, outCfg.fps);
    m_compositor.setProgramFrameCallback([this](const VideoFrame& frame) {
        m_output.pushVideoFrame(frame);
    }, outCfg.width, outCfg.height, outCfg.fps);

    m_audio.setAudioCallback([this](const float* stereo, size_t frames, uint32_t rate) {
        m_output.pushAudioPcm(stereo, frames, rate);
        std::lock_guard<std::mutex> lock(m_replayBufMutex);
        for (const auto& [_, buf] : m_sceneReplayBuffers) {
            if (buf && buf->running.load() && buf->pipeline) {
                buf->pipeline->pushAudioPcm(stereo, frames, rate);
            }
        }
    });

    m_compositor.startRenderLoop(60);
    m_phoneServer.setAudioCallback([this](const float* mono, size_t count, uint32_t rate) {
        m_audio.pushPhoneAudioPcm(mono, count, rate);
    });
    m_phoneServer.start();
    return true;
}

void BroadcastEngine::shutdown() {
    m_phoneServer.stop();
    m_compositor.setProgramTextureCallback(nullptr);
    m_compositor.setProgramFrameCallback(nullptr);
    m_audio.setAudioCallback(nullptr);
    stopAllSceneReplayBuffers();
    m_output.shutdown();
    m_compositor.stopRenderLoop();
    m_compositor.shutdown();
    m_audio.shutdown();

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [_, src] : m_sources) {
        if (src) src->stop();
    }
    m_sources.clear();
}

std::string BroadcastEngine::registerSource(std::shared_ptr<IVideoSource> source) {
    if (!source) return {};
    std::string id = source->id();
    std::string srcName = source->name();
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(source)) {
        ff->setAudioCallback([this, id, srcName](const float* stereoPcm, size_t frameCount, uint32_t sampleRate) {
            // Only play audio for media sources that are currently visible on Program (Live)
            // (or Preview when Studio Mode is OFF, which mirrors Program)
            bool activeOnAir = false;
            if (auto prog = m_sceneGraph.getProgramSceneCopy()) {
                for (const auto& item : prog->items) {
                    if (item.visible && item.sourceId == id) {
                        activeOnAir = true;
                        break;
                    }
                }
            }
            if (activeOnAir) {
                m_audio.pushSourceAudioPcm(id, srcName, stereoPcm, frameCount, sampleRate);
            }
        });
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sources[id] = std::move(source);
    return id;
}

void BroadcastEngine::removeSource(const std::string& sourceId) {
    std::shared_ptr<IVideoSource> removed;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sources.find(sourceId);
        if (it != m_sources.end()) {
            removed = std::move(it->second);
            m_sources.erase(it);
        }
    }
    if (removed) removed->stop();
    m_audio.removeSourceAudioBus(sourceId);
}

void BroadcastEngine::clearSources() {
    std::unordered_map<std::string, std::shared_ptr<IVideoSource>> oldSources;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        oldSources.swap(m_sources);
    }
    for (auto& [_, src] : oldSources) {
        if (src) src->stop();
    }
    m_audio.clearSourceAudioBuses();
}

void BroadcastEngine::resetToDefaultScenes() {
    clearSources();

    auto colorBars = std::make_shared<ColorBarSource>("src_colorbars", "Broadcast Color Bars (720p)");
    colorBars->start();
    registerSource(colorBars);

    auto pitchSlate = std::make_shared<SolidColorSource>("src_slate", "Match Slate (Deep Pitch Navy)", 15, 23, 42);
    pitchSlate->start();
    registerSource(pitchSlate);

    Scene mainScene;
    mainScene.id = "scene_1";
    mainScene.name = "Main Broadcast";
    SceneItem barItem;
    barItem.id = "item_1";
    barItem.sourceId = colorBars->id();
    barItem.name = colorBars->name();
    mainScene.items.push_back(std::move(barItem));

    Scene replayScene;
    replayScene.id = "scene_replay";
    replayScene.name = "Instant Replay";

    Scene breakScene;
    breakScene.id = "scene_2";
    breakScene.name = "Innings Break Slate";
    SceneItem slateItem;
    slateItem.id = "item_2";
    slateItem.sourceId = pitchSlate->id();
    slateItem.name = pitchSlate->name();
    breakScene.items.push_back(std::move(slateItem));

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_replaySceneId = replayScene.id;
    }

    m_sceneGraph.replaceAll({std::move(mainScene), std::move(replayScene), std::move(breakScene)}, "scene_2", "scene_1");
}

std::shared_ptr<IVideoSource> BroadcastEngine::getSource(const std::string& sourceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sources.find(sourceId);
    return it == m_sources.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<IVideoSource>> BroadcastEngine::listSources() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::shared_ptr<IVideoSource>> out;
    out.reserve(m_sources.size());
    for (const auto& [_, src] : m_sources) {
        out.push_back(src);
    }
    return out;
}

void BroadcastEngine::setReplayBufferEnabled(bool enabled, int durationSeconds) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_replayEnabled = enabled;
        m_replaySeconds = std::clamp(durationSeconds, 5, 60);
    }
    m_output.setReplayBufferEnabled(enabled, durationSeconds);
    std::lock_guard<std::mutex> lock(m_replayBufMutex);
    for (const auto& [_, buf] : m_sceneReplayBuffers) {
        if (buf && buf->pipeline) {
            buf->pipeline->setReplayBufferEnabled(enabled, durationSeconds);
        }
    }
}

void BroadcastEngine::stopAllSceneReplayBuffers() {
    std::unordered_map<std::string, std::shared_ptr<SceneReplayBuffer>> old;
    {
        std::lock_guard<std::mutex> lock(m_replayBufMutex);
        old.swap(m_sceneReplayBuffers);
    }
    for (auto& [_, buf] : old) {
        if (!buf) continue;
        buf->running.store(false);
        if (buf->feederThread.joinable()) buf->feederThread.join();
        if (buf->pipeline) buf->pipeline->shutdown();
    }
}

void BroadcastEngine::syncMultiSceneReplayBuffers() {
    const auto allScenes = m_sceneGraph.scenes();
    std::unordered_map<std::string, std::string> desired; // sceneId -> sceneName (max 4)
    for (const auto& sc : allScenes) {
        if (sc.replayCapture && sc.name != "Instant Replay" && desired.size() < 4) {
            desired[sc.id] = sc.name;
        }
    }

    int replaySec = 20;
    bool replayOn = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        replaySec = m_replaySeconds;
        replayOn = m_replayEnabled;
    }

    std::vector<std::shared_ptr<SceneReplayBuffer>> toStop;
    {
        std::lock_guard<std::mutex> lock(m_replayBufMutex);
        for (auto it = m_sceneReplayBuffers.begin(); it != m_sceneReplayBuffers.end();) {
            auto found = desired.find(it->first);
            if (found == desired.end()) {
                toStop.push_back(it->second);
                it = m_sceneReplayBuffers.erase(it);
            } else {
                it->second->sceneName = found->second;
                ++it;
            }
        }
    }
    for (auto& buf : toStop) {
        if (!buf) continue;
        buf->running.store(false);
        if (buf->feederThread.joinable()) buf->feederThread.join();
        if (buf->pipeline) buf->pipeline->shutdown();
    }

    for (const auto& [sceneId, sceneName] : desired) {
        {
            std::lock_guard<std::mutex> lock(m_replayBufMutex);
            if (m_sceneReplayBuffers.count(sceneId)) continue;
        }

        auto buf = std::make_shared<SceneReplayBuffer>();
        buf->sceneId = sceneId;
        buf->sceneName = sceneName;
        buf->pipeline = std::make_unique<OutputPipeline>();

        OutputConfig cfg;
        cfg.width = 1280;
        cfg.height = 720;
        cfg.fps = 30;
        cfg.videoBitrateKbps = 2500;
        cfg.audioBitrateKbps = 128;
        cfg.replayDurationSeconds = replaySec;
        cfg.outputDirectory = m_output.outputDirectory();

        if (!buf->pipeline->initialize(cfg)) continue;
        buf->pipeline->setReplayBufferEnabled(replayOn, replaySec);
        buf->running.store(true);

        buf->feederThread = std::thread([this, buf]() {
            while (buf->running.load()) {
                const auto tickStart = std::chrono::steady_clock::now();
                if (auto sc = m_sceneGraph.getSceneCopy(buf->sceneId)) {
                    for (const auto& item : sc->items) {
                        if (!item.visible || item.sourceId == "src_replay_active") continue;
                        if (auto src = getSource(item.sourceId)) {
                            VideoFrame frame;
                            if (src->latestFrame(frame) && frame.isValid()) {
                                buf->pipeline->pushVideoFrame(frame);
                                break;
                            }
                        }
                    }
                }
                const auto elapsed = std::chrono::steady_clock::now() - tickStart;
                const auto sleepDur = std::chrono::milliseconds(33) - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
                if (sleepDur.count() > 0) {
                    std::this_thread::sleep_for(sleepDur);
                }
            }
        });

        std::lock_guard<std::mutex> lock(m_replayBufMutex);
        m_sceneReplayBuffers[sceneId] = std::move(buf);
    }
}

std::string BroadcastEngine::ensureInstantReplayScene() {
    const std::string id = m_sceneGraph.ensureSceneAtIndex("Instant Replay", 1);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_replaySceneId = id;
    return id;
}

std::string BroadcastEngine::mainBroadcastSceneId() const {
    const auto allScenes = m_sceneGraph.scenes();
    for (const auto& s : allScenes) {
        if (s.name == "Main Broadcast") return s.id;
    }
    for (const auto& s : allScenes) {
        if (s.name != "Instant Replay") return s.id;
    }
    return allScenes.empty() ? std::string() : allScenes.front().id;
}

bool BroadcastEngine::triggerInstantReplay(std::string& outMessage, const std::string& contextLabel) {
    std::vector<std::pair<std::string, std::shared_ptr<SceneReplayBuffer>>> activeSceneBufs;
    {
        std::lock_guard<std::mutex> lock(m_replayBufMutex);
        for (const auto& [_, buf] : m_sceneReplayBuffers) {
            if (buf && buf->running.load() && buf->pipeline) {
                activeSceneBufs.emplace_back(buf->sceneName, buf);
            }
        }
    }

    const std::string ctx = contextLabel.empty() ? "Replay" : contextLabel;
    // Build a short filename tag from the first token of contextLabel (e.g. SIX, FOUR, WICKET, Replay)
    std::string ctxTag;
    for (char c : ctx) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            ctxTag.push_back(c);
            if (ctxTag.size() >= 14) break;
        } else if (!ctxTag.empty()) {
            break;
        }
    }

    std::vector<std::pair<std::string, std::string>> savedClips; // (angleName, path)
    for (const auto& [angleName, buf] : activeSceneBufs) {
        std::string clipPath;
        const std::string suffix = ctxTag.empty() ? angleName : (ctxTag + "_" + angleName);
        if (buf->pipeline->saveReplayClip(clipPath, suffix)) {
            savedClips.emplace_back(angleName, clipPath);
        }
    }

    // Always fall back to main Program replay buffer if no checked scenes produced a clip
    if (savedClips.empty()) {
        std::string savedPath;
        const std::string suffix = ctxTag.empty() ? "Program" : (ctxTag + "_Program");
        if (!m_output.saveReplayClip(savedPath, suffix)) {
            outMessage = "Replay buffer is still filling (wait ~2s for first keyframe).";
            return false;
        }
        savedClips.emplace_back("Program", savedPath);
    }

    // Populate the dedicated Instant Replay scene with all latest captured replay angles
    const std::string replaySceneId = ensureInstantReplayScene();
    for (int slot = 0; slot < 8; ++slot) {
        removeSource("src_replay_slot_" + std::to_string(slot));
    }
    m_sceneGraph.clearSceneItems(replaySceneId);

    for (size_t i = 0; i < savedClips.size(); ++i) {
        const auto& [angleName, clipPath] = savedClips[i];
        const std::string slotId = "src_replay_slot_" + std::to_string(i);
        const std::string displayName = ctx + " [" + angleName + "]";
        auto clipSrc = std::make_shared<FFmpegMediaSource>(
            slotId, displayName, clipPath, SourceKind::ImageFile, true, 1.0f);
        clipSrc->start();
        registerSource(clipSrc);

        SceneItem item;
        item.sourceId = slotId;
        item.name = displayName;
        item.x = 0.0f;
        item.y = 0.0f;
        item.width = 1.0f;
        item.height = 1.0f;
        item.opacity = 1.0f;
        item.visible = (i == 0); // Primary angle visible; additional angles ready to toggle/preview
        m_sceneGraph.addItemToScene(replaySceneId, item);
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastReplayBatchPaths.clear();
    for (const auto& [angleName, clipPath] : savedClips) {
        m_lastReplayBatchPaths.push_back(clipPath);
        HighlightBookmark bm;
        bm.id = "bm_" + std::to_string(m_nextBookmarkId++);
        bm.label = ctx + " [" + angleName + "]";
        bm.sessionSeconds = nowSeconds() - m_sessionStartSec;
        bm.scoreContext = clipPath;
        m_highlights.push_back(bm);
    }
    if (savedClips.size() == 1) {
        outMessage = "Saved " + ctx + " [" + savedClips.front().first + "]";
    } else {
        outMessage = "Saved " + std::to_string(savedClips.size()) + " replay angles for " + ctx;
    }
    return true;
}

bool BroadcastEngine::playLastReplayOnAir(float playbackSpeed, std::string& outMessage) {
    namespace fs = std::filesystem;
    std::vector<std::string> batch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& p : m_lastReplayBatchPaths) {
            if (!p.empty() && fs::exists(p)) batch.push_back(p);
        }
    }

    if (batch.empty()) {
        std::string clipPath = m_output.telemetry().lastReplayPath;
        if (clipPath.empty() || !fs::exists(clipPath)) {
            std::error_code ec;
            fs::file_time_type newestTime{};
            std::string newestPath;
            for (const auto& entry : fs::directory_iterator(m_output.outputDirectory(), ec)) {
                if (!entry.is_regular_file()) continue;
                const std::string fname = entry.path().filename().string();
                if (fname.rfind("replay_", 0) == 0 && entry.path().extension() == ".mkv") {
                    const auto wt = entry.last_write_time(ec);
                    if (newestPath.empty() || wt > newestTime) {
                        newestTime = wt;
                        newestPath = entry.path().string();
                    }
                }
            }
            clipPath = newestPath;
        }
        if (clipPath.empty() || !fs::exists(clipPath)) {
            outMessage = "No saved replay clip found. Click 'Save 20s' first.";
            return false;
        }
        batch.push_back(clipPath);
    }

    return playClipBatchOnAir(batch, playbackSpeed, outMessage);
}

bool BroadcastEngine::playClipBatchOnAir(const std::vector<std::string>& clipPaths, float playbackSpeed, std::string& outMessage) {
    namespace fs = std::filesystem;
    std::vector<std::string> valid;
    for (const auto& p : clipPaths) {
        if (!p.empty() && fs::exists(p)) valid.push_back(p);
    }
    if (valid.empty()) {
        outMessage = "No valid replay clip files found.";
        return false;
    }

    stopReplayOnAir();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_replayQueue.clear();
        for (const auto& p : valid) m_replayQueue.push_back(p);
        m_activeReplaySpeed = std::clamp(playbackSpeed, 0.25f, 2.0f);
    }
    return startNextQueuedReplayClip(playbackSpeed, outMessage);
}

bool BroadcastEngine::startNextQueuedReplayClip(float playbackSpeed, std::string& outMessage) {
    std::string nextPath;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_replayQueue.empty()) return false;
        nextPath = m_replayQueue.front();
        m_replayQueue.pop_front();
    }
    return playReplayFileOnAir(nextPath, playbackSpeed, outMessage);
}

bool BroadcastEngine::playReplayFileOnAir(const std::string& clipPath, float playbackSpeed, std::string& outMessage) {
    namespace fs = std::filesystem;
    if (clipPath.empty() || !fs::exists(clipPath)) {
        outMessage = "Replay clip file not found: " + clipPath;
        return false;
    }

    const float speed = std::clamp(playbackSpeed, 0.25f, 2.0f);
    char speedBuf[16];
    std::snprintf(speedBuf, sizeof(speedBuf), "%.2gx", speed);
    const std::string speedTag(speedBuf);

    const std::string replaySceneId = ensureInstantReplayScene();
    std::shared_ptr<IVideoSource> oldSrc;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) oldSrc = it->second;
        }
        const std::string curProg = m_sceneGraph.programSceneId();
        if (curProg != replaySceneId) {
            m_preReplayProgramSceneId = curProg;
        }
        m_activeReplaySpeed = speed;
    }
    if (oldSrc) oldSrc->stop();

    const std::string srcId = "src_replay_active";
    auto replaySrc = std::make_shared<FFmpegMediaSource>(
        srcId,
        "Instant Replay (" + speedTag + ")",
        clipPath,
        SourceKind::ImageFile,
        false,
        speed);

    replaySrc->setPlaybackFinishedCallback([this]() {
        // Play next queued multi-angle clip if available; otherwise fade back to live Program
        std::string nextClip;
        float nextSpeed = 1.0f;
        std::string prevScene;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_replayOnAir) return;
            if (!m_replayQueue.empty()) {
                nextClip = m_replayQueue.front();
                m_replayQueue.pop_front();
                nextSpeed = m_activeReplaySpeed;
            } else {
                m_replayOnAir = false;
                prevScene = m_preReplayProgramSceneId;
            }
        }
        if (!nextClip.empty()) {
            std::thread([this, nextClip, nextSpeed]() {
                std::string dummy;
                playReplayFileOnAir(nextClip, nextSpeed, dummy);
            }).detach();
            return;
        }
        const std::string targetLive = mainBroadcastSceneId().empty() ? prevScene : mainBroadcastSceneId();
        if (!targetLive.empty()) {
            m_sceneGraph.setProgramScene(targetLive);
        }
    });

    replaySrc->start();
    registerSource(replaySrc);

    m_sceneGraph.clearSceneItems(replaySceneId);
    SceneItem item;
    item.sourceId = srcId;
    item.name = replaySrc->name();
    m_sceneGraph.addItemToScene(replaySceneId, item);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activeReplaySourceId = srcId;
        m_replayOnAir = true;
    }

    // Cut Program directly to Instant Replay (leaving Preview untouched in Studio Mode;
    // the full-screen themed Replay Splash stinger covers the cut cleanly).
    m_sceneGraph.setProgramScene(replaySceneId);

    outMessage = "Playing Replay (" + speedTag + ") On-Air: " + clipPath;
    return true;
}

void BroadcastEngine::stopReplayOnAir() {
    std::string prevScene;
    std::shared_ptr<IVideoSource> oldSrc;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const bool wasOnAir = m_replayOnAir;
        m_replayOnAir = false;
        m_replayQueue.clear();
        if (wasOnAir) prevScene = m_preReplayProgramSceneId;
        if (!m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) {
                oldSrc = it->second;
            }
        }
    }
    if (oldSrc) oldSrc->stop();
    if (!prevScene.empty()) {
        const std::string targetLive = mainBroadcastSceneId().empty() ? prevScene : mainBroadcastSceneId();
        m_sceneGraph.setProgramScene(targetLive);
    }
}

bool BroadcastEngine::isReplayOnAir() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_replayOnAir;
}

bool BroadcastEngine::previewReplayFile(const std::string& clipPath, float playbackSpeed) {
    namespace fs = std::filesystem;
    if (clipPath.empty() || !fs::exists(clipPath)) return false;

    const std::string replaySceneId = ensureInstantReplayScene();
    const float speed = std::clamp(playbackSpeed, 0.25f, 2.0f);
    const std::string prevId = "src_replay_preview";
    removeSource(prevId);

    auto prevSrc = std::make_shared<FFmpegMediaSource>(
        prevId, "Replay Preview: " + fs::path(clipPath).filename().string(),
        clipPath, SourceKind::ImageFile, true, speed);
    prevSrc->start();
    registerSource(prevSrc);

    m_sceneGraph.clearSceneItems(replaySceneId);
    SceneItem item;
    item.sourceId = prevId;
    item.name = prevSrc->name();
    m_sceneGraph.addItemToScene(replaySceneId, item);
    m_sceneGraph.setPreviewScene(replaySceneId);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_previewReplayPath = clipPath;
    }
    return true;
}

std::string BroadcastEngine::previewReplayPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_previewReplayPath;
}

bool BroadcastEngine::replayPlaybackState(double& outPosSec, double& outDurSec, bool& outPaused) const {
    std::shared_ptr<IVideoSource> src;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_replayOnAir && !m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) src = it->second;
        }
        if (!src) {
            auto it = m_sources.find("src_replay_preview");
            if (it != m_sources.end()) src = it->second;
        }
    }
    auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(src);
    if (!ff) return false;
    outPosSec = ff->positionSeconds();
    outDurSec = ff->durationSeconds();
    outPaused = ff->isPaused();
    return true;
}

void BroadcastEngine::setReplayPaused(bool paused) {
    std::shared_ptr<IVideoSource> src;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_replayOnAir && !m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) src = it->second;
        }
        if (!src) {
            auto it = m_sources.find("src_replay_preview");
            if (it != m_sources.end()) src = it->second;
        }
    }
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(src)) {
        ff->setPaused(paused);
    }
}

void BroadcastEngine::setReplayPlaybackSpeed(float speed) {
    const float clamped = std::clamp(speed, 0.25f, 2.0f);
    std::shared_ptr<IVideoSource> activeSrc;
    std::shared_ptr<IVideoSource> previewSrc;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activeReplaySpeed = clamped;
        if (m_replayOnAir && !m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) activeSrc = it->second;
        }
        auto pit = m_sources.find("src_replay_preview");
        if (pit != m_sources.end()) previewSrc = pit->second;
    }
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(activeSrc)) {
        ff->setPlaybackSpeed(clamped);
    }
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(previewSrc)) {
        ff->setPlaybackSpeed(clamped);
    }
}

void BroadcastEngine::seekReplayFraction(float fraction) {
    std::shared_ptr<IVideoSource> src;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_replayOnAir && !m_activeReplaySourceId.empty()) {
            auto it = m_sources.find(m_activeReplaySourceId);
            if (it != m_sources.end()) src = it->second;
        }
        if (!src) {
            auto it = m_sources.find("src_replay_preview");
            if (it != m_sources.end()) src = it->second;
        }
    }
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(src)) {
        ff->seekToFraction(fraction);
    }
}

void BroadcastEngine::setReplayTrimOutSeconds(double outSec) {
    std::shared_ptr<IVideoSource> src;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_replayOnAir || m_activeReplaySourceId.empty()) return;
        auto it = m_sources.find(m_activeReplaySourceId);
        if (it != m_sources.end()) src = it->second;
    }
    if (auto ff = std::dynamic_pointer_cast<FFmpegMediaSource>(src)) {
        ff->setTrimOutSeconds(outSec);
    }
}

bool BroadcastEngine::trimReplayClipMkv(const std::string& inputPath, double startSec, double endSec,
                                        const std::string& outputPath, std::string& outMessage) const {
    namespace fs = std::filesystem;
    if (inputPath.empty() || !fs::exists(inputPath)) {
        outMessage = "Source clip not found.";
        return false;
    }
    if (endSec <= startSec + 0.2) {
        outMessage = "Out point must be after In point.";
        return false;
    }

    AVFormatContext* inFmt = nullptr;
    if (avformat_open_input(&inFmt, inputPath.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(inFmt, nullptr) < 0) {
        if (inFmt) avformat_close_input(&inFmt);
        outMessage = "Could not open source clip for trimming.";
        return false;
    }

    AVFormatContext* outFmt = nullptr;
    if (avformat_alloc_output_context2(&outFmt, nullptr, "matroska", outputPath.c_str()) < 0 || !outFmt) {
        avformat_close_input(&inFmt);
        outMessage = "Could not allocate trimmed output context.";
        return false;
    }

    std::vector<int> streamMap(inFmt->nb_streams, -1);
    for (unsigned i = 0; i < inFmt->nb_streams; ++i) {
        const auto t = inFmt->streams[i]->codecpar->codec_type;
        if (t == AVMEDIA_TYPE_VIDEO || t == AVMEDIA_TYPE_AUDIO) {
            AVStream* outSt = avformat_new_stream(outFmt, nullptr);
            if (outSt && avcodec_parameters_copy(outSt->codecpar, inFmt->streams[i]->codecpar) >= 0) {
                outSt->codecpar->codec_tag = 0;
                outSt->time_base = inFmt->streams[i]->time_base;
                streamMap[i] = outSt->index;
            }
        }
    }

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, outputPath.c_str(), AVIO_FLAG_WRITE) < 0) {
            avformat_close_input(&inFmt);
            avformat_free_context(outFmt);
            outMessage = "Could not open output file: " + outputPath;
            return false;
        }
    }

    if (avformat_write_header(outFmt, nullptr) < 0) {
        if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
        avformat_close_input(&inFmt);
        avformat_free_context(outFmt);
        outMessage = "Failed to write trimmed clip header.";
        return false;
    }

    const int64_t seekTarget = static_cast<int64_t>(std::max(0.0, startSec) * static_cast<double>(AV_TIME_BASE));
    av_seek_frame(inFmt, -1, seekTarget, AVSEEK_FLAG_BACKWARD);

    std::vector<int64_t> firstPts(outFmt->nb_streams, AV_NOPTS_VALUE);
    AVPacket* pkt = av_packet_alloc();
    int written = 0;

    while (av_read_frame(inFmt, pkt) >= 0) {
        if (pkt->stream_index < 0 || static_cast<size_t>(pkt->stream_index) >= streamMap.size() ||
            streamMap[pkt->stream_index] < 0) {
            av_packet_unref(pkt);
            continue;
        }
        AVStream* inSt = inFmt->streams[pkt->stream_index];
        const double ptsSec = (pkt->pts != AV_NOPTS_VALUE) ? (static_cast<double>(pkt->pts) * av_q2d(inSt->time_base)) : -1.0;
        if (ptsSec >= 0.0 && ptsSec > endSec) {
            av_packet_unref(pkt);
            if (inSt->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) break;
            continue;
        }
        if (ptsSec >= 0.0 && ptsSec < startSec - 0.5 && written == 0) {
            av_packet_unref(pkt);
            continue;
        }

        const int outIdx = streamMap[pkt->stream_index];
        AVStream* outSt = outFmt->streams[outIdx];
        av_packet_rescale_ts(pkt, inSt->time_base, outSt->time_base);

        if (firstPts[outIdx] == AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE) {
            firstPts[outIdx] = pkt->pts;
        }
        const int64_t base = (firstPts[outIdx] != AV_NOPTS_VALUE) ? firstPts[outIdx] : 0;
        if (pkt->pts != AV_NOPTS_VALUE) pkt->pts = std::max<int64_t>(0, pkt->pts - base);
        if (pkt->dts != AV_NOPTS_VALUE) pkt->dts = std::max<int64_t>(0, pkt->dts - base);
        pkt->stream_index = outIdx;
        pkt->pos = -1;

        if (av_interleaved_write_frame(outFmt, pkt) >= 0) {
            ++written;
        }
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    av_write_trailer(outFmt);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
    avformat_close_input(&inFmt);
    avformat_free_context(outFmt);

    if (written == 0) {
        std::error_code ec;
        fs::remove(outputPath, ec);
        outMessage = "Trim range contained no video frames.";
        return false;
    }

    char durBuf[24];
    std::snprintf(durBuf, sizeof(durBuf), "%.1fs", endSec - startSec);
    outMessage = std::string("Saved trimmed replay (") + durBuf + ") -> " + fs::path(outputPath).filename().string();
    return true;
}

bool BroadcastEngine::exportCompilationMkv(const std::vector<std::string>& clipPaths,
                                           const std::string& outputPath,
                                           std::string& outMessage) const {
    namespace fs = std::filesystem;
    std::vector<std::string> valid;
    for (const auto& p : clipPaths) {
        if (!p.empty() && fs::exists(p)) valid.push_back(p);
    }
    if (valid.empty()) {
        outMessage = "No valid clip files found to export.";
        return false;
    }

    AVFormatContext* outFmt = nullptr;
    if (avformat_alloc_output_context2(&outFmt, nullptr, "matroska", outputPath.c_str()) < 0 || !outFmt) {
        outMessage = "Could not create output Matroska context.";
        return false;
    }

    // Probe first clip to copy stream parameters
    AVFormatContext* probe = nullptr;
    if (avformat_open_input(&probe, valid.front().c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(probe, nullptr) < 0) {
        if (probe) avformat_close_input(&probe);
        avformat_free_context(outFmt);
        outMessage = "Could not open first clip for compilation export.";
        return false;
    }

    int outVideoIdx = -1;
    int outAudioIdx = -1;
    for (unsigned i = 0; i < probe->nb_streams; ++i) {
        const auto type = probe->streams[i]->codecpar->codec_type;
        if (type == AVMEDIA_TYPE_VIDEO && outVideoIdx < 0) {
            AVStream* st = avformat_new_stream(outFmt, nullptr);
            if (st && avcodec_parameters_copy(st->codecpar, probe->streams[i]->codecpar) >= 0) {
                st->codecpar->codec_tag = 0;
                st->time_base = probe->streams[i]->time_base;
                outVideoIdx = st->index;
            }
        } else if (type == AVMEDIA_TYPE_AUDIO && outAudioIdx < 0) {
            AVStream* st = avformat_new_stream(outFmt, nullptr);
            if (st && avcodec_parameters_copy(st->codecpar, probe->streams[i]->codecpar) >= 0) {
                st->codecpar->codec_tag = 0;
                st->time_base = probe->streams[i]->time_base;
                outAudioIdx = st->index;
            }
        }
    }
    avformat_close_input(&probe);

    if (outVideoIdx < 0) {
        avformat_free_context(outFmt);
        outMessage = "No video stream found in clips.";
        return false;
    }

    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&outFmt->pb, outputPath.c_str(), AVIO_FLAG_WRITE) < 0) {
            avformat_free_context(outFmt);
            outMessage = "Could not open output file for writing: " + outputPath;
            return false;
        }
    }

    if (avformat_write_header(outFmt, nullptr) < 0) {
        if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
        avformat_free_context(outFmt);
        outMessage = "Failed to write compilation header.";
        return false;
    }

    int64_t videoPtsOffset = 0;
    int64_t audioPtsOffset = 0;
    AVPacket* pkt = av_packet_alloc();
    int clipsWritten = 0;

    for (const auto& clipPath : valid) {
        AVFormatContext* inFmt = nullptr;
        if (avformat_open_input(&inFmt, clipPath.c_str(), nullptr, nullptr) < 0) continue;
        if (avformat_find_stream_info(inFmt, nullptr) < 0) {
            avformat_close_input(&inFmt);
            continue;
        }

        int inVideoIdx = -1, inAudioIdx = -1;
        for (unsigned i = 0; i < inFmt->nb_streams; ++i) {
            const auto t = inFmt->streams[i]->codecpar->codec_type;
            if (t == AVMEDIA_TYPE_VIDEO && inVideoIdx < 0) inVideoIdx = static_cast<int>(i);
            else if (t == AVMEDIA_TYPE_AUDIO && inAudioIdx < 0) inAudioIdx = static_cast<int>(i);
        }

        int64_t maxVidPts = 0;
        int64_t maxAudPts = 0;
        int64_t firstVidPts = AV_NOPTS_VALUE;
        int64_t firstAudPts = AV_NOPTS_VALUE;

        while (av_read_frame(inFmt, pkt) >= 0) {
            const bool isV = (pkt->stream_index == inVideoIdx && outVideoIdx >= 0);
            const bool isA = (pkt->stream_index == inAudioIdx && outAudioIdx >= 0);
            if (!isV && !isA) {
                av_packet_unref(pkt);
                continue;
            }
            AVStream* inSt = inFmt->streams[pkt->stream_index];
            AVStream* outSt = outFmt->streams[isV ? outVideoIdx : outAudioIdx];
            av_packet_rescale_ts(pkt, inSt->time_base, outSt->time_base);

            if (isV) {
                if (firstVidPts == AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE) firstVidPts = pkt->pts;
                const int64_t base = (firstVidPts != AV_NOPTS_VALUE) ? firstVidPts : 0;
                if (pkt->pts != AV_NOPTS_VALUE) {
                    pkt->pts = std::max<int64_t>(0, pkt->pts - base) + videoPtsOffset;
                    maxVidPts = std::max(maxVidPts, pkt->pts + std::max<int64_t>(1, pkt->duration));
                }
                if (pkt->dts != AV_NOPTS_VALUE) {
                    pkt->dts = std::max<int64_t>(0, pkt->dts - base) + videoPtsOffset;
                }
                pkt->stream_index = outVideoIdx;
            } else {
                if (firstAudPts == AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE) firstAudPts = pkt->pts;
                const int64_t base = (firstAudPts != AV_NOPTS_VALUE) ? firstAudPts : 0;
                if (pkt->pts != AV_NOPTS_VALUE) {
                    pkt->pts = std::max<int64_t>(0, pkt->pts - base) + audioPtsOffset;
                    maxAudPts = std::max(maxAudPts, pkt->pts + std::max<int64_t>(1, pkt->duration));
                }
                if (pkt->dts != AV_NOPTS_VALUE) {
                    pkt->dts = std::max<int64_t>(0, pkt->dts - base) + audioPtsOffset;
                }
                pkt->stream_index = outAudioIdx;
            }
            pkt->pos = -1;
            av_interleaved_write_frame(outFmt, pkt);
            av_packet_unref(pkt);
        }

        if (maxVidPts > videoPtsOffset) videoPtsOffset = maxVidPts;
        if (maxAudPts > audioPtsOffset) audioPtsOffset = maxAudPts;
        ++clipsWritten;
        avformat_close_input(&inFmt);
    }

    av_packet_free(&pkt);
    av_write_trailer(outFmt);
    if (!(outFmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&outFmt->pb);
    avformat_free_context(outFmt);

    outMessage = "Exported compilation (" + std::to_string(clipsWritten) + " clips) -> " + outputPath;
    return clipsWritten > 0;
}

void BroadcastEngine::addHighlightBookmark(const std::string& label, const std::string& scoreContext) {
    std::lock_guard<std::mutex> lock(m_mutex);
    HighlightBookmark bm;
    bm.id = "bm_" + std::to_string(m_nextBookmarkId++);
    bm.label = label;
    bm.sessionSeconds = nowSeconds() - m_sessionStartSec;
    bm.scoreContext = scoreContext;
    m_highlights.push_back(bm);
}

std::vector<HighlightBookmark> BroadcastEngine::highlights() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_highlights;
}

std::vector<StreamDestination> BroadcastEngine::destinations() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_destinations;
}

void BroadcastEngine::setDestinations(const std::vector<StreamDestination>& dests) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_destinations = dests;
}

void BroadcastEngine::addDestination(const StreamDestination& dest) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_destinations.push_back(dest);
}

void BroadcastEngine::removeDestination(const std::string& id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_destinations.erase(
        std::remove_if(m_destinations.begin(), m_destinations.end(),
                       [&](const StreamDestination& d) { return d.id == id; }),
        m_destinations.end());
}

bool BroadcastEngine::setRecording(bool active, std::string* outFilePath) {
    if (active) {
        std::string path;
        const bool ok = m_output.startRecording(path);
        if (outFilePath) *outFilePath = path;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_recording = ok;
        return ok;
    }
    m_output.stopRecording();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_recording = false;
    return false;
}

bool BroadcastEngine::setStreaming(bool active) {
    if (active) {
        std::vector<StreamDestination> dests;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            dests = m_destinations;
        }
        const bool ok = m_output.startStreaming(dests);
        std::lock_guard<std::mutex> lock(m_mutex);
        m_streaming = ok;
        return ok;
    }
    m_output.stopStreaming();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_streaming = false;
    return false;
}

void BroadcastEngine::setStreamDelay(bool enabled, int durationSeconds) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_streamDelayEnabled = enabled;
        m_streamDelaySeconds = std::clamp(durationSeconds, 0, 60);
    }
    m_output.setStreamDelay(enabled, durationSeconds);
}

bool BroadcastEngine::setOutputProfile(uint32_t width, uint32_t height, int fps, int videoBitrateKbps) {
    const std::string prevDir = m_output.outputDirectory();
    m_compositor.setProgramTextureCallback(nullptr);
    m_compositor.setProgramFrameCallback(nullptr);
    m_audio.setAudioCallback(nullptr);
    m_output.shutdown();

    OutputConfig outCfg;
    outCfg.width = std::clamp<uint32_t>(width, 640, 1920);
    outCfg.height = std::clamp<uint32_t>(height, 360, 1080);
    outCfg.fps = std::clamp(fps, 15, 60);
    outCfg.videoBitrateKbps = std::clamp(videoBitrateKbps, 800, 20000);
    outCfg.audioBitrateKbps = 128;
    outCfg.replayDurationSeconds = m_replaySeconds;
    outCfg.streamDelayEnabled = m_streamDelayEnabled;
    outCfg.streamDelaySeconds = m_streamDelaySeconds;
    outCfg.outputDirectory = prevDir;
    outCfg.d3d11Device = m_compositor.nativeD3D11Device();

    const bool ok = m_output.initialize(outCfg);
    if (ok) {
        m_compositor.setProgramTextureCallback([this](void* d3d11Tex, uint32_t w, uint32_t h, uint64_t tsNs) {
            return m_output.pushD3D11Texture(d3d11Tex, w, h, tsNs);
        }, outCfg.width, outCfg.height, outCfg.fps);
        m_compositor.setProgramFrameCallback([this](const VideoFrame& frame) {
            m_output.pushVideoFrame(frame);
        }, outCfg.width, outCfg.height, outCfg.fps);
        m_audio.setAudioCallback([this](const float* stereo, size_t frames, uint32_t rate) {
            m_output.pushAudioPcm(stereo, frames, rate);
            std::lock_guard<std::mutex> lock(m_replayBufMutex);
            for (const auto& [_, buf] : m_sceneReplayBuffers) {
                if (buf && buf->running.load() && buf->pipeline) {
                    buf->pipeline->pushAudioPcm(stereo, frames, rate);
                }
            }
        });
    }
    return ok;
}

void BroadcastEngine::setRecordingsDirectory(const std::string& dir) {
    if (dir.empty()) return;
    m_output.setOutputDirectory(dir);
    std::lock_guard<std::mutex> lock(m_replayBufMutex);
    for (const auto& [_, buf] : m_sceneReplayBuffers) {
        if (buf && buf->pipeline) {
            buf->pipeline->setOutputDirectory(dir);
        }
    }
}

std::string BroadcastEngine::recordingsDirectory() const {
    return m_output.outputDirectory();
}

EngineStats BroadcastEngine::stats() const {
    EngineStats s = m_compositor.stats();
    const OutputTelemetry t = m_output.telemetry();
    s.activeVideoEncoder = t.activeVideoEncoder;
    s.outputBitrateKbps = t.bitrateKbps;
    s.repeatedProgramFrames = t.repeatedProgramFrames;
    s.encodedVideoFrames = t.encodedVideoFrames;
    s.totalStreamBytesSent = t.totalStreamBytesSent;
    s.framesDropped += t.droppedVideoFrames;
    s.recording = t.recordingActive;
    s.streaming = t.streamingActive;
    s.replayBufferActive = t.replayBufferActive;
    s.replayBufferedSeconds = t.replayBufferedSeconds;
    s.activeRtmpConnected = t.rtmpConnectedCount;
    s.activeRtmpTotal = t.rtmpTotalCount;
    s.lastRecordingPath = t.lastRecordingPath;
    s.lastReplayPath = t.lastReplayPath;
    return s;
}

} // namespace cc
