#pragma once

#include "cc/Types.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <vector>

class PocketBaseSession : public QObject {
    Q_OBJECT
public:
    explicit PocketBaseSession(QObject* parent = nullptr);
    ~PocketBaseSession() override;

    QString baseUrl() const { return m_baseUrl; }
    bool isAuthenticated() const { return !m_token.isEmpty(); }
    QString userId() const { return m_userId; }
    QString userEmail() const { return m_userEmail; }
    QString userName() const { return m_userName; }
    QString rawAuthJson() const { return m_rawAuthJson; }
    QString accountKey() const;

    void loadSavedSession();
    void signOut();

    // PocketBase Google OAuth2 via built-in SSE realtime handshake (opens default browser)
    void startGoogleOAuth();

    // Standard email/password fallback against https://cricketcore.pro
    void signInWithPassword(const QString& identity, const QString& password);

    // Fetch active/recent matches and subscribe to live scoring updates
    void fetchRecentMatches();
    void subscribeToMatch(const QString& matchId);
    void patchMatchBroadcast(const QString& matchId, const QJsonObject& broadcastPatch);
    void patchMatchRecord(const QString& matchId, const QJsonObject& patch,
                          std::function<void(bool, const QString&)> cb = nullptr);
    void claimScoringSession(const QString& matchId, const QString& sessionId,
                             const QString& expectedSession,
                             std::function<void(bool, const QString&)> cb = nullptr);
    void saveMatchScore(const QString& matchId, const QString& sessionId,
                        const QString& expectedSession, const QString& baseScoreToken,
                        const QJsonObject& values,
                        std::function<void(bool, const QString&, const QJsonObject&)> cb = nullptr);
    void createMatchRecord(const QJsonObject& payload,
                           std::function<void(bool, const QString&, const QJsonObject&)> cb = nullptr);
    void createTeamRecord(const QJsonObject& payload,
                          std::function<void(bool, const QString&, const QJsonObject&)> cb = nullptr);
    void patchTeamRecord(const QString& teamId, const QJsonObject& patch,
                         std::function<void(bool, const QString&)> cb = nullptr);
    void createPlayerRecord(const QString& teamId, const QString& playerName,
                            std::function<void(bool, const QString&, const QJsonObject&)> cb = nullptr);
    void fetchMatchChat(const QString& matchId,
                        std::function<void(bool, const QJsonArray&)> cb);
    void postMatchChat(const QString& matchId, const QString& text,
                       std::function<void(bool, const QString&)> cb = nullptr);
    QString subscribedMatchId() const { return m_subscribedMatchId; }

signals:
    void authStateChanged(bool authenticated, const QString& displayName, const QString& email);
    void authStatusMessage(const QString& message);
    void authError(const QString& errorMessage);
    void matchesLoaded(const std::vector<cc::MatchSummary>& matches);
    void fullMatchRecordUpdated(const QString& matchId, const QJsonObject& fullRecord);
    void liveMatchUpdated(const QString& matchId, const QString& teamA, const QString& teamB,
                          const QString& scoreText, const QString& subLine, const QString& detailLine,
                          const QString& autoEvent, const QString& scoreBarStyle,
                          const QString& currentView, const QString& lowerThirdTitle,
                          const QString& lowerThirdSub);
    void activePlayersUpdated(const QString& strikerName, const QString& nonStrikerName,
                              const QString& bowlerName, const QStringList& allPlayerNames);
    void connectionStateChanged(bool online);

private:
    void saveSessionProtected();
    void clearSavedSession();
    void applyAuthPayload(const QByteArray& jsonBytes);
    void handleSseChunk(QNetworkReply* reply, bool isOAuthFlow);
    void subscribeRealtimeTopic(const QString& clientId, const QString& topic);
    void fetchMatchSnapshot(const QString& matchId);
    void fetchPlayersForMatchTeams(const QString& teamAId, const QString& teamBId,
                                   const QStringList& extraPlayerIds);
    void processMatchRecord(const QJsonObject& rec);

    QNetworkAccessManager m_nam;
    QString m_baseUrl = "https://cricketcore.pro";
    QString m_token;
    QString m_userId;
    QString m_userEmail;
    QString m_userName;
    QString m_rawAuthJson;

    // Active OAuth2 SSE transaction
    QNetworkReply* m_oauthSseReply = nullptr;
    QString m_oauthProviderName = "google";
    QString m_oauthCodeVerifier;
    QString m_oauthAuthUrl;
    QString m_oauthRedirectUrl;
    QByteArray m_oauthSseBuffer;

    // Active match SSE stream + resilient 2.5s poll fallback
    QNetworkReply* m_matchSseReply = nullptr;
    QTimer m_matchPollTimer;
    QString m_subscribedMatchId;
    QJsonObject m_lastBroadcastObj;
    QString m_cachedTeamA;
    QString m_cachedTeamB;
    QString m_cachedTeamAId;
    QString m_cachedTeamBId;
    QString m_hydratedTeamsKey;
    QJsonArray m_cachedTeamAPlayers;
    QJsonArray m_cachedTeamBPlayers;
    QJsonObject m_lastMatchRecord;
    QMap<QString, QString> m_cachedPlayerNames;
    QByteArray m_matchSseBuffer;
    int m_lastRuns = -1;
    int m_lastWickets = -1;
    qint64 m_lastEventUntil = 0;
};
