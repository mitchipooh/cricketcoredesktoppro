#pragma once

#include "PocketBaseSession.h"
#include "cc/CricketEngine.h"

#include <QJsonObject>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;
class QTabWidget;
class DigitalScoreboardWindow;
class MatchAnalysisWidget;
class PitchMapCanvas;
class TrackerPopoutWindow;
class WagonWheelCanvas;

class ScoringConsoleWidget : public QWidget {
    Q_OBJECT
public:
    explicit ScoringConsoleWidget(PocketBaseSession* pb, QWidget* parent = nullptr);

    void setMatchesList(const std::vector<cc::MatchSummary>& matches);
    void loadPocketBaseMatchRecord(const QString& matchId, const QJsonObject& rec);
    void selectMatchById(const QString& matchId);
    const cc::cricket::CricketEngine& engine() const { return m_engine; }

signals:
    void matchSelected(const QString& matchId);
    void localScoreUpdated(const QString& matchId, const QString& teamA, const QString& teamB,
                           const QString& scoreText, const QString& subLine, const QString& detailLine,
                           const QString& autoEvent, const QString& strikerName,
                           const QString& nonStrikerName, const QString& bowlerName,
                           const QStringList& allPlayers);
    void statusNotification(const QString& message);

private:
    void setupUi();
    void refreshAllViews();
    void refreshCreaseControls();
    void refreshScorecardTable();
    void refreshBallByBallLog();
    void refreshPlayersTab();
    void handleRunClick(int runs);
    void openWicketDialog();
    void openNewMatchDialog();
    void openSecondInningsDialog(const QString& forcedBattingTeamId = {});
    void openEndInningsDialog();
    void openRulesDialog();
    void openDelayTrackerDialog();
    void openManualScoreDialog();
    void openSuperOverDialog();
    void openAddPlayerDialog();
    void openAbandonDialog();
    void openDlsDialog();
    void openScorerHandoverDialog();
    void refreshMatchChat();
    void openEditBallDialog(int inningsIdx, int overIdx, const QString& ballId);
    void openEditOverDialog(int inningsIdx, int overIdx);
    void commitBall(const cc::cricket::BallInput& input);
    void persistAndSync(const QString& autoEvent = {});
    void saveLocalBackup() const;
    bool tryLoadLocalBackup(const QString& matchId);

    static cc::cricket::MatchState parseMatchFromJson(const QJsonObject& rec);
    static QJsonObject serializeMatchPatch(const cc::cricket::MatchState& st);
    static QJsonObject serializeFullMatch(const cc::cricket::MatchState& st);

    PocketBaseSession* m_pb = nullptr;
    cc::cricket::CricketEngine m_engine;
    bool m_isLocalOnly = false;
    bool m_updatingCombos = false;
    bool m_hasPendingLocalWrite = false;
    qint64 m_lastLocalWriteMs = 0;
    int m_viewInningsIndex = 0;
    QString m_desktopSessionId;

    // Active extra modifier & delivery placement
    cc::cricket::BallType m_activeExtra = cc::cricket::BallType::Normal;
    cc::cricket::Point2D m_pendingShotPoint;
    cc::cricket::Point2D m_pendingPitchPoint;

    // Top bar
    QComboBox* m_matchCombo = nullptr;
    QPushButton* m_refreshBtn = nullptr;
    QPushButton* m_newMatchBtn = nullptr;
    QPushButton* m_shareBtn = nullptr;
    QPushButton* m_scorerLockBtn = nullptr;
    QLabel* m_syncStatusLbl = nullptr;

    // Hero scoreboard
    QLabel* m_matchTitleLbl = nullptr;
    QLabel* m_scoreBigLbl = nullptr;
    QLabel* m_oversBigLbl = nullptr;
    QLabel* m_ratesLbl = nullptr;
    QLabel* m_freeHitBadge = nullptr;
    QLabel* m_playStatusBadge = nullptr;
    QLabel* m_resultBadge = nullptr;
    QLabel* m_inningsTimerLbl = nullptr;
    QPushButton* m_freeHitToggleBtn = nullptr;
    QPushButton* m_delayBtn = nullptr;
    QWidget* m_overBallsStrip = nullptr;
    QTimer m_inningsClockTimer;
    int m_inningsElapsedSec = 0;

    // Crease cards
    QComboBox* m_strikerCombo = nullptr;
    QLabel* m_strikerStatLbl = nullptr;
    QComboBox* m_nonStrikerCombo = nullptr;
    QLabel* m_nonStrikerStatLbl = nullptr;
    QComboBox* m_bowlerCombo = nullptr;
    QLabel* m_bowlerStatLbl = nullptr;
    QLabel* m_newBowlerHintLbl = nullptr;

    // Extra modifier toggle buttons
    QPushButton* m_wideBtn = nullptr;
    QPushButton* m_noBallBtn = nullptr;
    QPushButton* m_byeBtn = nullptr;
    QPushButton* m_legByeBtn = nullptr;
    QWidget* m_oneClickBar = nullptr;
    QPushButton* m_oneClickToggleBtn = nullptr;

    // Right analytics tabs
    QTabWidget* m_rightTabs = nullptr;
    QComboBox* m_scorecardInningsCombo = nullptr;
    QTableWidget* m_battingTable = nullptr;
    QLabel* m_extrasSummaryLbl = nullptr;
    QTableWidget* m_bowlingTable = nullptr;
    QListWidget* m_ballLogList = nullptr;
    PitchMapCanvas* m_pitchCanvas = nullptr;
    WagonWheelCanvas* m_wagonCanvas = nullptr;
    QComboBox* m_shotTypeCombo = nullptr;
    QComboBox* m_footworkCombo = nullptr;
    QLabel* m_shotHintLbl = nullptr;
    MatchAnalysisWidget* m_analysisWidget = nullptr;
    QListWidget* m_teamAPlayersList = nullptr;
    QListWidget* m_teamBPlayersList = nullptr;
    QLabel* m_teamAPlayersHdr = nullptr;
    QLabel* m_teamBPlayersHdr = nullptr;
    QListWidget* m_chatList = nullptr;
    QLineEdit* m_chatInput = nullptr;

    // Detachable live popout windows (lazy-created, top-level)
    DigitalScoreboardWindow* m_scoreboardPopout = nullptr;
    MatchAnalysisWidget* m_analysisPopout = nullptr;
    TrackerPopoutWindow* m_trackerPopout = nullptr;
};
