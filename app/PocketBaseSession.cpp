#include "PocketBaseSession.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QRegularExpression>

#ifdef _WIN32
#include <windows.h>
#include <dpapi.h>
#endif

namespace {

QString sessionFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    return dir + "/pb_session.dpapi";
}

QByteArray dpapiProtect(const QByteArray& plain) {
#ifdef _WIN32
    DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB outBlob{};
    if (CryptProtectData(&inBlob, L"CricketCoreDesktopPro", nullptr, nullptr, nullptr, 0, &outBlob)) {
        QByteArray out(reinterpret_cast<const char*>(outBlob.pbData), static_cast<int>(outBlob.cbData));
        LocalFree(outBlob.pbData);
        return out;
    }
#endif
    return plain;
}

QByteArray dpapiUnprotect(const QByteArray& cipher) {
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

PocketBaseSession::PocketBaseSession(QObject* parent) : QObject(parent) {
    m_matchPollTimer.setInterval(2500);
    connect(&m_matchPollTimer, &QTimer::timeout, this, [this]() {
        if (!m_subscribedMatchId.isEmpty()) {
            fetchMatchSnapshot(m_subscribedMatchId);
        }
    });
}

PocketBaseSession::~PocketBaseSession() {
    if (m_oauthSseReply) m_oauthSseReply->abort();
    if (m_matchSseReply) m_matchSseReply->abort();
}

QString PocketBaseSession::accountKey() const {
    if (!isAuthenticated()) return "guest";
    QString raw = !m_userId.isEmpty() ? m_userId : m_userEmail.toLower();
    if (raw.isEmpty()) return "guest";
    raw.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
    return raw.isEmpty() ? "guest" : raw;
}

void PocketBaseSession::loadSavedSession() {
    QFile f(sessionFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    const QByteArray plain = dpapiUnprotect(f.readAll());
    if (plain.isEmpty()) return;

    const QJsonObject obj = QJsonDocument::fromJson(plain).object();
    m_token = obj.value("token").toString();
    m_userId = obj.value("userId").toString();
    m_userEmail = obj.value("email").toString();
    m_userName = obj.value("name").toString();
    m_rawAuthJson = obj.value("rawAuthJson").toString();
    if (m_userId.isEmpty() && !m_rawAuthJson.isEmpty()) {
        const QJsonObject rawObj = QJsonDocument::fromJson(m_rawAuthJson.toUtf8()).object();
        m_userId = rawObj.value("record").toObject().value("id").toString();
    }
    if (!m_token.isEmpty()) {
        emit authStateChanged(true, m_userName.isEmpty() ? m_userEmail : m_userName, m_userEmail);
        fetchRecentMatches();
    }
}

void PocketBaseSession::saveSessionProtected() {
    QJsonObject obj;
    obj["token"] = m_token;
    obj["userId"] = m_userId;
    obj["email"] = m_userEmail;
    obj["name"] = m_userName;
    obj["rawAuthJson"] = m_rawAuthJson;
    const QByteArray protectedBytes = dpapiProtect(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    QFile f(sessionFilePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(protectedBytes);
    }
}

void PocketBaseSession::clearSavedSession() {
    QFile::remove(sessionFilePath());
}

void PocketBaseSession::signOut() {
    m_token.clear();
    m_userId.clear();
    m_userEmail.clear();
    m_userName.clear();
    m_rawAuthJson.clear();
    clearSavedSession();
    if (m_matchSseReply) {
        m_matchSseReply->abort();
        m_matchSseReply->deleteLater();
        m_matchSseReply = nullptr;
    }
    emit authStateChanged(false, {}, {});
}

void PocketBaseSession::applyAuthPayload(const QByteArray& jsonBytes) {
    const QJsonObject root = QJsonDocument::fromJson(jsonBytes).object();
    const QString token = root.value("token").toString();
    if (token.isEmpty()) {
        emit authError(root.value("message").toString("Authentication failed."));
        return;
    }
    const QJsonObject record = root.value("record").toObject();
    m_token = token;
    m_userId = record.value("id").toString();
    m_userEmail = record.value("email").toString();
    m_userName = record.value("name").toString();
    if (m_userName.isEmpty()) m_userName = record.value("username").toString();

    QJsonObject pbStore;
    pbStore["token"] = m_token;
    pbStore["record"] = record;
    pbStore["model"] = record;
    m_rawAuthJson = QString::fromUtf8(QJsonDocument(pbStore).toJson(QJsonDocument::Compact));

    saveSessionProtected();
    emit connectionStateChanged(true);
    emit authStateChanged(true, m_userName.isEmpty() ? m_userEmail : m_userName, m_userEmail);
    fetchRecentMatches();
}

void PocketBaseSession::signInWithPassword(const QString& identity, const QString& password) {
    emit authStatusMessage("Signing in to cricketcore.pro...");
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/users/auth-with-password"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QJsonObject body;
    body["identity"] = identity.trimmed();
    body["password"] = password;

    auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        if (!ok) {
            const QJsonObject err = QJsonDocument::fromJson(payload).object();
            emit authError(err.value("message").toString("Sign-in failed. Check email and password."));
            return;
        }
        applyAuthPayload(payload);
    });
}

void PocketBaseSession::startGoogleOAuth() {
    emit authStatusMessage("Fetching Google OAuth configuration from cricketcore.pro...");
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/users/auth-methods"));
    auto* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        if (!ok) {
            emit authError("Unable to reach cricketcore.pro for Google Sign-In.");
            return;
        }

        const QJsonObject root = QJsonDocument::fromJson(payload).object();
        QJsonArray providers = root.value("oauth2").toObject().value("providers").toArray();
        if (providers.isEmpty()) {
            providers = root.value("authProviders").toArray();
        }

        QJsonObject google;
        for (const auto& item : providers) {
            const QJsonObject obj = item.toObject();
            if (obj.value("name").toString() == "google") {
                google = obj;
                break;
            }
        }
        if (google.isEmpty()) {
            emit authError("Google Sign-In provider is not enabled on PocketBase.");
            return;
        }

        m_oauthProviderName = "google";
        m_oauthCodeVerifier = google.value("codeVerifier").toString();
        m_oauthAuthUrl = google.value("authURL").toString();
        if (m_oauthAuthUrl.isEmpty()) m_oauthAuthUrl = google.value("authUrl").toString();
        m_oauthRedirectUrl = m_baseUrl + "/api/oauth2-redirect";

        if (m_oauthSseReply) {
            m_oauthSseReply->abort();
            m_oauthSseReply->deleteLater();
            m_oauthSseReply = nullptr;
        }
        m_oauthSseBuffer.clear();

        emit authStatusMessage("Opening secure PocketBase OAuth channel...");
        QNetworkRequest sseReq(QUrl(m_baseUrl + "/api/realtime"));
        sseReq.setRawHeader("Accept", "text/event-stream");
        m_oauthSseReply = m_nam.get(sseReq);
        connect(m_oauthSseReply, &QNetworkReply::readyRead, this, [this]() {
            if (m_oauthSseReply) handleSseChunk(m_oauthSseReply, true);
        });
    });
}

void PocketBaseSession::subscribeRealtimeTopic(const QString& clientId, const QString& topic) {
    QNetworkRequest req(QUrl(m_baseUrl + "/api/realtime"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (!m_token.isEmpty()) {
        req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    }
    QJsonObject body;
    body["clientId"] = clientId;
    body["subscriptions"] = QJsonArray{topic};
    auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void PocketBaseSession::handleSseChunk(QNetworkReply* reply, bool isOAuthFlow) {
    QByteArray& buffer = isOAuthFlow ? m_oauthSseBuffer : m_matchSseBuffer;
    buffer.append(reply->readAll());

    int sep = -1;
    while ((sep = buffer.indexOf("\n\n")) != -1) {
        const QByteArray eventBlock = buffer.left(sep);
        buffer.remove(0, sep + 2);

        QString eventName;
        QByteArray dataPayload;
        for (const QByteArray& line : eventBlock.split('\n')) {
            if (line.startsWith("event:")) {
                eventName = QString::fromUtf8(line.mid(6).trimmed());
            } else if (line.startsWith("data:")) {
                dataPayload.append(line.mid(5).trimmed());
            }
        }

        const QJsonObject dataObj = QJsonDocument::fromJson(dataPayload).object();
        if (eventName == "PB_CONNECT") {
            const QString clientId = dataObj.value("clientId").toString();
            if (isOAuthFlow && !clientId.isEmpty()) {
                subscribeRealtimeTopic(clientId, "@oauth2");

                QUrl authUrl(m_oauthAuthUrl);
                QUrlQuery q(authUrl);
                q.removeQueryItem("state");
                q.removeQueryItem("redirect_uri");
                q.addQueryItem("state", clientId);
                q.addQueryItem("redirect_uri", m_oauthRedirectUrl);
                authUrl.setQuery(q);

                emit authStatusMessage("Complete Google Sign-In in your browser...");
                QDesktopServices::openUrl(authUrl);
            } else if (!isOAuthFlow && !clientId.isEmpty() && !m_subscribedMatchId.isEmpty()) {
                subscribeRealtimeTopic(clientId, "matches/" + m_subscribedMatchId);
                emit connectionStateChanged(true);
            }
        } else if (isOAuthFlow && eventName == "@oauth2") {
            const QString code = dataObj.value("code").toString();
            const QString error = dataObj.value("error").toString();
            if (m_oauthSseReply) {
                m_oauthSseReply->abort();
                m_oauthSseReply->deleteLater();
                m_oauthSseReply = nullptr;
            }
            if (!error.isEmpty() || code.isEmpty()) {
                emit authError("Google Sign-In was cancelled or failed.");
                return;
            }

            emit authStatusMessage("Finalizing Google Sign-In...");
            QNetworkRequest exReq(QUrl(m_baseUrl + "/api/collections/users/auth-with-oauth2"));
            exReq.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            QJsonObject body;
            body["provider"] = m_oauthProviderName;
            body["code"] = code;
            body["codeVerifier"] = m_oauthCodeVerifier;
            body["redirectUrl"] = m_oauthRedirectUrl;
            auto* exReply = m_nam.post(exReq, QJsonDocument(body).toJson(QJsonDocument::Compact));
            connect(exReply, &QNetworkReply::finished, this, [this, exReply]() {
                const QByteArray payload = exReply->readAll();
                const bool ok = (exReply->error() == QNetworkReply::NoError);
                exReply->deleteLater();
                if (!ok) {
                    emit authError("Could not complete Google OAuth exchange.");
                    return;
                }
                applyAuthPayload(payload);
            });
        } else if (!isOAuthFlow && !dataObj.isEmpty()) {
            const QJsonObject rec = dataObj.value("record").toObject();
            if (!rec.isEmpty()) {
                processMatchRecord(rec);
            }
        }
    }
}

void PocketBaseSession::processMatchRecord(const QJsonObject& rec) {
    m_lastMatchRecord = rec;
    const QJsonObject exp = rec.value("expand").toObject();
    const QString teamAId = !exp.value("teamA").toObject().value("id").toString().isEmpty()
        ? exp.value("teamA").toObject().value("id").toString()
        : rec.value("teamA").toString();
    const QString teamBId = !exp.value("teamB").toObject().value("id").toString().isEmpty()
        ? exp.value("teamB").toObject().value("id").toString()
        : rec.value("teamB").toString();
    if (!teamAId.isEmpty()) m_cachedTeamAId = teamAId;
    if (!teamBId.isEmpty()) m_cachedTeamBId = teamBId;

    const QString teamAExp = exp.value("teamA").toObject().value("name").toString();
    const QString teamBExp = exp.value("teamB").toObject().value("name").toString();
    if (!teamAExp.isEmpty()) m_cachedTeamA = teamAExp;
    if (!teamBExp.isEmpty()) m_cachedTeamB = teamBExp;

    // Trigger PocketBase players collection hydration whenever teamA/teamB changes
    const QString teamsKey = m_cachedTeamAId + "|" + m_cachedTeamBId;
    if (!m_cachedTeamAId.isEmpty() && !m_cachedTeamBId.isEmpty() && teamsKey != m_hydratedTeamsKey) {
        m_hydratedTeamsKey = teamsKey;
        QStringList extraIds;
        const QJsonObject rules = rec.value("rules").toObject();
        for (const auto& v : rules.value("teamASquad").toArray()) extraIds << v.toString();
        for (const auto& v : rules.value("teamBSquad").toArray()) extraIds << v.toString();
        if (!rec.value("strikerId").toString().isEmpty()) extraIds << rec.value("strikerId").toString();
        if (!rec.value("nonStrikerId").toString().isEmpty()) extraIds << rec.value("nonStrikerId").toString();
        if (!rec.value("bowlerId").toString().isEmpty()) extraIds << rec.value("bowlerId").toString();
        extraIds.removeDuplicates();
        fetchPlayersForMatchTeams(m_cachedTeamAId, m_cachedTeamBId, extraIds);
    }

    // Cache player ID -> Name from expanded teams, embedded team objects, and hydrated PocketBase players
    auto collectPlayers = [this](const QJsonArray& playersArr) {
        for (const auto& pv : playersArr) {
            const QJsonObject po = pv.toObject();
            const QString pid = po.value("id").toString();
            const QString pname = po.value("name").toString().trimmed();
            if (!pid.isEmpty() && !pname.isEmpty()) {
                m_cachedPlayerNames[pid] = pname;
            }
        }
    };
    collectPlayers(m_cachedTeamAPlayers);
    collectPlayers(m_cachedTeamBPlayers);
    collectPlayers(exp.value("teamA").toObject().value("players").toArray());
    collectPlayers(exp.value("teamB").toObject().value("players").toArray());
    collectPlayers(rec.value("teamA").toObject().value("players").toArray());
    collectPlayers(rec.value("teamB").toObject().value("players").toArray());
    collectPlayers(rec.value("teamAPlayers").toArray());
    collectPlayers(rec.value("teamBPlayers").toArray());

    // Build enriched match record containing hydrated teamA/teamB players for ScoringConsoleWidget
    QJsonObject enrichedRec = rec;
    QJsonObject enrichedExp = exp;
    QJsonObject tAObj = enrichedExp.value("teamA").toObject();
    if (tAObj.value("id").toString().isEmpty() && !m_cachedTeamAId.isEmpty()) tAObj["id"] = m_cachedTeamAId;
    if (tAObj.value("name").toString().isEmpty() && !m_cachedTeamA.isEmpty()) tAObj["name"] = m_cachedTeamA;
    if (tAObj.value("players").toArray().isEmpty() && !m_cachedTeamAPlayers.isEmpty()) {
        tAObj["players"] = m_cachedTeamAPlayers;
    }
    enrichedExp["teamA"] = tAObj;

    QJsonObject tBObj = enrichedExp.value("teamB").toObject();
    if (tBObj.value("id").toString().isEmpty() && !m_cachedTeamBId.isEmpty()) tBObj["id"] = m_cachedTeamBId;
    if (tBObj.value("name").toString().isEmpty() && !m_cachedTeamB.isEmpty()) tBObj["name"] = m_cachedTeamB;
    if (tBObj.value("players").toArray().isEmpty() && !m_cachedTeamBPlayers.isEmpty()) {
        tBObj["players"] = m_cachedTeamBPlayers;
    }
    enrichedExp["teamB"] = tBObj;
    enrichedRec["expand"] = enrichedExp;

    const QString teamA = m_cachedTeamA.isEmpty() ? "TEAM A" : m_cachedTeamA;
    const QString teamB = m_cachedTeamB.isEmpty() ? "TEAM B" : m_cachedTeamB;

    const int innIdx = rec.value("currentInningsIndex").toInt(-1);
    const QJsonArray innings = rec.value("innings").toArray();
    const int ballsPerOver = std::max(1, rec.value("rules").toObject().value("ballsPerOver").toInt(6));

    int runs = 0;
    int wickets = 0;
    int completedOvers = 0;
    int ballsInCurrentOver = 0;
    QString oversStr = "0.0";
    double crr = 0.0;

    if (innIdx >= 0 && innIdx < innings.size()) {
        const QJsonObject inn = innings[innIdx].toObject();
        runs = inn.value("totalRuns").toInt(0);
        wickets = inn.value("wickets").toInt(0);

        const QJsonArray oversArr = inn.value("overs").toArray();
        int totalLegalBalls = 0;
        for (const auto& ovVal : oversArr) {
            const QJsonArray balls = ovVal.toObject().value("balls").toArray();
            for (const auto& bVal : balls) {
                if (!bVal.toObject().value("isExtraBall").toBool(false)) {
                    ++totalLegalBalls;
                }
            }
        }
        completedOvers = totalLegalBalls / ballsPerOver;
        ballsInCurrentOver = totalLegalBalls % ballsPerOver;
        oversStr = QString("%1.%2").arg(completedOvers).arg(ballsInCurrentOver);
        if (totalLegalBalls > 0) {
            crr = (static_cast<double>(runs) * static_cast<double>(ballsPerOver)) / static_cast<double>(totalLegalBalls);
        }
    }

    const QString scoreText = QString("%1/%2 (%3 ov)").arg(runs).arg(wickets).arg(oversStr);
    const QString detailLine = QString("CRR %1  •  INNINGS %2").arg(crr, 0, 'f', 2).arg(std::max(1, innIdx + 1));

    const QJsonObject bcast = rec.value("broadcast").toObject();
    if (!bcast.isEmpty()) m_lastBroadcastObj = bcast;
    const QString scoreBarStyle = bcast.value("scoreBarStyle").toString();
    const QString currentView = bcast.value("currentView").toString();
    QString ltTitle;
    QString ltSub;
    if (currentView == "Commentator Hero") {
        ltTitle = bcast.value("commName").toString();
        ltSub = bcast.value("commRole").toString("COMMENTARY");
    } else if (!bcast.value("customMessage").toString().trimmed().isEmpty()) {
        ltTitle = bcast.value("customMessage").toString().trimmed();
        ltSub = teamA + " vs " + teamB;
    }

    QString autoEvent;
    const QString bcastEvent = bcast.value("activeEvent").toString();
    const qint64 eventUntil = static_cast<qint64>(bcast.value("activeEventUntil").toDouble(0));
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    if (m_lastWickets >= 0 && wickets > m_lastWickets) {
        autoEvent = "WICKET";
        m_lastEventUntil = eventUntil > 0 ? eventUntil : nowMs;
    } else if (m_lastRuns >= 0 && (runs - m_lastRuns) == 6) {
        autoEvent = "SIX";
        m_lastEventUntil = eventUntil > 0 ? eventUntil : nowMs;
    } else if (m_lastRuns >= 0 && (runs - m_lastRuns) == 4) {
        autoEvent = "FOUR";
        m_lastEventUntil = eventUntil > 0 ? eventUntil : nowMs;
    } else if ((bcastEvent == "FOUR" || bcastEvent == "SIX" || bcastEvent == "WICKET") &&
               eventUntil > nowMs && eventUntil != m_lastEventUntil) {
        autoEvent = bcastEvent;
        m_lastEventUntil = eventUntil;
    }
    m_lastRuns = runs;
    m_lastWickets = wickets;

    // Resolve active Striker, Non-Striker, and Bowler names for Instant Replay tagging
    QString strikerId = rec.value("strikerId").toString();
    QString nonStrikerId = rec.value("nonStrikerId").toString();
    QString bowlerId = rec.value("bowlerId").toString();
    if (innIdx >= 0 && innIdx < innings.size()) {
        const QJsonObject inn = innings[innIdx].toObject();
        if (strikerId.isEmpty()) strikerId = inn.value("strikerId").toString();
        if (nonStrikerId.isEmpty()) nonStrikerId = inn.value("nonStrikerId").toString();
        if (bowlerId.isEmpty()) bowlerId = inn.value("currentBowlerId").toString();
        if (bowlerId.isEmpty()) bowlerId = inn.value("bowlerId").toString();
        const QJsonArray oversArr = inn.value("overs").toArray();
        if (!oversArr.isEmpty()) {
            const QJsonObject lastOver = oversArr.last().toObject();
            if (bowlerId.isEmpty()) bowlerId = lastOver.value("bowlerId").toString();
            const QJsonArray balls = lastOver.value("balls").toArray();
            if (!balls.isEmpty()) {
                const QJsonObject lastBall = balls.last().toObject();
                if (strikerId.isEmpty()) strikerId = lastBall.value("strikerId").toString();
                if (nonStrikerId.isEmpty()) nonStrikerId = lastBall.value("nonStrikerId").toString();
                if (bowlerId.isEmpty()) bowlerId = lastBall.value("bowlerId").toString();
            }
        }
    }
    auto resolvePlayer = [this](const QString& id) -> QString {
        if (id.isEmpty()) return {};
        return m_cachedPlayerNames.value(id, id);
    };
    QStringList allPlayers = m_cachedPlayerNames.values();
    allPlayers.removeDuplicates();
    allPlayers.sort(Qt::CaseInsensitive);

    emit connectionStateChanged(true);
    emit fullMatchRecordUpdated(m_subscribedMatchId, enrichedRec);
    emit liveMatchUpdated(m_subscribedMatchId, teamA, teamB, scoreText,
                          "LIVE SYNC • POCKETBASE", detailLine, autoEvent,
                          scoreBarStyle, currentView, ltTitle, ltSub);
    emit activePlayersUpdated(resolvePlayer(strikerId), resolvePlayer(nonStrikerId),
                              resolvePlayer(bowlerId), allPlayers);
}

void PocketBaseSession::fetchMatchSnapshot(const QString& matchId) {
    if (matchId.isEmpty()) return;
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/matches/records/" + matchId + "?expand=teamA,teamB"));
    if (!m_token.isEmpty()) {
        req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    }
    auto* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        emit connectionStateChanged(ok);
        if (!ok) return;
        const QJsonObject rec = QJsonDocument::fromJson(payload).object();
        if (!rec.isEmpty()) {
            processMatchRecord(rec);
        }
    });
}

void PocketBaseSession::fetchRecentMatches() {
    // Sort newest first by date so today's active scoring sessions appear at the very top
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/matches/records?perPage=40&sort=-date&filter=(status='Live')&expand=teamA,teamB"));
    if (!m_token.isEmpty()) {
        req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    }
    auto* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        emit connectionStateChanged(ok);
        if (!ok) return;

        std::vector<cc::MatchSummary> out;
        const QJsonArray items = QJsonDocument::fromJson(payload).object().value("items").toArray();
        for (const auto& v : items) {
            const QJsonObject obj = v.toObject();
            const QJsonObject exp = obj.value("expand").toObject();
            cc::MatchSummary m;
            m.id = obj.value("id").toString().toStdString();
            const QString tA = exp.value("teamA").toObject().value("name").toString("Team A");
            const QString tB = exp.value("teamB").toObject().value("name").toString("Team B");
            m.teamA = tA.toStdString();
            m.teamB = tB.toStdString();
            m.status = obj.value("status").toString("Live").toStdString();

            QString dateStr = obj.value("date").toString();
            if (dateStr.isEmpty()) dateStr = obj.value("createdAt").toString();
            if (dateStr.size() >= 10) dateStr = dateStr.left(10); // YYYY-MM-DD

            const int innIdx = obj.value("currentInningsIndex").toInt(-1);
            const QJsonArray innings = obj.value("innings").toArray();
            const int ballsPerOver = std::max(1, obj.value("rules").toObject().value("ballsPerOver").toInt(6));
            QString scoreSnippet = "0/0 (0.0 ov)";
            if (innIdx >= 0 && innIdx < innings.size()) {
                const QJsonObject inn = innings[innIdx].toObject();
                const int runs = inn.value("totalRuns").toInt(0);
                const int wkts = inn.value("wickets").toInt(0);
                int legalBalls = 0;
                for (const auto& ovVal : inn.value("overs").toArray()) {
                    for (const auto& bVal : ovVal.toObject().value("balls").toArray()) {
                        if (!bVal.toObject().value("isExtraBall").toBool(false)) ++legalBalls;
                    }
                }
                scoreSnippet = QString("%1/%2 (%3.%4 ov)")
                                   .arg(runs)
                                   .arg(wkts)
                                   .arg(legalBalls / ballsPerOver)
                                   .arg(legalBalls % ballsPerOver);
            }
            m.scoreText = scoreSnippet.toStdString();
            m.title = QString("[%1] %2 vs %3 — %4  (%5)")
                          .arg(dateStr.isEmpty() ? "LIVE" : dateStr, tA, tB, scoreSnippet, QString::fromStdString(m.id))
                          .toStdString();
            out.push_back(std::move(m));
        }
        emit matchesLoaded(out);
    });
}

void PocketBaseSession::fetchPlayersForMatchTeams(const QString& teamAId, const QString& teamBId,
                                                  const QStringList& extraPlayerIds) {
    auto fetchForTeam = [this](const QString& teamId, bool isTeamA) {
        if (teamId.isEmpty()) return;
        const QString filter = QString("(teamIds~'%1'||teamId='%1')").arg(teamId);
        QUrl url(m_baseUrl + "/api/collections/players/records");
        QUrlQuery q;
        q.addQueryItem("perPage", "200");
        q.addQueryItem("filter", filter);
        url.setQuery(q);
        QNetworkRequest req(url);
        if (!m_token.isEmpty()) {
            req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
        }
        auto* reply = m_nam.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, isTeamA]() {
            const QByteArray body = reply->readAll();
            const bool ok = (reply->error() == QNetworkReply::NoError);
            reply->deleteLater();
            if (!ok) return;
            const QJsonArray items = QJsonDocument::fromJson(body).object().value("items").toArray();
            if (isTeamA) m_cachedTeamAPlayers = items;
            else m_cachedTeamBPlayers = items;
            for (const auto& v : items) {
                const QJsonObject po = v.toObject();
                const QString pid = po.value("id").toString();
                const QString pname = po.value("name").toString().trimmed();
                if (!pid.isEmpty() && !pname.isEmpty()) {
                    m_cachedPlayerNames[pid] = pname;
                }
            }
            if (!m_lastMatchRecord.isEmpty()) {
                processMatchRecord(m_lastMatchRecord);
            }
        });
    };

    fetchForTeam(teamAId, true);
    fetchForTeam(teamBId, false);

    // Also fetch any squad/active player IDs by direct ID filter in case they aren't linked by teamId
    QStringList missing;
    for (const QString& pid : extraPlayerIds) {
        if (!pid.isEmpty() && !m_cachedPlayerNames.contains(pid)) missing << pid;
    }
    if (!missing.isEmpty()) {
        QStringList clauses;
        for (const QString& pid : missing) {
            if (clauses.size() >= 30) break;
            clauses << QString("id='%1'").arg(pid);
        }
        QUrl url(m_baseUrl + "/api/collections/players/records");
        QUrlQuery q;
        q.addQueryItem("perPage", "50");
        q.addQueryItem("filter", "(" + clauses.join("||") + ")");
        url.setQuery(q);
        QNetworkRequest req(url);
        if (!m_token.isEmpty()) {
            req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
        }
        auto* reply = m_nam.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            const QByteArray body = reply->readAll();
            const bool ok = (reply->error() == QNetworkReply::NoError);
            reply->deleteLater();
            if (!ok) return;
            const QJsonArray items = QJsonDocument::fromJson(body).object().value("items").toArray();
            for (const auto& v : items) {
                const QJsonObject po = v.toObject();
                const QString pid = po.value("id").toString();
                const QString pname = po.value("name").toString().trimmed();
                if (!pid.isEmpty() && !pname.isEmpty()) {
                    m_cachedPlayerNames[pid] = pname;
                }
                const QString tid = po.value("teamId").toString();
                auto appendUnique = [](QJsonArray& arr, const QJsonObject& obj) {
                    const QString id = obj.value("id").toString();
                    for (const auto& existing : arr) {
                        if (existing.toObject().value("id").toString() == id) return;
                    }
                    arr.append(obj);
                };
                if (!tid.isEmpty() && tid == m_cachedTeamAId) appendUnique(m_cachedTeamAPlayers, po);
                else if (!tid.isEmpty() && tid == m_cachedTeamBId) appendUnique(m_cachedTeamBPlayers, po);
            }
            if (!m_lastMatchRecord.isEmpty()) {
                processMatchRecord(m_lastMatchRecord);
            }
        });
    }
}

void PocketBaseSession::subscribeToMatch(const QString& matchId) {
    m_subscribedMatchId = matchId;
    m_cachedTeamA.clear();
    m_cachedTeamB.clear();
    m_cachedTeamAId.clear();
    m_cachedTeamBId.clear();
    m_hydratedTeamsKey.clear();
    m_cachedTeamAPlayers = QJsonArray();
    m_cachedTeamBPlayers = QJsonArray();
    m_lastMatchRecord = QJsonObject();
    m_lastRuns = -1;
    m_lastWickets = -1;
    if (m_matchSseReply) {
        m_matchSseReply->abort();
        m_matchSseReply->deleteLater();
        m_matchSseReply = nullptr;
    }
    m_matchSseBuffer.clear();

    // Immediately pull current score snapshot + start resilient 2.5s sync timer
    fetchMatchSnapshot(matchId);
    m_matchPollTimer.start();

    QNetworkRequest sseReq(QUrl(m_baseUrl + "/api/realtime"));
    sseReq.setRawHeader("Accept", "text/event-stream");
    m_matchSseReply = m_nam.get(sseReq);
    connect(m_matchSseReply, &QNetworkReply::readyRead, this, [this]() {
        if (m_matchSseReply) handleSseChunk(m_matchSseReply, false);
    });
}

void PocketBaseSession::patchMatchBroadcast(const QString& matchId, const QJsonObject& broadcastPatch) {
    if (matchId.isEmpty() || m_token.isEmpty()) return;

    QJsonObject merged = m_lastBroadcastObj;
    for (auto it = broadcastPatch.begin(); it != broadcastPatch.end(); ++it) {
        merged[it.key()] = it.value();
    }
    merged["broadcastUpdatedAt"] = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
    m_lastBroadcastObj = merged;

    QJsonObject body;
    body["broadcast"] = merged;

    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/matches/records/" + matchId));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.sendCustomRequest(req, "PATCH", QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void PocketBaseSession::patchMatchRecord(const QString& matchId, const QJsonObject& patch,
                                         std::function<void(bool, const QString&)> cb) {
    if (matchId.isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, m_token.isEmpty() ? "Sign in to sync with PocketBase" : "No match ID");
        return;
    }
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/matches/records/" + matchId));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.sendCustomRequest(req, "PATCH", QJsonDocument(patch).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        emit connectionStateChanged(ok);
        if (cb) cb(ok, err);
    });
}

void PocketBaseSession::claimScoringSession(const QString& matchId, const QString& sessionId,
                                            const QString& expectedSession,
                                            std::function<void(bool, const QString&)> cb) {
    if (matchId.isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, m_token.isEmpty() ? "Sign in to claim scoring" : "No match ID");
        return;
    }
    QJsonObject body;
    body["matchId"] = matchId;
    body["sessionId"] = sessionId;
    body["expectedSession"] = expectedSession;
    body["creatorResume"] = true;

    QNetworkRequest req(QUrl(m_baseUrl + "/api/team-workflow/scoring-claim"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        QString err;
        if (!ok) {
            const QString serverMsg = QJsonDocument::fromJson(payload).object().value("message").toString();
            err = serverMsg.isEmpty() ? reply->errorString() : serverMsg;
        }
        reply->deleteLater();
        if (cb) cb(ok, err);
    });
}

void PocketBaseSession::saveMatchScore(const QString& matchId, const QString& sessionId,
                                       const QString& expectedSession, const QString& baseScoreToken,
                                       const QJsonObject& values,
                                       std::function<void(bool, const QString&, const QJsonObject&)> cb) {
    if (matchId.isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, m_token.isEmpty() ? "Sign in to sync scores" : "No match ID", {});
        return;
    }

    const QString newScoreToken = "score:" + QUuid::createUuid().toString(QUuid::WithoutBraces);

    auto sendSave = [this, matchId, sessionId, expectedSession, baseScoreToken, newScoreToken, values, cb](bool allowAutoClaim) {
        QJsonObject body;
        body["matchId"] = matchId;
        body["sessionId"] = sessionId;
        body["baseScoreToken"] = baseScoreToken;
        body["scoreToken"] = newScoreToken;
        body["values"] = values;

        QNetworkRequest req(QUrl(m_baseUrl + "/api/team-workflow/score-save"));
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

        auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, matchId, sessionId, expectedSession, baseScoreToken, newScoreToken, values, cb, allowAutoClaim]() {
                    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const QByteArray payload = reply->readAll();
                    const bool ok = (reply->error() == QNetworkReply::NoError);
                    const QJsonObject respObj = QJsonDocument::fromJson(payload).object();
                    const QString err = ok ? QString()
                        : (!respObj.value("message").toString().isEmpty()
                               ? respObj.value("message").toString()
                               : reply->errorString());
                    reply->deleteLater();

                    if (ok) {
                        emit connectionStateChanged(true);
                        if (cb) cb(true, QString(), respObj);
                        return;
                    }

                    // If this desktop session hasn't claimed scoring lock yet (403) or token drifted (409),
                    // fetch latest remote token/session, claim scoring lock, and retry once cleanly!
                    if (allowAutoClaim && (httpStatus == 403 || httpStatus == 409)) {
                        QNetworkRequest getReq(QUrl(m_baseUrl + "/api/collections/matches/records/" + matchId));
                        getReq.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
                        auto* getReply = m_nam.get(getReq);
                        connect(getReply, &QNetworkReply::finished, this,
                                [this, getReply, matchId, sessionId, expectedSession, baseScoreToken, newScoreToken, values, cb]() {
                                    const QJsonObject latest = QJsonDocument::fromJson(getReply->readAll()).object();
                                    getReply->deleteLater();
                                    const QString remoteSess = latest.value("activeScorerSession").toString(expectedSession);
                                    const QString remoteToken = latest.value("scoreToken").toString(baseScoreToken);

                                    auto doRetrySave = [this, matchId, sessionId, remoteToken, newScoreToken, values, cb]() {
                                        QJsonObject retryBody;
                                        retryBody["matchId"] = matchId;
                                        retryBody["sessionId"] = sessionId;
                                        retryBody["baseScoreToken"] = remoteToken;
                                        retryBody["scoreToken"] = newScoreToken;
                                        retryBody["values"] = values;
                                        QNetworkRequest retryReq(QUrl(m_baseUrl + "/api/team-workflow/score-save"));
                                        retryReq.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
                                        retryReq.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
                                        auto* retryReply = m_nam.post(retryReq, QJsonDocument(retryBody).toJson(QJsonDocument::Compact));
                                        connect(retryReply, &QNetworkReply::finished, this, [this, retryReply, cb]() {
                                            const QByteArray rPayload = retryReply->readAll();
                                            const bool rOk = (retryReply->error() == QNetworkReply::NoError);
                                            const QJsonObject rObj = QJsonDocument::fromJson(rPayload).object();
                                            const QString rErr = rOk ? QString()
                                                : (!rObj.value("message").toString().isEmpty()
                                                       ? rObj.value("message").toString()
                                                       : retryReply->errorString());
                                            retryReply->deleteLater();
                                            emit connectionStateChanged(rOk);
                                            if (cb) cb(rOk, rErr, rObj);
                                        });
                                    };

                                    if (remoteSess != sessionId) {
                                        claimScoringSession(matchId, sessionId, remoteSess,
                                                            [doRetrySave, cb](bool claimed, const QString& claimErr) {
                                                                if (!claimed) {
                                                                    if (cb) cb(false, claimErr, {});
                                                                    return;
                                                                }
                                                                doRetrySave();
                                                            });
                                    } else {
                                        doRetrySave();
                                    }
                                });
                        return;
                    }

                    // Fallback: if /api/team-workflow/score-save is unavailable (404), try direct PATCH
                    if (httpStatus == 404) {
                        patchMatchRecord(matchId, values, [cb](bool pOk, const QString& pErr) {
                            if (cb) cb(pOk, pErr, {});
                        });
                        return;
                    }

                    if (cb) cb(false, err, respObj);
                });
    };

    sendSave(true);
}

void PocketBaseSession::createMatchRecord(const QJsonObject& payload,
                                          std::function<void(bool, const QString&, const QJsonObject&)> cb) {
    if (m_token.isEmpty()) {
        if (cb) cb(false, "Sign in to create an online match", {});
        return;
    }
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/matches/records"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        emit connectionStateChanged(ok);
        if (cb) cb(ok, err, ok ? QJsonDocument::fromJson(body).object() : QJsonObject{});
    });
}

void PocketBaseSession::createTeamRecord(const QJsonObject& payload,
                                         std::function<void(bool, const QString&, const QJsonObject&)> cb) {
    if (m_token.isEmpty()) {
        if (cb) cb(false, "Sign in to create an online team", {});
        return;
    }
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/teams/records"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        emit connectionStateChanged(ok);
        if (cb) cb(ok, err, ok ? QJsonDocument::fromJson(body).object() : QJsonObject{});
    });
}

void PocketBaseSession::patchTeamRecord(const QString& teamId, const QJsonObject& patch,
                                        std::function<void(bool, const QString&)> cb) {
    if (teamId.isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, "Not signed in or invalid team ID");
        return;
    }
    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/teams/records/" + teamId));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());

    auto* reply = m_nam.sendCustomRequest(req, "PATCH", QJsonDocument(patch).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        if (cb) cb(ok, err);
    });
}

void PocketBaseSession::createPlayerRecord(const QString& teamId, const QString& playerName,
                                           std::function<void(bool, const QString&, const QJsonObject&)> cb) {
    if (teamId.isEmpty() || playerName.trimmed().isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, "Sign in to add an online player", {});
        return;
    }
    QJsonObject body;
    body["name"] = playerName.trimmed();
    body["teamId"] = teamId;
    QJsonArray tids;
    tids.append(teamId);
    body["teamIds"] = tids;
    body["userId"] = m_userId;

    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/players/records"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, teamId, cb]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        QJsonObject rec;
        if (ok) {
            rec = QJsonDocument::fromJson(payload).object();
            const QString pid = rec.value("id").toString();
            const QString pname = rec.value("name").toString().trimmed();
            if (!pid.isEmpty() && !pname.isEmpty()) {
                m_cachedPlayerNames[pid] = pname;
            }
            if (teamId == m_cachedTeamAId) m_cachedTeamAPlayers.append(rec);
            else if (teamId == m_cachedTeamBId) m_cachedTeamBPlayers.append(rec);
        }
        if (cb) cb(ok, err, rec);
    });
}

void PocketBaseSession::fetchMatchChat(const QString& matchId,
                                       std::function<void(bool, const QJsonArray&)> cb) {
    if (matchId.isEmpty()) {
        if (cb) cb(false, {});
        return;
    }
    const QString url = m_baseUrl + "/api/collections/match_chat/records?perPage=50&sort=created&filter=(matchId='" + matchId + "')";
    QNetworkRequest req((QUrl(url)));
    if (!m_token.isEmpty()) {
        req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    }
    auto* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, cb]() {
        const QByteArray payload = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        if (!ok) {
            if (cb) cb(false, {});
            return;
        }
        const QJsonArray items = QJsonDocument::fromJson(payload).object().value("items").toArray();
        if (cb) cb(true, items);
    });
}

void PocketBaseSession::postMatchChat(const QString& matchId, const QString& text,
                                      std::function<void(bool, const QString&)> cb) {
    if (matchId.isEmpty() || text.trimmed().isEmpty() || m_token.isEmpty()) {
        if (cb) cb(false, m_token.isEmpty() ? "Sign in to post chat messages" : "Invalid message");
        return;
    }
    QJsonObject body;
    body["matchId"] = matchId;
    body["userId"] = m_userId;
    body["userName"] = m_userName.isEmpty() ? m_userEmail : m_userName;
    body["message"] = text.trimmed();

    QNetworkRequest req(QUrl(m_baseUrl + "/api/collections/match_chat/records"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Authorization", ("Bearer " + m_token).toUtf8());
    auto* reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, cb]() {
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        if (cb) cb(ok, err);
    });
}
