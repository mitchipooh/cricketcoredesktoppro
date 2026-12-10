#pragma once

#include "cc/Types.h"

#include <QImage>
#include <QString>

enum class OverlayTheme {
    CricketCore = 0,  // "Cricket Core"
    WorldCupT20 = 1,  // "World Cup T20"
    Sleek = 2,        // "Sleek"
    Glass = 3,        // "Glass"
    Compact = 4,      // "Compact"
    PrismPro = 5,     // "Prism Pro"
    Hd720p = 6,       // "HD 720p"
    Floating = 7      // "Floating"
};

enum class SplashType {
    None = 0,
    ReplayIn = 1,
    ReplayOut = 2,
    BackToLive = 3,
    ReviewDRS = 4,
    ThemeStinger = 5,
    FormatT10 = 6,
    FormatT20 = 7,
    FormatODI = 8,
    FormatTest = 9
};

class OverlayRenderer {
public:
    OverlayRenderer(int width = 1280, int height = 720);

    void setTheme(OverlayTheme theme);
    void setScoreBarStyleByName(const QString& styleName);
    OverlayTheme theme() const { return m_theme; }

    void setScoreBarVisible(bool visible);
    bool isScoreBarVisible() const { return m_scoreBarVisible; }

    void setMatchHeader(const QString& teamA, const QString& teamB,
                        const QString& scoreLine, const QString& subLine,
                        const QString& detailLine = {});
    void setLowerThird(const QString& title, const QString& subtitle);
    void clearLowerThird();
    void triggerEventBanner(const QString& bannerText, const QString& accentHex);
    void clearEventBanner();
    void setOfflineIndicator(bool offline);

    // Animated top-level stinger / event overlay state (rendered independently above scorebar & web overlay)
    void startAnimatedEvent(const QString& eventCode, const QString& title, const QString& subtitle = {});
    void setEventProgress(float progress01); // 0..1
    void clearAnimatedEvent();
    bool hasAnimatedEvent() const { return m_eventAnimActive; }

    void startSplashStinger(SplashType type, const QString& title = {}, const QString& subtitle = {});
    void setSplashProgress(float progress01); // 0..1
    void clearSplashStinger();
    bool hasSplashStinger() const { return m_splashType != SplashType::None; }

    void setReplayBug(bool active, const QString& label = {});
    bool isReplayBugActive() const { return m_replayBugActive; }

    bool hasActiveStingerLayer() const {
        return m_eventAnimActive || m_splashType != SplashType::None || m_replayBugActive;
    }

    // Renders transparent BGRA8 broadcast scorebar overlay into cc::VideoFrame (called only when dirty)
    cc::VideoFrame renderFrame() const;

    // Renders transparent BGRA8 top-level animated stinger / event / replay-bug frame
    cc::VideoFrame renderStingerFrame() const;

private:
    int m_width;
    int m_height;
    OverlayTheme m_theme = OverlayTheme::CricketCore;
    bool m_scoreBarVisible = false;
    QString m_teamA = "CRICKETCORE XI";
    QString m_teamB = "OPPONENT XI";
    QString m_scoreLine = "0/0 (0.0 ov)";
    QString m_subLine = "LIVE • CRICKET CORE DESKTOP PRO";
    QString m_detailLine = "CRR 0.00  •  READY FOR LIVE SCORING";
    QString m_lowerThirdTitle;
    QString m_lowerThirdSub;
    QString m_eventBanner;
    QString m_eventAccent = "#10B981";
    bool m_offline = false;

    // Animated Event Overlay state (SIX / FOUR / WICKET)
    bool m_eventAnimActive = false;
    QString m_eventCode;
    QString m_eventTitle;
    QString m_eventSub;
    float m_eventProgress = 0.0f;

    // Full-Screen Broadcast Splash Stinger state (Replay In / Out / Live / Review / Stinger)
    SplashType m_splashType = SplashType::None;
    QString m_splashTitle;
    QString m_splashSub;
    float m_splashProgress = 0.0f;

    // Persistent Replay Corner Bug while replay is on-air
    bool m_replayBugActive = false;
    QString m_replayBugLabel;
};
