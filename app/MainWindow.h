#pragma once

#include "MatchGraphicSource.h"
#include "OverlayRenderer.h"
#include "PocketBaseSession.h"
#include "StudioConfig.h"
#include "WebOverlayHost.h"
#include "cc/Engine.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QMap>
#include <QShortcut>
#include <QTimer>
#include <functional>
#include <memory>

class D3D11ViewportWidget;
class SocialWebDockWidget;
class VideoSwitcherWidget;
class QCheckBox;
class QComboBox;
class QDockWidget;
class QLabel;
class QListWidget;
class QMenu;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QVBoxLayout;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void closeEvent(QCloseEvent* event) override;

private:
    void shutdownAll();
    bool m_shuttingDown = false;
    void setupUi();
    void setupDocks();
    void setupConnections();
    void refreshScenesList();
    void refreshSourcesList();
    void refreshHighlightsList();
    void pushOverlayToGpu();
    void pushStingerToGpu();
    void tickStingerAnimation();
    void triggerAnimatedEvent(const QString& eventCode, const QString& title, const QString& subtitle = {});
    void playSplashTransition(SplashType type, const QString& title, const QString& subtitle,
                              std::function<void()> onPeakAction = {});
    void startReplayWithSplash(const QString& clipPath, float speed, bool isAuto, const QString& customTitle = {});
    void stopReplayWithSplash();
    void triggerBroadcastEvent(const QString& label, const QString& accentHex);
    void triggerBroadcastView(const QString& viewName, const QString& displayLabel = {});
    void triggerBroadcastGraphic(const QString& graphicType, const QString& displayLabel);
    void triggerMatchEvent(const QString& eventCode, const QString& bannerLabel, const QString& accentHex);
    void setAutomationMode(const QString& mode, bool pushToServer = true);
    QString buildReplayContextLabel(const QString& eventTag = {}) const;
    void loadClipCompilations();
    void saveClipCompilations();
    void toggleClipPlayerTag(const QString& clipPath, const QString& playerName);
    void refreshCompilationsMenu();
    void selectActiveTagPlayer(const QString& playerName);
    void addBrowserSourceToPreview(const QString& label, const QString& url);
    void openAddPhoneCameraDialog();
    void openSettingsDialog();
    void showStudioTour();
    void resetDefaultLayout();
    void openSelectedSourceProperties();
    void interactWithSelectedSource();
    void openCustomHeroDialog();
    void openCustomTickerDialog();
    void openCustomImageDialog();
    void fitSelectedToScreen();
    void centerSelectedOnScreen();
    void rebuildShortcuts();
    void applyOutputSettings(uint32_t width, uint32_t height, int fps, int bitrateKbps);
    void applyBrowserCaptureFps(int fps);
    void setStudioMode(bool enabled, bool saveProfile = true);
    void switchToSourceFromSwitcher(const QString& sourceId, bool forceLive, bool useTransition);
    void onSceneActivated(const std::string& sceneId);
    void advanceScenePlaybackChain(const std::string& sceneId, const std::string& finishedItemId);
    void playSfxForSplash(SplashType type);
    void refreshActiveSourceMixer();
    std::shared_ptr<cc::FFmpegMediaSource> activeTransportMediaSource(bool* outIsReplay = nullptr);
    void applyAppTheme(bool lightMode);
    void loadStudioProfile();
    void saveStudioProfile();
    void scheduleProfileSave();
    void ensureBeRightBackScene();
    void ensureBuiltInMatchGraphicScenes();
    void ensureInfoOverlaysScene();
    void refreshInfoOverlayDropdown();
    void updateLiveMatchGraphics(const LiveMatchGraphicData& data);
    bool isSourceVisibleInSwitcher(const std::string& sourceId, bool usedInAnyScene) const;
    void switchAccountContext(const QString& accountKey);
    void switchProfile(const QString& profileId);
    void createNewProfile(bool duplicateCurrent);
    void renameCurrentProfile();
    void deleteCurrentProfile();
    void exportCurrentProfile();
    void importProfileFromFile();
    void refreshProfilesMenu();
    QString activeProfileName() const;

    enum class DragMode { None, Move, ResizeTL, ResizeTR, ResizeBL, ResizeBR, CropL, CropR, CropT, CropB };
    DragMode m_dragMode = DragMode::None;
    std::string m_dragItemId;
    float m_dragStartNx = 0.0f;
    float m_dragStartNy = 0.0f;
    cc::SceneItem m_dragStartItem;

    cc::BroadcastEngine m_engine;
    PocketBaseSession m_pb;
    OverlayRenderer m_overlayRenderer;
    WebOverlayHost m_webOverlay;
    bool m_usingWebOverlay = false;
    QString m_activeMatchId;
    QString m_liveTeamA;
    QString m_liveScoreText;
    std::string m_lastObservedProgramSceneId;
    QMap<QString, QString> m_hotkeys;
    std::vector<QShortcut*> m_shortcuts;
    int m_outputProfileIndex = 2;
    uint32_t m_outputWidth = 1280;
    uint32_t m_outputHeight = 720;
    int m_outputFps = 30;
    int m_browserCaptureFps = 60;
    int m_videoBitrateKbps = 4500;
    int m_replayDurationSec = 20;
    bool m_streamDelayEnabled = true;
    int m_streamDelaySec = 5;
    bool m_stingerSfxEnabled = true;
    bool m_hasCompletedTour = false;
    int m_stingerSfxVolumePct = 75;
    int m_sfxReplay = 1;
    int m_sfxLive = 3;
    int m_sfxReview = 4;
    int m_sfxFormat = 5;
    int m_sfxEvent = 2;
    QPushButton* m_sfxMuteBtn = nullptr;

    D3D11ViewportWidget* m_previewView = nullptr;
    D3D11ViewportWidget* m_programView = nullptr;
    QDockWidget* m_previewDock = nullptr;
    QDockWidget* m_transitionsDock = nullptr;
    QDockWidget* m_sourcesDock = nullptr;
    QDockWidget* m_stingersDock = nullptr;
    QDockWidget* m_switcherDock = nullptr;
    VideoSwitcherWidget* m_switcherWidget = nullptr;
    QPushButton* m_studioModeBtn = nullptr;
    bool m_studioMode = true;

    QPushButton* m_authBtn = nullptr;
    QMenu* m_profilesMenu = nullptr;
    QMenu* m_viewMenu = nullptr;
    QAction* m_lightModeAct = nullptr;
    bool m_lightMode = false;
    SocialWebDockWidget* m_socialLeftWidget = nullptr;
    SocialWebDockWidget* m_socialRightWidget = nullptr;
    QDockWidget* m_socialLeftDock = nullptr;
    QDockWidget* m_socialRightDock = nullptr;
    QPushButton* m_destBtn = nullptr;
    QPushButton* m_folderBtn = nullptr;
    QPushButton* m_streamBtn = nullptr;
    QPushButton* m_recordBtn = nullptr;
    QPushButton* m_replayBtn = nullptr;
    QPushButton* m_playReplayBtn = nullptr;
    QSlider* m_replaySpeedSlider = nullptr;
    QLabel* m_replaySpeedLabel = nullptr;
    QPushButton* m_replayPrevFrameBtn = nullptr;
    QPushButton* m_replayPauseBtn = nullptr;
    QPushButton* m_replayNextFrameBtn = nullptr;
    QPushButton* m_trimToggleBtn = nullptr;
    QPushButton* m_trimCancelBtn = nullptr;
    QSlider* m_replayScrubSlider = nullptr;
    QLabel* m_replayTimeLabel = nullptr;
    bool m_replayScrubbing = false;
    double m_trimInSec = -1.0;
    QComboBox* m_transitionCombo = nullptr;
    QSpinBox* m_transitionMsSpin = nullptr;
    QWidget* m_infoOverlayBar = nullptr;
    QComboBox* m_infoOverlayCombo = nullptr;
    QCheckBox* m_autoAdCheck = nullptr;
    QComboBox* m_autoAdSceneCombo = nullptr;
    QSpinBox* m_autoAdSecSpin = nullptr;
    QPushButton* m_autoAdTriggerBtn = nullptr;
    QLabel* m_autoAdStatusLabel = nullptr;
    QTimer* m_autoAdTimer = nullptr;
    std::string m_autoAdSceneId;
    std::string m_preAdProgramSceneId;
    std::string m_lastRandomAdItemId;
    bool m_autoAdPlaying = false;
    int m_autoAdRemainingSec = 0;
    int m_lastCompletedOvers = -1;
    QString m_lastAutoAdBattingTeam;
    void triggerOverBreakAd(bool manual = false);
    void stopOverBreakAd(bool restoreScene = true);
    cc::TransitionType selectedTransitionType() const;
    double selectedTransitionDurationMs() const;
    QPushButton* m_strikerTagBtn = nullptr;
    QPushButton* m_nonStrikerTagBtn = nullptr;
    QPushButton* m_bowlerTagBtn = nullptr;
    QPushButton* m_compilationsBtn = nullptr;
    QMenu* m_compilationsMenu = nullptr;
    QString m_selectedTagPlayer;
    QString m_liveStrikerName;
    QString m_liveNonStrikerName;
    QString m_liveBowlerName;
    QStringList m_allMatchPlayers;
    QMap<QString, QStringList> m_clipPlayerTags; // clipPath -> list of player names
    float selectedReplaySpeed() const;

    QListWidget* m_scenesList = nullptr;
    QListWidget* m_sourcesList = nullptr;
    QPushButton* m_interactSrcBtn = nullptr;
    QListWidget* m_highlightsList = nullptr;
    QComboBox* m_matchCombo = nullptr;
    QComboBox* m_themeCombo = nullptr;
    QCheckBox* m_autoReplayCheck = nullptr;
    QCheckBox* m_autoPlayReplayCheck = nullptr;
    QPushButton* m_autoModeBtn = nullptr;
    QPushButton* m_autoCardsModeBtn = nullptr;
    QString m_automationMode = "manual";
    QLabel* m_activeOverlayLabel = nullptr;

    // Audio mixer controls (primary mic + desktop loopback)
    QComboBox* m_micDeviceCombo = nullptr;
    QLabel* m_audioTitle = nullptr;
    QProgressBar* m_vuMeter = nullptr;
    QSlider* m_gainSlider = nullptr;
    QPushButton* m_muteBtn = nullptr;
    QPushButton* m_monitorBtn = nullptr;
    QSpinBox* m_delaySpin = nullptr;
    QCheckBox* m_hpfCheck = nullptr;
    QCheckBox* m_gateCheck = nullptr;
    QCheckBox* m_limiterCheck = nullptr;
    QProgressBar* m_deskVuMeter = nullptr;
    QSlider* m_deskGainSlider = nullptr;
    QPushButton* m_deskMuteBtn = nullptr;
    QProgressBar* m_phoneVuMeter = nullptr;
    QSlider* m_phoneGainSlider = nullptr;
    QPushButton* m_phoneMuteBtn = nullptr;
    struct SourceMixerRow {
        std::string sourceId;
        bool onAir = false;
        QString displayName;
        QWidget* container = nullptr;
        QLabel* nameLabel = nullptr;
        QProgressBar* vuMeter = nullptr;
        QSlider* gainSlider = nullptr;
        QLabel* pctLabel = nullptr;
        QPushButton* muteBtn = nullptr;
    };
    QVBoxLayout* m_sourceMixerLayout = nullptr;
    QMap<QString, SourceMixerRow> m_sourceMixerRows;

    // Status bar telemetry
    QLabel* m_gpuLabel = nullptr;
    QLabel* m_fpsLabel = nullptr;
    QLabel* m_dataUsageLabel = nullptr;
    QLabel* m_pbStatusLabel = nullptr;
    QLabel* m_previewHdrLabel = nullptr;
    QLabel* m_programHdrLabel = nullptr;

    QTimer m_telemetryTimer;
    QTimer m_bannerClearTimer;
    QTimer m_autoPlayReplayTimer;
    QTimer m_profileSaveTimer;
    QTimer m_stingerAnimTimer;
    QElapsedTimer m_eventAnimClock;
    QElapsedTimer m_splashAnimClock;
    int m_eventAnimDurationMs = 2600;
    int m_splashAnimDurationMs = 1050;
    bool m_stingerPeakFired = false;
    std::function<void()> m_stingerPeakAction;
    bool m_loadingProfile = false;
    QString m_activeAccountKey;
    AccountProfileIndex m_profileIndex;
    QString m_commName;
    QString m_commRole;
    QString m_commImage;
    QString m_customMessage;
    QString m_customImageUrl;
    std::vector<cc::MatchSummary> m_loadedMatches;
    QMap<QString, bool> m_switcherSourceOverrides;
    int m_cameraCounter = 1;
};
