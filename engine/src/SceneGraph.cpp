#include "cc/SceneGraph.h"

#include <algorithm>

namespace cc {

SceneGraph::SceneGraph() = default;

std::vector<Scene> SceneGraph::scenes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_scenes;
}

std::string SceneGraph::previewSceneId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_previewSceneId;
}

std::string SceneGraph::programSceneId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_programSceneId;
}

std::string SceneGraph::addScene(const std::string& name) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Scene scene;
    scene.id = "scene_" + std::to_string(m_nextId++);
    scene.name = name;
    m_scenes.push_back(scene);
    if (m_previewSceneId.empty()) m_previewSceneId = scene.id;
    if (m_programSceneId.empty()) m_programSceneId = scene.id;
    return scene.id;
}

std::string SceneGraph::ensureSceneAtIndex(const std::string& name, size_t targetIndex) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.name == name) return s.id;
    }
    Scene scene;
    scene.id = "scene_" + std::to_string(m_nextId++);
    scene.name = name;
    const size_t pos = std::min(targetIndex, m_scenes.size());
    m_scenes.insert(m_scenes.begin() + static_cast<std::ptrdiff_t>(pos), scene);
    if (m_previewSceneId.empty()) m_previewSceneId = scene.id;
    if (m_programSceneId.empty()) m_programSceneId = scene.id;
    return scene.id;
}

bool SceneGraph::renameScene(const std::string& sceneId, const std::string& newName) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            s.name = newName;
            return true;
        }
    }
    return false;
}

bool SceneGraph::setSceneReplayCapture(const std::string& sceneId, bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            s.replayCapture = enabled;
            return true;
        }
    }
    return false;
}

bool SceneGraph::removeScene(const std::string& sceneId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_scenes.size() <= 1) return false;
    auto it = std::remove_if(m_scenes.begin(), m_scenes.end(),
                             [&](const Scene& s) { return s.id == sceneId; });
    if (it == m_scenes.end()) return false;
    m_scenes.erase(it, m_scenes.end());
    if (m_previewSceneId == sceneId) m_previewSceneId = m_scenes.front().id;
    if (m_programSceneId == sceneId) m_programSceneId = m_scenes.front().id;
    return true;
}

bool SceneGraph::setPreviewScene(const std::string& sceneId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.id == sceneId) {
            m_previewSceneId = sceneId;
            return true;
        }
    }
    return false;
}

bool SceneGraph::setProgramScene(const std::string& sceneId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.id == sceneId) {
            m_programSceneId = sceneId;
            if (m_studioMode) m_programSnapshot = s;
            return true;
        }
    }
    return false;
}

void SceneGraph::replaceAll(std::vector<Scene> scenes, const std::string& previewSceneId, const std::string& programSceneId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (scenes.empty()) return;

    auto bumpNextId = [this](const std::string& id) {
        const auto pos = id.rfind('_');
        if (pos == std::string::npos || pos + 1 >= id.size()) return;
        try {
            const uint64_t num = std::stoull(id.substr(pos + 1));
            if (num >= m_nextId) m_nextId = num + 1;
        } catch (...) {
        }
    };

    for (auto& s : scenes) {
        if (s.id.empty()) {
            s.id = "scene_" + std::to_string(m_nextId++);
        } else {
            bumpNextId(s.id);
        }
        for (auto& item : s.items) {
            if (item.id.empty()) {
                item.id = "item_" + std::to_string(m_nextId++);
            } else {
                bumpNextId(item.id);
            }
        }
    }

    m_scenes = std::move(scenes);

    auto exists = [&](const std::string& id) {
        return std::any_of(m_scenes.begin(), m_scenes.end(), [&](const Scene& s) { return s.id == id; });
    };

    m_programSceneId = exists(programSceneId) ? programSceneId : m_scenes.front().id;
    if (exists(previewSceneId)) {
        m_previewSceneId = previewSceneId;
    } else if (m_scenes.size() > 1 && m_scenes[1].id != m_programSceneId) {
        m_previewSceneId = m_scenes[1].id;
    } else {
        m_previewSceneId = m_scenes.front().id;
    }

    m_transitioning = false;
    m_transitionElapsedMs = 0.0;
    m_transitionFromSceneId.clear();
    m_transitionFromSnapshot.reset();
    m_programSnapshot.reset();
    if (m_studioMode) {
        for (const auto& s : m_scenes) {
            if (s.id == m_programSceneId) {
                m_programSnapshot = s;
                break;
            }
        }
    }
}

std::string SceneGraph::addItemToScene(const std::string& sceneId, const SceneItem& item) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            SceneItem copy = item;
            if (copy.id.empty()) {
                copy.id = "item_" + std::to_string(m_nextId++);
            }
            s.items.push_back(copy);
            return copy.id;
        }
    }
    return {};
}

bool SceneGraph::setItemVisibility(const std::string& sceneId, const std::string& itemId, bool visible) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (auto& item : s.items) {
                if (item.id == itemId) {
                    item.visible = visible;
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::updateItemTransform(const std::string& sceneId, const std::string& itemId,
                                     float x, float y, float width, float height, float opacity) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (auto& item : s.items) {
                if (item.id == itemId) {
                    item.x = std::clamp(x, -3.0f, 3.0f);
                    item.y = std::clamp(y, -3.0f, 3.0f);
                    item.width = std::clamp(width, 0.05f, 4.0f);
                    item.height = std::clamp(height, 0.05f, 4.0f);
                    item.opacity = std::clamp(opacity, 0.0f, 1.0f);
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::updateItemCrop(const std::string& sceneId, const std::string& itemId,
                                float cropLeft, float cropTop, float cropRight, float cropBottom) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (auto& item : s.items) {
                if (item.id == itemId) {
                    const float cl = std::clamp(cropLeft, 0.0f, 0.92f);
                    const float cr = std::clamp(cropRight, 0.0f, 0.92f - cl);
                    const float ct = std::clamp(cropTop, 0.0f, 0.92f);
                    const float cb = std::clamp(cropBottom, 0.0f, 0.92f - ct);
                    item.cropLeft = cl;
                    item.cropTop = ct;
                    item.cropRight = cr;
                    item.cropBottom = cb;
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::updateItemSource(const std::string& sceneId, const std::string& itemId,
                                  const std::string& newSourceId, const std::string& newName) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (auto& item : s.items) {
                if (item.id == itemId) {
                    item.sourceId = newSourceId;
                    if (!newName.empty()) item.name = newName;
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::updateItemPlayback(const std::string& sceneId, const std::string& itemId,
                                    bool restartOnActivate, bool startAfterPrevious, bool randomOrder) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (auto& item : s.items) {
                if (item.id == itemId) {
                    item.restartOnActivate = restartOnActivate;
                    item.startAfterPrevious = startAfterPrevious;
                    item.randomOrder = randomOrder;
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::moveItemOrder(const std::string& sceneId, const std::string& itemId, int delta) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (size_t i = 0; i < s.items.size(); ++i) {
                if (s.items[i].id == itemId) {
                    const int target = static_cast<int>(i) + delta;
                    if (target < 0 || target >= static_cast<int>(s.items.size())) return false;
                    std::swap(s.items[i], s.items[static_cast<size_t>(target)]);
                    return true;
                }
            }
        }
    }
    return false;
}

bool SceneGraph::clearSceneItems(const std::string& sceneId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            s.items.clear();
            return true;
        }
    }
    return false;
}

bool SceneGraph::removeItemFromScene(const std::string& sceneId, const std::string& itemId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_scenes) {
        if (s.id == sceneId) {
            auto it = std::remove_if(s.items.begin(), s.items.end(),
                                     [&](const SceneItem& i) { return i.id == itemId; });
            if (it != s.items.end()) {
                s.items.erase(it, s.items.end());
                return true;
            }
        }
    }
    return false;
}

std::optional<Scene> SceneGraph::getSceneCopy(const std::string& sceneId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.id == sceneId) return s;
    }
    return std::nullopt;
}

std::optional<Scene> SceneGraph::getProgramSceneCopy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_studioMode && m_programSnapshot.has_value()) {
        return m_programSnapshot;
    }
    for (const auto& s : m_scenes) {
        if (s.id == m_programSceneId) return s;
    }
    return std::nullopt;
}

std::optional<Scene> SceneGraph::getTransitionFromSceneCopy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_transitionFromSnapshot.has_value()) {
        return m_transitionFromSnapshot;
    }
    for (const auto& s : m_scenes) {
        if (s.id == m_transitionFromSceneId) return s;
    }
    return std::nullopt;
}

void SceneGraph::setStudioMode(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_studioMode = enabled;
    if (enabled) {
        // Freeze current Program scene into an isolated snapshot so Preview edits never leak Live
        m_programSnapshot.reset();
        for (const auto& s : m_scenes) {
            if (s.id == m_programSceneId) {
                m_programSnapshot = s;
                break;
            }
        }
    } else {
        m_programSnapshot.reset();
        m_transitionFromSnapshot.reset();
    }
}

bool SceneGraph::isStudioMode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_studioMode;
}

std::optional<SceneItem> SceneGraph::getItemCopy(const std::string& sceneId, const std::string& itemId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.id == sceneId) {
            for (const auto& item : s.items) {
                if (item.id == itemId) return item;
            }
        }
    }
    return std::nullopt;
}

std::string SceneGraph::hitTestItem(const std::string& sceneId, float nx, float ny) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& s : m_scenes) {
        if (s.id == sceneId) {
            // Iterate top-most layer first
            for (auto it = s.items.rbegin(); it != s.items.rend(); ++it) {
                if (!it->visible) continue;
                if (nx >= it->x && nx <= it->x + it->width &&
                    ny >= it->y && ny <= it->y + it->height) {
                    return it->id;
                }
            }
        }
    }
    return {};
}

void SceneGraph::triggerTransition(TransitionType type, double durationMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_previewSceneId.empty()) return;

    const std::string oldProgram = m_programSceneId;
    const std::string newProgram = m_previewSceneId;

    auto findSceneLocked = [&](const std::string& id) -> std::optional<Scene> {
        for (const auto& s : m_scenes) {
            if (s.id == id) return s;
        }
        return std::nullopt;
    };

    std::optional<Scene> oldSnap = (m_studioMode && m_programSnapshot.has_value())
        ? m_programSnapshot
        : findSceneLocked(oldProgram);
    std::optional<Scene> newSnap = findSceneLocked(newProgram);

    if (!m_studioMode && newProgram == oldProgram) {
        m_transitioning = false;
        m_transitionElapsedMs = 0.0;
        m_transitionFromSceneId.clear();
        m_transitionFromSnapshot.reset();
        return;
    }

    m_programSceneId = newProgram;
    if (m_studioMode) {
        // Install fresh isolated snapshot of Preview into Live Program; swap old Program into Preview if different
        m_programSnapshot = newSnap;
        if (!oldProgram.empty() && oldProgram != newProgram) {
            m_previewSceneId = oldProgram;
        }
    } else {
        m_programSnapshot.reset();
        m_previewSceneId = newProgram;
    }

    if (type == TransitionType::Cut || durationMs <= 1.0) {
        m_transitioning = false;
        m_transitionElapsedMs = 0.0;
        m_transitionFromSceneId.clear();
        m_transitionFromSnapshot.reset();
        return;
    }

    m_transitionFromSceneId = oldProgram;
    m_transitionFromSnapshot = oldSnap;
    m_transitionType = type;
    m_transitionDurationMs = durationMs;
    m_transitionElapsedMs = 0.0;
    m_transitioning = true;
}

bool SceneGraph::isTransitioning() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_transitioning;
}

TransitionType SceneGraph::transitionType() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_transitionType;
}

double SceneGraph::transitionProgress() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transitioning || m_transitionDurationMs <= 0.0) return 1.0;
    return std::clamp(m_transitionElapsedMs / m_transitionDurationMs, 0.0, 1.0);
}

std::string SceneGraph::transitionFromSceneId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_transitionFromSceneId;
}

void SceneGraph::updateTransition(double deltaMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transitioning) return;
    m_transitionElapsedMs += deltaMs;
    if (m_transitionElapsedMs >= m_transitionDurationMs) {
        m_transitioning = false;
        m_transitionElapsedMs = m_transitionDurationMs;
        m_transitionFromSceneId.clear();
    }
}

} // namespace cc
