#pragma once

#include "cc/Types.h"

#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace cc {

class SceneGraph {
public:
    SceneGraph();

    std::vector<Scene> scenes() const;
    std::string previewSceneId() const;
    std::string programSceneId() const;

    std::string addScene(const std::string& name);
    std::string ensureSceneAtIndex(const std::string& name, size_t targetIndex);
    bool renameScene(const std::string& sceneId, const std::string& newName);
    bool setSceneReplayCapture(const std::string& sceneId, bool enabled);
    bool removeScene(const std::string& sceneId);
    bool setPreviewScene(const std::string& sceneId);
    bool setProgramScene(const std::string& sceneId);
    void replaceAll(std::vector<Scene> scenes, const std::string& previewSceneId, const std::string& programSceneId);

    std::string addItemToScene(const std::string& sceneId, const SceneItem& item);
    bool setItemVisibility(const std::string& sceneId, const std::string& itemId, bool visible);
    bool updateItemTransform(const std::string& sceneId, const std::string& itemId,
                             float x, float y, float width, float height, float opacity = 1.0f);
    bool updateItemCrop(const std::string& sceneId, const std::string& itemId,
                        float cropLeft, float cropTop, float cropRight, float cropBottom);
    bool updateItemSource(const std::string& sceneId, const std::string& itemId,
                          const std::string& newSourceId, const std::string& newName);
    bool updateItemPlayback(const std::string& sceneId, const std::string& itemId,
                            bool restartOnActivate, bool startAfterPrevious, bool randomOrder);
    bool moveItemOrder(const std::string& sceneId, const std::string& itemId, int delta);
    bool clearSceneItems(const std::string& sceneId);
    bool removeItemFromScene(const std::string& sceneId, const std::string& itemId);

    std::optional<Scene> getSceneCopy(const std::string& sceneId) const;
    std::optional<Scene> getProgramSceneCopy() const;
    std::optional<Scene> getTransitionFromSceneCopy() const;
    std::optional<SceneItem> getItemCopy(const std::string& sceneId, const std::string& itemId) const;
    std::string hitTestItem(const std::string& sceneId, float nx, float ny) const;

    // OBS Studio Mode isolation: Program renders a frozen snapshot until CUT / TRANS
    void setStudioMode(bool enabled);
    bool isStudioMode() const;

    // Studio Mode transition (Preview -> Program)
    void triggerTransition(TransitionType type, double durationMs = 350.0);
    bool isTransitioning() const;
    TransitionType transitionType() const;
    double transitionProgress() const; // 0.0 -> 1.0
    std::string transitionFromSceneId() const;
    void updateTransition(double deltaMs);

private:
    mutable std::mutex m_mutex;
    std::vector<Scene> m_scenes;
    std::string m_previewSceneId;
    std::string m_programSceneId;
    bool m_studioMode = true;
    std::optional<Scene> m_programSnapshot;
    std::optional<Scene> m_transitionFromSnapshot;

    bool m_transitioning = false;
    TransitionType m_transitionType = TransitionType::Cut;
    double m_transitionElapsedMs = 0.0;
    double m_transitionDurationMs = 350.0;
    std::string m_transitionFromSceneId;
    uint64_t m_nextId = 1;
};

} // namespace cc
