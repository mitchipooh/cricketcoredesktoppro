#pragma once

#include "OverlayRenderer.h"
#include "cc/Types.h"

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <string>
#include <vector>

struct PersistedSource {
    std::string id;
    std::string name;
    QString type; // "color_bars", "solid_color", "camera", "screen", "media", "network", "slideshow", "browser"

    // Color bars / browser / camera dimensions & fps
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t fps = 30;

    // Solid color RGBA
    uint8_t r = 15;
    uint8_t g = 23;
    uint8_t b = 42;
    uint8_t a = 255;

    // Camera symbolic link, media file path, network URL, or browser URL
    QString uri;
    bool loop = true;
    float playbackSpeed = 1.0f;
    int audioGainPercent = 100;
    bool audioMuted = false;

    // Slideshow
    QStringList slidePaths;
    int slideIntervalSec = 5;
    bool randomOrder = false;
};

struct StudioProfile {
    OverlayTheme overlayTheme = OverlayTheme::CricketCore;
    int outputProfileIndex = 2; // Legacy fallback
    uint32_t outputWidth = 1280;
    uint32_t outputHeight = 720;
    int outputFps = 30;
    int browserCaptureFps = 60;
    int videoBitrateKbps = 4500;
    int replayDurationSeconds = 20;
    bool streamDelayEnabled = true;
    int streamDelaySeconds = 5;
    int audioGainPercent = 100;
    bool audioMuted = false;
    int audioDelayMs = 0;
    bool audioWindHpf = true;
    bool audioNoiseGate = false;
    bool audioLimiter = true;
    QString audioDeviceId;
    bool audioMonitorEnabled = false;
    QString audioMonitorDeviceId;
    bool desktopAudioEnabled = true;
    int desktopAudioGainPercent = 80;
    bool desktopAudioMuted = false;
    bool lightMode = false;
    bool studioMode = true;
    std::vector<cc::StreamDestination> destinations;
    QMap<QString, QString> hotkeys;
    QByteArray windowGeometry;
    QByteArray windowState;
    int layoutVersion = 0;

    // Persistent Scenes & Sources
    std::vector<PersistedSource> sources;
    std::vector<cc::Scene> scenes;
    std::string previewSceneId;
    std::string programSceneId;
    int sourceCounter = 1;
    QMap<QString, bool> switcherSourceOverrides;

    // Persistent Custom Hero Card / Ticker / Image
    QString commName;
    QString commRole;
    QString commImage;
    QString customMessage;
    QString customImageUrl;

    // Persistent Social Side Panels (OBS-style Live Dashboard & Chat)
    QString socialLeftPlatform = "YouTube Studio";
    QString socialLeftUrl = "https://studio.youtube.com";
    double socialLeftZoom = 0.75;
    QString socialRightPlatform = "YouTube Live Chat";
    QString socialRightUrl = "https://studio.youtube.com";
    double socialRightZoom = 0.75;

    // Replay & Broadcast Automation Preferences
    bool autoSaveReplay = true;
    bool autoPlayReplay = false;
    int replaySpeedIndex = 1; // 0=0.25x, 1=0.5x, 2=0.75x, 3=1.0x
    QString automationMode = "manual"; // "manual" | "auto" | "auto_cards"
    QString recordingsDirectory;
    int transitionTypeIndex = 0; // 0=Fade, 1=SlideLeft, 2=SlideRight, 3=ZoomIn, 4=DipToBlack
    int transitionDurationMs = 400;
    bool switcherLiveMode = false; // false = Snaps (default, near-zero CPU), true = Live low-res
    double switcherSnapIntervalSec = 1.0;

    // Stinger Sound Effects (SFX) preferences
    bool stingerSfxEnabled = true;
    int stingerSfxVolumePct = 75;
    int sfxReplay = 1; // Whoosh
    int sfxLive = 3;   // BroadcastChime
    int sfxReview = 4; // DrumHit
    int sfxFormat = 5; // LaserZip
    int sfxEvent = 2;  // Thunder

    // Persistent Audio Mixer Mute states (survive restarts)
    bool micMuted = false;
    bool phoneAudioMuted = false;
    bool hasCompletedTour = false;
};

struct ProfileEntry {
    QString id;
    QString name;
};

struct AccountProfileIndex {
    QString activeProfileId = "default";
    std::vector<ProfileEntry> profiles;
};

class StudioConfigStore {
public:
    static QMap<QString, QString> defaultHotkeys();
    static AccountProfileIndex loadIndex(const QString& accountKey);
    static void saveIndex(const QString& accountKey, const AccountProfileIndex& index);
    static QString makeProfileId(const QString& name, const std::vector<ProfileEntry>& existing);
    static StudioProfile load(const QString& accountKey, const QString& profileId);
    static void save(const QString& accountKey, const QString& profileId, const StudioProfile& profile);
    static bool removeProfile(const QString& accountKey, const QString& profileId);
    static bool exportPortableJson(const StudioProfile& profile, const QString& filePath);
    static bool importPortableJson(const QString& filePath, StudioProfile& outProfile);
};
