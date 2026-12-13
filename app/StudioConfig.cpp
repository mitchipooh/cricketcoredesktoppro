#include "StudioConfig.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#include <dpapi.h>
#endif

namespace {

QString sanitizeKey(const QString& raw, const QString& fallback) {
    QString s = raw.trimmed();
    s.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
    while (s.contains("__")) s.replace("__", "_");
    s = s.trimmed();
    return s.isEmpty() ? fallback : s;
}

QString legacyConfigFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    return dir + "/studio_profile.dpapi";
}

QString accountDirPath(const QString& accountKey) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString dir = base + "/accounts/" + sanitizeKey(accountKey, "guest");
    QDir().mkpath(dir + "/profiles");
    return dir;
}

QString indexFilePath(const QString& accountKey) {
    return accountDirPath(accountKey) + "/index.json";
}

QString profileFilePath(const QString& accountKey, const QString& profileId) {
    return accountDirPath(accountKey) + "/profiles/" + sanitizeKey(profileId, "default") + ".dpapi";
}

QByteArray protectBytes(const QByteArray& plain) {
#ifdef _WIN32
    DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB outBlob{};
    if (CryptProtectData(&inBlob, L"CricketCoreDesktopProConfig", nullptr, nullptr, nullptr, 0, &outBlob)) {
        QByteArray out(reinterpret_cast<const char*>(outBlob.pbData), static_cast<int>(outBlob.cbData));
        LocalFree(outBlob.pbData);
        return out;
    }
#endif
    return plain;
}

QByteArray unprotectBytes(const QByteArray& cipher) {
#ifdef _WIN32
    DATA_BLOB inBlob{static_cast<DWORD>(cipher.size()), reinterpret_cast<BYTE*>(const_cast<char*>(cipher.data()))};
    DATA_BLOB outBlob{};
    if (CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, 0, &outBlob)) {
        QByteArray out(reinterpret_cast<const char*>(outBlob.pbData), static_cast<int>(outBlob.cbData));
        LocalFree(outBlob.pbData);
        return out;
    }
#endif
    return {};
}

} // namespace

QMap<QString, QString> StudioConfigStore::defaultHotkeys() {
    return {
        {"cut", "Ctrl+1"},
        {"fade", "Ctrl+2"},
        {"stream", "F9"},
        {"record", "F10"},
        {"save_replay", "F11"},
        {"play_replay", "F12"},
        {"event_four", "Alt+4"},
        {"event_six", "Alt+6"},
        {"event_wicket", "Alt+W"},
        {"scorebar_show", "Alt+S"},
        {"scorebar_hide", "Alt+H"},
        {"studio_mode", "Ctrl+Shift+M"},
        {"stinger_replay", "Ctrl+Shift+R"},
        {"stinger_live", "Ctrl+Shift+L"},
        {"stinger_review", "Ctrl+Shift+V"},
        {"stinger_theme", "Ctrl+Shift+T"},
        {"stinger_t10", "Alt+1"},
        {"stinger_t20", "Alt+2"},
        {"stinger_lo", "Alt+3"},
        {"stinger_test", "Alt+5"},
        {"fit_screen", "Ctrl+F"},
        {"center_screen", "Ctrl+D"},
    };
}

AccountProfileIndex StudioConfigStore::loadIndex(const QString& accountKey) {
    AccountProfileIndex idx;
    QFile f(indexFilePath(accountKey));
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        idx.activeProfileId = root.value("activeProfileId").toString("default");
        const QJsonArray arr = root.value("profiles").toArray();
        for (const auto& v : arr) {
            const QJsonObject o = v.toObject();
            ProfileEntry e;
            e.id = o.value("id").toString();
            e.name = o.value("name").toString();
            if (!e.id.isEmpty() && !e.name.isEmpty()) {
                idx.profiles.push_back(std::move(e));
            }
        }
    }

    if (idx.profiles.empty()) {
        idx.profiles.push_back(ProfileEntry{"default", "Default"});
        idx.activeProfileId = "default";

        // One-time seamless migration from legacy single-file studio_profile.dpapi
        const QString legacyPath = legacyConfigFilePath();
        const QString targetPath = profileFilePath(accountKey, "default");
        if (QFile::exists(legacyPath) && !QFile::exists(targetPath)) {
            QFile::copy(legacyPath, targetPath);
        }
        saveIndex(accountKey, idx);
    }

    const bool activeExists = std::any_of(idx.profiles.begin(), idx.profiles.end(),
                                          [&](const ProfileEntry& e) { return e.id == idx.activeProfileId; });
    if (!activeExists) {
        idx.activeProfileId = idx.profiles.front().id;
    }
    return idx;
}

void StudioConfigStore::saveIndex(const QString& accountKey, const AccountProfileIndex& index) {
    QJsonObject root;
    root["activeProfileId"] = index.activeProfileId;
    QJsonArray arr;
    for (const auto& e : index.profiles) {
        QJsonObject o;
        o["id"] = e.id;
        o["name"] = e.name;
        arr.append(o);
    }
    root["profiles"] = arr;

    QFile f(indexFilePath(accountKey));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
}

QString StudioConfigStore::makeProfileId(const QString& name, const std::vector<ProfileEntry>& existing) {
    QString base = sanitizeKey(name.toLower(), "profile");
    if (base.size() > 48) base = base.left(48);
    QString candidate = base;
    int suffix = 2;
    auto exists = [&](const QString& id) {
        return std::any_of(existing.begin(), existing.end(), [&](const ProfileEntry& e) { return e.id == id; });
    };
    while (exists(candidate)) {
        candidate = base + "_" + QString::number(suffix++);
    }
    return candidate;
}

bool StudioConfigStore::removeProfile(const QString& accountKey, const QString& profileId) {
    return QFile::remove(profileFilePath(accountKey, profileId));
}

StudioProfile StudioConfigStore::load(const QString& accountKey, const QString& profileId) {
    StudioProfile p;
    p.hotkeys = defaultHotkeys();

    QFile f(profileFilePath(accountKey, profileId));
    if (!f.open(QIODevice::ReadOnly)) return p;
    const QByteArray plain = unprotectBytes(f.readAll());
    if (plain.isEmpty()) return p;

    const QJsonObject root = QJsonDocument::fromJson(plain).object();
    p.overlayTheme = static_cast<OverlayTheme>(root.value("overlayTheme").toInt(0));
    p.outputProfileIndex = root.value("outputProfileIndex").toInt(2);
    if (root.contains("outputWidth")) {
        p.outputWidth = static_cast<uint32_t>(std::clamp(root.value("outputWidth").toInt(1280), 640, 1920));
        p.outputHeight = static_cast<uint32_t>(std::clamp(root.value("outputHeight").toInt(720), 360, 1080));
        p.outputFps = std::clamp(root.value("outputFps").toInt(30), 24, 60);
        p.videoBitrateKbps = std::clamp(root.value("videoBitrateKbps").toInt(4500), 800, 20000);
    } else {
        if (p.outputProfileIndex == 0)      { p.outputWidth = 1920; p.outputHeight = 1080; p.outputFps = 60; p.videoBitrateKbps = 6000; }
        else if (p.outputProfileIndex == 1) { p.outputWidth = 1920; p.outputHeight = 1080; p.outputFps = 30; p.videoBitrateKbps = 4500; }
        else if (p.outputProfileIndex == 2) { p.outputWidth = 1280; p.outputHeight = 720;  p.outputFps = 30; p.videoBitrateKbps = 4500; }
        else                                { p.outputWidth = 854;  p.outputHeight = 480;  p.outputFps = 30; p.videoBitrateKbps = 1500; }
    }
    p.browserCaptureFps = std::clamp(root.value("browserCaptureFps").toInt(60), 15, 60);
    p.replayDurationSeconds = root.value("replayDurationSeconds").toInt(20);
    p.streamDelayEnabled = root.value("streamDelayEnabled").toBool(true);
    p.streamDelaySeconds = std::clamp(root.value("streamDelaySeconds").toInt(5), 1, 60);
    p.audioGainPercent = root.value("audioGainPercent").toInt(100);
    p.audioMuted = root.value("audioMuted").toBool(false);
    p.audioDelayMs = root.value("audioDelayMs").toInt(0);
    p.audioWindHpf = root.value("audioWindHpf").toBool(true);
    p.audioNoiseGate = root.value("audioNoiseGate").toBool(false);
    p.audioLimiter = root.value("audioLimiter").toBool(true);
    p.audioDeviceId = root.value("audioDeviceId").toString();
    p.audioMonitorEnabled = root.value("audioMonitorEnabled").toBool(false);
    p.audioMonitorDeviceId = root.value("audioMonitorDeviceId").toString();
    p.desktopAudioEnabled = root.value("desktopAudioEnabled").toBool(true);
    p.desktopAudioGainPercent = std::clamp(root.value("desktopAudioGainPercent").toInt(80), 0, 200);
    p.desktopAudioMuted = root.value("desktopAudioMuted").toBool(false);
    p.lightMode = root.value("lightMode").toBool(false);
    p.studioMode = root.value("studioMode").toBool(true);
    p.windowGeometry = QByteArray::fromBase64(root.value("windowGeometry").toString().toLatin1());
    p.windowState = QByteArray::fromBase64(root.value("windowState").toString().toLatin1());
    p.layoutVersion = root.value("layoutVersion").toInt(0);

    const QJsonObject hkObj = root.value("hotkeys").toObject();
    for (auto it = hkObj.begin(); it != hkObj.end(); ++it) {
        p.hotkeys[it.key()] = it.value().toString();
    }

    const QJsonArray arr = root.value("destinations").toArray();
    for (const auto& v : arr) {
        const QJsonObject o = v.toObject();
        cc::StreamDestination d;
        d.id = o.value("id").toString().toStdString();
        d.name = o.value("name").toString().toStdString();
        d.rtmpUrl = o.value("rtmpUrl").toString().toStdString();
        d.streamKey = o.value("streamKey").toString().toStdString();
        d.enabled = o.value("enabled").toBool(true);
        if (!d.rtmpUrl.empty()) p.destinations.push_back(std::move(d));
    }

    p.sourceCounter = std::max(1, root.value("sourceCounter").toInt(1));
    if (root.value("switcherSourceOverrides").isObject()) {
        const QJsonObject swObj = root.value("switcherSourceOverrides").toObject();
        for (auto it = swObj.begin(); it != swObj.end(); ++it) {
            p.switcherSourceOverrides.insert(it.key(), it.value().toBool(true));
        }
    }
    p.previewSceneId = root.value("previewSceneId").toString().toStdString();
    p.programSceneId = root.value("programSceneId").toString().toStdString();

    const QJsonArray srcArr = root.value("sources").toArray();
    for (const auto& v : srcArr) {
        const QJsonObject o = v.toObject();
        PersistedSource s;
        s.id = o.value("id").toString().toStdString();
        s.name = o.value("name").toString().toStdString();
        s.type = o.value("type").toString();
        if (s.id.empty() || s.type.isEmpty()) continue;
        s.width = static_cast<uint32_t>(o.value("width").toInt(1280));
        s.height = static_cast<uint32_t>(o.value("height").toInt(720));
        s.fps = static_cast<uint32_t>(o.value("fps").toInt(30));
        s.r = static_cast<uint8_t>(std::clamp(o.value("r").toInt(15), 0, 255));
        s.g = static_cast<uint8_t>(std::clamp(o.value("g").toInt(23), 0, 255));
        s.b = static_cast<uint8_t>(std::clamp(o.value("b").toInt(42), 0, 255));
        s.a = static_cast<uint8_t>(std::clamp(o.value("a").toInt(255), 0, 255));
        s.uri = o.value("uri").toString();
        s.loop = o.value("loop").toBool(true);
        s.playbackSpeed = static_cast<float>(o.value("playbackSpeed").toDouble(1.0));
        s.audioGainPercent = std::clamp(o.value("audioGainPercent").toInt(100), 0, 200);
        s.audioMuted = o.value("audioMuted").toBool(false);
        s.slideIntervalSec = std::clamp(o.value("slideIntervalSec").toInt(5), 1, 120);
        s.randomOrder = o.value("randomOrder").toBool(false);
        const QJsonArray slideArr = o.value("slidePaths").toArray();
        for (const auto& sp : slideArr) {
            const QString path = sp.toString();
            if (!path.isEmpty()) s.slidePaths.append(path);
        }
        p.sources.push_back(std::move(s));
    }

    const QJsonArray scenesArr = root.value("scenes").toArray();
    for (const auto& v : scenesArr) {
        const QJsonObject o = v.toObject();
        cc::Scene sc;
        sc.id = o.value("id").toString().toStdString();
        sc.name = o.value("name").toString().toStdString();
        sc.replayCapture = o.value("replayCapture").toBool(false);
        if (sc.id.empty() || sc.name.empty()) continue;
        const QJsonArray itemsArr = o.value("items").toArray();
        for (const auto& iv : itemsArr) {
            const QJsonObject io = iv.toObject();
            cc::SceneItem item;
            item.id = io.value("id").toString().toStdString();
            item.sourceId = io.value("sourceId").toString().toStdString();
            item.name = io.value("name").toString().toStdString();
            if (item.sourceId.empty()) continue;
            item.x = static_cast<float>(io.value("x").toDouble(0.0));
            item.y = static_cast<float>(io.value("y").toDouble(0.0));
            item.width = std::clamp(static_cast<float>(io.value("width").toDouble(1.0)), 0.05f, 1.0f);
            item.height = std::clamp(static_cast<float>(io.value("height").toDouble(1.0)), 0.05f, 1.0f);
            item.opacity = std::clamp(static_cast<float>(io.value("opacity").toDouble(1.0)), 0.0f, 1.0f);
            item.visible = io.value("visible").toBool(true);
            item.restartOnActivate = io.value("restartOnActivate").toBool(false);
            item.startAfterPrevious = io.value("startAfterPrevious").toBool(false);
            item.randomOrder = io.value("randomOrder").toBool(false);
            sc.items.push_back(std::move(item));
        }
        p.scenes.push_back(std::move(sc));
    }

    p.commName = root.value("commName").toString();
    p.commRole = root.value("commRole").toString();
    p.commImage = root.value("commImage").toString();
    p.customMessage = root.value("customMessage").toString();
    p.customImageUrl = root.value("customImageUrl").toString();

    p.socialLeftPlatform = root.value("socialLeftPlatform").toString("YouTube Studio");
    p.socialLeftUrl = root.value("socialLeftUrl").toString("https://studio.youtube.com");
    p.socialLeftZoom = std::clamp(root.value("socialLeftZoom").toDouble(0.75), 0.35, 1.50);
    p.socialRightPlatform = root.value("socialRightPlatform").toString("YouTube Live Chat");
    p.socialRightUrl = root.value("socialRightUrl").toString("https://studio.youtube.com");
    p.socialRightZoom = std::clamp(root.value("socialRightZoom").toDouble(0.75), 0.35, 1.50);

    p.autoSaveReplay = root.value("autoSaveReplay").toBool(true);
    p.autoPlayReplay = root.value("autoPlayReplay").toBool(false);
    p.replaySpeedIndex = root.value("replaySpeedIndex").toInt(50);
    p.automationMode = root.value("automationMode").toString("manual");
    p.recordingsDirectory = root.value("recordingsDirectory").toString();
    p.transitionTypeIndex = std::clamp(root.value("transitionTypeIndex").toInt(0), 0, 4);
    p.transitionDurationMs = std::clamp(root.value("transitionDurationMs").toInt(400), 100, 1500);
    p.switcherLiveMode = root.value("switcherLiveMode").toBool(false);
    p.switcherSnapIntervalSec = std::clamp(root.value("switcherSnapIntervalSec").toDouble(1.0), 0.2, 10.0);
    p.stingerSfxEnabled = root.value("stingerSfxEnabled").toBool(true);
    p.stingerSfxVolumePct = std::clamp(root.value("stingerSfxVolumePct").toInt(75), 0, 150);
    p.sfxReplay = std::clamp(root.value("sfxReplay").toInt(1), 0, 5);
    p.sfxLive = std::clamp(root.value("sfxLive").toInt(3), 0, 5);
    p.sfxReview = std::clamp(root.value("sfxReview").toInt(4), 0, 5);
    p.sfxFormat = std::clamp(root.value("sfxFormat").toInt(5), 0, 5);
    p.sfxEvent = std::clamp(root.value("sfxEvent").toInt(2), 0, 5);
    p.micMuted = root.value("micMuted").toBool(false);
    p.desktopAudioMuted = root.value("desktopAudioMuted").toBool(false);
    p.phoneAudioMuted = root.value("phoneAudioMuted").toBool(false);
    p.hasCompletedTour = root.value("hasCompletedTour").toBool(false);

    return p;
}

void StudioConfigStore::save(const QString& accountKey, const QString& profileId, const StudioProfile& p) {
    QJsonObject root;
    root["overlayTheme"] = static_cast<int>(p.overlayTheme);
    root["outputProfileIndex"] = p.outputProfileIndex;
    root["outputWidth"] = static_cast<int>(p.outputWidth);
    root["outputHeight"] = static_cast<int>(p.outputHeight);
    root["outputFps"] = p.outputFps;
    root["browserCaptureFps"] = p.browserCaptureFps;
    root["videoBitrateKbps"] = p.videoBitrateKbps;
    root["replayDurationSeconds"] = p.replayDurationSeconds;
    root["streamDelayEnabled"] = p.streamDelayEnabled;
    root["streamDelaySeconds"] = p.streamDelaySeconds;
    root["audioGainPercent"] = p.audioGainPercent;
    root["audioMuted"] = p.audioMuted;
    root["audioDelayMs"] = p.audioDelayMs;
    root["audioWindHpf"] = p.audioWindHpf;
    root["audioNoiseGate"] = p.audioNoiseGate;
    root["audioLimiter"] = p.audioLimiter;
    root["audioDeviceId"] = p.audioDeviceId;
    root["audioMonitorEnabled"] = p.audioMonitorEnabled;
    root["audioMonitorDeviceId"] = p.audioMonitorDeviceId;
    root["desktopAudioEnabled"] = p.desktopAudioEnabled;
    root["desktopAudioGainPercent"] = p.desktopAudioGainPercent;
    root["desktopAudioMuted"] = p.desktopAudioMuted;
    root["lightMode"] = p.lightMode;
    root["studioMode"] = p.studioMode;
    root["windowGeometry"] = QString::fromLatin1(p.windowGeometry.toBase64());
    root["windowState"] = QString::fromLatin1(p.windowState.toBase64());
    root["layoutVersion"] = p.layoutVersion;

    QJsonObject hkObj;
    for (auto it = p.hotkeys.begin(); it != p.hotkeys.end(); ++it) {
        hkObj[it.key()] = it.value();
    }
    root["hotkeys"] = hkObj;

    QJsonArray arr;
    for (const auto& d : p.destinations) {
        QJsonObject o;
        o["id"] = QString::fromStdString(d.id);
        o["name"] = QString::fromStdString(d.name);
        o["rtmpUrl"] = QString::fromStdString(d.rtmpUrl);
        o["streamKey"] = QString::fromStdString(d.streamKey);
        o["enabled"] = d.enabled;
        arr.append(o);
    }
    root["destinations"] = arr;

    root["sourceCounter"] = p.sourceCounter;
    {
        QJsonObject swObj;
        for (auto it = p.switcherSourceOverrides.begin(); it != p.switcherSourceOverrides.end(); ++it) {
            swObj[it.key()] = it.value();
        }
        root["switcherSourceOverrides"] = swObj;
    }
    root["previewSceneId"] = QString::fromStdString(p.previewSceneId);
    root["programSceneId"] = QString::fromStdString(p.programSceneId);

    QJsonArray srcArr;
    for (const auto& s : p.sources) {
        QJsonObject o;
        o["id"] = QString::fromStdString(s.id);
        o["name"] = QString::fromStdString(s.name);
        o["type"] = s.type;
        o["width"] = static_cast<int>(s.width);
        o["height"] = static_cast<int>(s.height);
        o["fps"] = static_cast<int>(s.fps);
        o["r"] = static_cast<int>(s.r);
        o["g"] = static_cast<int>(s.g);
        o["b"] = static_cast<int>(s.b);
        o["a"] = static_cast<int>(s.a);
        o["uri"] = s.uri;
        o["loop"] = s.loop;
        o["playbackSpeed"] = static_cast<double>(s.playbackSpeed);
        o["audioGainPercent"] = s.audioGainPercent;
        o["audioMuted"] = s.audioMuted;
        o["slideIntervalSec"] = s.slideIntervalSec;
        o["randomOrder"] = s.randomOrder;
        if (!s.slidePaths.isEmpty()) {
            QJsonArray slideArr;
            for (const QString& sp : s.slidePaths) slideArr.append(sp);
            o["slidePaths"] = slideArr;
        }
        srcArr.append(o);
    }
    root["sources"] = srcArr;

    QJsonArray scenesArr;
    for (const auto& sc : p.scenes) {
        QJsonObject o;
        o["id"] = QString::fromStdString(sc.id);
        o["name"] = QString::fromStdString(sc.name);
        o["replayCapture"] = sc.replayCapture;
        QJsonArray itemsArr;
        for (const auto& item : sc.items) {
            QJsonObject io;
            io["id"] = QString::fromStdString(item.id);
            io["sourceId"] = QString::fromStdString(item.sourceId);
            io["name"] = QString::fromStdString(item.name);
            io["x"] = static_cast<double>(item.x);
            io["y"] = static_cast<double>(item.y);
            io["width"] = static_cast<double>(item.width);
            io["height"] = static_cast<double>(item.height);
            io["opacity"] = static_cast<double>(item.opacity);
            io["visible"] = item.visible;
            io["restartOnActivate"] = item.restartOnActivate;
            io["startAfterPrevious"] = item.startAfterPrevious;
            io["randomOrder"] = item.randomOrder;
            itemsArr.append(io);
        }
        o["items"] = itemsArr;
        scenesArr.append(o);
    }
    root["scenes"] = scenesArr;

    root["commName"] = p.commName;
    root["commRole"] = p.commRole;
    root["commImage"] = p.commImage;
    root["customMessage"] = p.customMessage;
    root["customImageUrl"] = p.customImageUrl;

    root["socialLeftPlatform"] = p.socialLeftPlatform;
    root["socialLeftUrl"] = p.socialLeftUrl;
    root["socialLeftZoom"] = p.socialLeftZoom;
    root["socialRightPlatform"] = p.socialRightPlatform;
    root["socialRightUrl"] = p.socialRightUrl;
    root["socialRightZoom"] = p.socialRightZoom;

    root["autoSaveReplay"] = p.autoSaveReplay;
    root["autoPlayReplay"] = p.autoPlayReplay;
    root["replaySpeedIndex"] = p.replaySpeedIndex;
    root["automationMode"] = p.automationMode;
    root["recordingsDirectory"] = p.recordingsDirectory;
    root["transitionTypeIndex"] = p.transitionTypeIndex;
    root["transitionDurationMs"] = p.transitionDurationMs;
    root["switcherLiveMode"] = p.switcherLiveMode;
    root["switcherSnapIntervalSec"] = p.switcherSnapIntervalSec;
    root["stingerSfxEnabled"] = p.stingerSfxEnabled;
    root["stingerSfxVolumePct"] = p.stingerSfxVolumePct;
    root["sfxReplay"] = p.sfxReplay;
    root["sfxLive"] = p.sfxLive;
    root["sfxReview"] = p.sfxReview;
    root["sfxFormat"] = p.sfxFormat;
    root["sfxEvent"] = p.sfxEvent;
    root["micMuted"] = p.micMuted;
    root["desktopAudioMuted"] = p.desktopAudioMuted;
    root["phoneAudioMuted"] = p.phoneAudioMuted;
    root["hasCompletedTour"] = p.hasCompletedTour;

    const QByteArray protectedBytes = protectBytes(QJsonDocument(root).toJson(QJsonDocument::Compact));
    QFile f(profileFilePath(accountKey, profileId));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(protectedBytes);
    }
}

bool StudioConfigStore::exportPortableJson(const StudioProfile& p, const QString& filePath) {
    // Strip stream keys so exported tournament backups are safe to copy/share between laptops
    StudioProfile sanitized = p;
    for (auto& d : sanitized.destinations) d.streamKey.clear();

    // Reuse save JSON schema by writing through a helper temp object
    QJsonObject root;
    root["overlayTheme"] = static_cast<int>(sanitized.overlayTheme);
    root["outputProfileIndex"] = sanitized.outputProfileIndex;
    root["browserCaptureFps"] = sanitized.browserCaptureFps;
    root["replayDurationSeconds"] = sanitized.replayDurationSeconds;
    root["streamDelayEnabled"] = sanitized.streamDelayEnabled;
    root["streamDelaySeconds"] = sanitized.streamDelaySeconds;
    root["audioGainPercent"] = sanitized.audioGainPercent;
    root["audioMuted"] = sanitized.audioMuted;
    root["audioDelayMs"] = sanitized.audioDelayMs;
    root["audioWindHpf"] = sanitized.audioWindHpf;
    root["audioNoiseGate"] = sanitized.audioNoiseGate;
    root["audioLimiter"] = sanitized.audioLimiter;
    root["audioDeviceId"] = sanitized.audioDeviceId;
    root["desktopAudioGainPercent"] = sanitized.desktopAudioGainPercent;
    root["desktopAudioMuted"] = sanitized.desktopAudioMuted;
    root["sourceCounter"] = sanitized.sourceCounter;
    {
        QJsonObject swObj;
        for (auto it = sanitized.switcherSourceOverrides.begin(); it != sanitized.switcherSourceOverrides.end(); ++it) {
            swObj[it.key()] = it.value();
        }
        root["switcherSourceOverrides"] = swObj;
    }
    root["previewSceneId"] = QString::fromStdString(sanitized.previewSceneId);
    root["programSceneId"] = QString::fromStdString(sanitized.programSceneId);
    root["commName"] = sanitized.commName;
    root["commRole"] = sanitized.commRole;
    root["commImage"] = sanitized.commImage;
    root["customMessage"] = sanitized.customMessage;
    root["customImageUrl"] = sanitized.customImageUrl;
    root["socialLeftPlatform"] = sanitized.socialLeftPlatform;
    root["socialLeftUrl"] = sanitized.socialLeftUrl;
    root["socialLeftZoom"] = sanitized.socialLeftZoom;
    root["socialRightPlatform"] = sanitized.socialRightPlatform;
    root["socialRightUrl"] = sanitized.socialRightUrl;
    root["socialRightZoom"] = sanitized.socialRightZoom;
    root["autoSaveReplay"] = sanitized.autoSaveReplay;
    root["autoPlayReplay"] = sanitized.autoPlayReplay;
    root["replaySpeedIndex"] = sanitized.replaySpeedIndex;
    root["automationMode"] = sanitized.automationMode;
    root["recordingsDirectory"] = sanitized.recordingsDirectory;

    QJsonObject hkObj;
    for (auto it = sanitized.hotkeys.begin(); it != sanitized.hotkeys.end(); ++it) hkObj[it.key()] = it.value();
    root["hotkeys"] = hkObj;

    QJsonArray destArr;
    for (const auto& d : sanitized.destinations) {
        QJsonObject o;
        o["id"] = QString::fromStdString(d.id);
        o["name"] = QString::fromStdString(d.name);
        o["rtmpUrl"] = QString::fromStdString(d.rtmpUrl);
        o["streamKey"] = "";
        o["enabled"] = d.enabled;
        destArr.append(o);
    }
    root["destinations"] = destArr;

    QJsonArray srcArr;
    for (const auto& s : sanitized.sources) {
        QJsonObject o;
        o["id"] = QString::fromStdString(s.id);
        o["name"] = QString::fromStdString(s.name);
        o["type"] = s.type;
        o["width"] = static_cast<int>(s.width);
        o["height"] = static_cast<int>(s.height);
        o["fps"] = static_cast<int>(s.fps);
        o["r"] = static_cast<int>(s.r);
        o["g"] = static_cast<int>(s.g);
        o["b"] = static_cast<int>(s.b);
        o["a"] = static_cast<int>(s.a);
        o["uri"] = s.uri;
        o["loop"] = s.loop;
        o["playbackSpeed"] = static_cast<double>(s.playbackSpeed);
        o["audioGainPercent"] = s.audioGainPercent;
        o["audioMuted"] = s.audioMuted;
        o["slideIntervalSec"] = s.slideIntervalSec;
        o["randomOrder"] = s.randomOrder;
        if (!s.slidePaths.isEmpty()) {
            QJsonArray sa;
            for (const QString& sp : s.slidePaths) sa.append(sp);
            o["slidePaths"] = sa;
        }
        srcArr.append(o);
    }
    root["sources"] = srcArr;

    QJsonArray scenesArr;
    for (const auto& sc : sanitized.scenes) {
        QJsonObject o;
        o["id"] = QString::fromStdString(sc.id);
        o["name"] = QString::fromStdString(sc.name);
        o["replayCapture"] = sc.replayCapture;
        QJsonArray itemsArr;
        for (const auto& item : sc.items) {
            QJsonObject io;
            io["id"] = QString::fromStdString(item.id);
            io["sourceId"] = QString::fromStdString(item.sourceId);
            io["name"] = QString::fromStdString(item.name);
            io["x"] = static_cast<double>(item.x);
            io["y"] = static_cast<double>(item.y);
            io["width"] = static_cast<double>(item.width);
            io["height"] = static_cast<double>(item.height);
            io["opacity"] = static_cast<double>(item.opacity);
            io["visible"] = item.visible;
            io["restartOnActivate"] = item.restartOnActivate;
            io["startAfterPrevious"] = item.startAfterPrevious;
            io["randomOrder"] = item.randomOrder;
            itemsArr.append(io);
        }
        o["items"] = itemsArr;
        scenesArr.append(o);
    }
    root["scenes"] = scenesArr;

    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return f.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) > 0;
}

bool StudioConfigStore::importPortableJson(const QString& filePath, StudioProfile& outProfile) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray raw = f.readAll();
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isObject()) return false;

    // Temporarily write protected copy into a scratch profile id? Simpler: parse directly!
    const QString tmpId = "__import_tmp";
    {
        QFile tf(profileFilePath("_import", tmpId));
        if (!tf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        tf.write(protectBytes(raw));
    }
    outProfile = load("_import", tmpId);
    removeProfile("_import", tmpId);
    return !outProfile.scenes.empty() || !outProfile.sources.empty() || !outProfile.hotkeys.isEmpty();
}
