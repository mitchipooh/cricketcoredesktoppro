#pragma once

#include "cc/VideoSource.h"

#include <QColor>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

struct LiveMatchGraphicData {
    QString matchTitle = "LIVE CRICKET MATCH";
    QString matchFormat = "T20";
    QString venue = "STADIUM ARENA";
    QString dateText;

    QString teamAName = "TEAM A";
    QString teamAShort = "TMA";
    QColor teamAColor = QColor("#10B981");

    QString teamBName = "TEAM B";
    QString teamBShort = "TMB";
    QColor teamBColor = QColor("#3B82F6");

    // Innings summaries
    QString inn1Team = "TEAM A";
    QString inn1Score = "168/6";
    QString inn1Overs = "20.0 ov";
    bool hasInn1 = false;

    QString inn2Team = "TEAM B";
    QString inn2Score = "0/0";
    QString inn2Overs = "0.0 ov";
    bool hasInn2 = false;

    // Active / current score line
    QString battingTeam = "TEAM A";
    QString currentScore = "0/0";
    QString currentOvers = "0.0 ov";
    QString crrText = "CRR 0.00";
    QString rrrText;
    QString targetText;
    QString statusLine = "LIVE BROADCAST";
    QString detailLine;

    // Toss
    QString tossWinner;
    QString tossDecision; // "Bat" / "Bowl"

    // Crease / key players
    QString strikerLine;
    QString nonStrikerLine;
    QString bowlerLine;

    // Top performers (for scorecard / break / result / POTM)
    QStringList topBatters;
    QStringList topBowlers;

    // Playing XIs
    QStringList teamAPlayers;
    QStringList teamBPlayers;

    // Result & POTM
    QString winnerName;
    QString resultText;
    QString potmName;
    QString potmStats;

    bool hasLiveData = false;

    static QColor parseTeamColor(const QString& hex, const QColor& fallback) {
        if (hex.isEmpty()) return fallback;
        QColor c(hex);
        return c.isValid() ? c : fallback;
    }

    static QString shortOrPrefix(const QString& shortName, const QString& fullName, const QString& fallback) {
        if (!shortName.trimmed().isEmpty()) return shortName.trimmed().toUpper();
        if (!fullName.trimmed().isEmpty()) return fullName.trimmed().toUpper().left(3);
        return fallback;
    }

    static LiveMatchGraphicData fromPocketBaseRecord(const QJsonObject& rec) {
        LiveMatchGraphicData d;
        d.hasLiveData = true;

        auto objFrom = [](const QJsonValue& v) -> QJsonObject {
            if (v.isObject()) return v.toObject();
            if (v.isString()) {
                const auto doc = QJsonDocument::fromJson(v.toString().toUtf8());
                if (doc.isObject()) return doc.object();
            }
            return {};
        };
        auto arrFrom = [](const QJsonValue& v) -> QJsonArray {
            if (v.isArray()) return v.toArray();
            if (v.isString()) {
                const auto doc = QJsonDocument::fromJson(v.toString().toUtf8());
                if (doc.isArray()) return doc.array();
            }
            return {};
        };

        const QJsonObject expObj = objFrom(rec.value("expand"));
        QJsonObject teamAObj = objFrom(expObj.value("teamA"));
        if (teamAObj.isEmpty()) teamAObj = objFrom(rec.value("teamA"));
        QJsonObject teamBObj = objFrom(expObj.value("teamB"));
        if (teamBObj.isEmpty()) teamBObj = objFrom(rec.value("teamB"));
        const QJsonObject rulesObj = objFrom(rec.value("rules"));

        d.matchFormat = rec.value("type").toString("T20");
        if (d.matchFormat.isEmpty()) d.matchFormat = "T20";
        d.venue = rec.value("venue").toString("CRICKETCORE STADIUM");
        if (d.venue.isEmpty()) d.venue = "CRICKETCORE STADIUM";
        d.dateText = rec.value("date").toString();

        QString teamAId = teamAObj.value("id").toString();
        if (teamAId.isEmpty() && rec.value("teamA").isString()) teamAId = rec.value("teamA").toString();
        if (teamAId.isEmpty()) teamAId = rec.value("team_a_id").toString();

        QString teamBId = teamBObj.value("id").toString();
        if (teamBId.isEmpty() && rec.value("teamB").isString()) teamBId = rec.value("teamB").toString();
        if (teamBId.isEmpty()) teamBId = rec.value("team_b_id").toString();

        d.teamAName = teamAObj.value("name").toString("TEAM A");
        if (d.teamAName.isEmpty()) d.teamAName = "TEAM A";
        d.teamAShort = shortOrPrefix(teamAObj.value("shortName").toString(), d.teamAName, "TMA");
        d.teamAColor = parseTeamColor(teamAObj.value("color").toString(), QColor("#10B981"));

        d.teamBName = teamBObj.value("name").toString("TEAM B");
        if (d.teamBName.isEmpty()) d.teamBName = "TEAM B";
        d.teamBShort = shortOrPrefix(teamBObj.value("shortName").toString(), d.teamBName, "TMB");
        d.teamBColor = parseTeamColor(teamBObj.value("color").toString(), QColor("#3B82F6"));

        d.matchTitle = d.teamAName + " vs " + d.teamBName;

        // Toss
        const QString tossId = rec.value("tossWinnerId").toString();
        if (!tossId.isEmpty()) {
            if (tossId == teamAId) d.tossWinner = d.teamAName;
            else if (tossId == teamBId) d.tossWinner = d.teamBName;
            else d.tossWinner = tossId;
            d.tossDecision = rec.value("tossChoice").toString("Bat");
        }

        // Player lookup & Playing XIs
        std::map<QString, QString> playerNames;
        const QString capA = rulesObj.value("teamACaptainId").toString();
        const QString capB = rulesObj.value("teamBCaptainId").toString();
        const QString wkA = rulesObj.value("teamAWicketKeeperId").toString();
        const QString wkB = rulesObj.value("teamBWicketKeeperId").toString();

        for (const auto& pv : arrFrom(teamAObj.value("players"))) {
            const QJsonObject po = pv.toObject();
            const QString pid = po.value("id").toString();
            const QString pname = po.value("name").toString();
            if (!pid.isEmpty() && !pname.isEmpty()) playerNames[pid] = pname;
            QString label = pname;
            if (!pid.isEmpty() && pid == capA) label += " (C)";
            if (po.value("isWicketKeeper").toBool() || (!pid.isEmpty() && pid == wkA)) label += " (WK)";
            if (!label.isEmpty()) d.teamAPlayers.push_back(label);
        }
        for (const auto& pv : arrFrom(teamBObj.value("players"))) {
            const QJsonObject po = pv.toObject();
            const QString pid = po.value("id").toString();
            const QString pname = po.value("name").toString();
            if (!pid.isEmpty() && !pname.isEmpty()) playerNames[pid] = pname;
            QString label = pname;
            if (!pid.isEmpty() && pid == capB) label += " (C)";
            if (po.value("isWicketKeeper").toBool() || (!pid.isEmpty() && pid == wkB)) label += " (WK)";
            if (!label.isEmpty()) d.teamBPlayers.push_back(label);
        }

        auto teamNameById = [&](const QString& id) -> QString {
            if (id == teamAId) return d.teamAName;
            if (id == teamBId) return d.teamBName;
            return id.isEmpty() ? QString("TEAM") : id;
        };
        auto playerNameById = [&](const QString& id) -> QString {
            const auto it = playerNames.find(id);
            return it != playerNames.end() ? it->second : id;
        };

        const int bpo = std::max(1, rulesObj.value("ballsPerOver").toInt(6));
        const int maxOvers = std::max(1, rec.value("maxOvers").toInt(20));
        const QJsonArray inningsArr = arrFrom(rec.value("innings"));

        auto countLegalBalls = [](const QJsonObject& inn) -> int {
            int legal = 0;
            for (const auto& ovV : inn.value("overs").toArray()) {
                for (const auto& bV : ovV.toObject().value("balls").toArray()) {
                    if (!bV.toObject().value("isExtraBall").toBool(false)) legal++;
                }
            }
            return legal;
        };
        auto formatOvers = [bpo, &countLegalBalls](const QJsonObject& inn) -> QString {
            const int legal = countLegalBalls(inn);
            return QString("%1.%2 ov").arg(legal / bpo).arg(legal % bpo);
        };

        if (inningsArr.size() >= 1) {
            const QJsonObject i1 = inningsArr.at(0).toObject();
            d.hasInn1 = true;
            d.inn1Team = teamNameById(i1.value("battingTeamId").toString());
            d.inn1Score = QString("%1/%2").arg(i1.value("totalRuns").toInt()).arg(i1.value("wickets").toInt());
            d.inn1Overs = formatOvers(i1);
        }
        if (inningsArr.size() >= 2) {
            const QJsonObject i2 = inningsArr.at(1).toObject();
            d.hasInn2 = true;
            d.inn2Team = teamNameById(i2.value("battingTeamId").toString());
            d.inn2Score = QString("%1/%2").arg(i2.value("totalRuns").toInt()).arg(i2.value("wickets").toInt());
            d.inn2Overs = formatOvers(i2);
        }

        if (!inningsArr.isEmpty()) {
            const int curIdx = std::clamp(rec.value("currentInningsIndex").toInt(0), 0,
                                          static_cast<int>(inningsArr.size()) - 1);
            const QJsonObject cur = inningsArr.at(curIdx).toObject();
            const int curRuns = cur.value("totalRuns").toInt();
            const int curWkts = cur.value("wickets").toInt();
            d.battingTeam = teamNameById(cur.value("battingTeamId").toString());
            d.currentScore = QString("%1/%2").arg(curRuns).arg(curWkts);
            d.currentOvers = formatOvers(cur);

            const int balls = countLegalBalls(cur);
            const double crr = balls > 0 ? (static_cast<double>(curRuns) * bpo) / balls : 0.0;
            d.crrText = QString("CRR %1").arg(crr, 0, 'f', 2);

            const int revTarget = cur.value("revisedTarget").toInt(0);
            const int target = revTarget > 0 ? revTarget
                             : (rec.value("targetRuns").toInt(0) > 0 ? rec.value("targetRuns").toInt(0)
                                : (curIdx >= 1 ? inningsArr.at(0).toObject().value("totalRuns").toInt() + 1 : 0));
            if (target > 0) {
                const int need = std::max(0, target - curRuns);
                const int remBalls = std::max(0, maxOvers * bpo - balls);
                d.targetText = QString("TARGET %1  •  NEED %2 FROM %3 BALLS").arg(target).arg(need).arg(remBalls);
                if (remBalls > 0 && need > 0) {
                    const double rrr = (static_cast<double>(need) * bpo) / remBalls;
                    d.rrrText = QString("RRR %1").arg(rrr, 0, 'f', 2);
                }
            } else if (curIdx == 0 && curRuns > 0) {
                d.targetText = QString("TARGET FOR 2ND INNINGS: %1").arg(curRuns + 1);
            }

            struct BatStat { QString name; int runs = 0; int balls = 0; int fours = 0; int sixes = 0; bool out = false; };
            struct BowlStat { QString name; int balls = 0; int runs = 0; int wickets = 0; };
            std::map<QString, BatStat> bats;
            std::map<QString, BowlStat> bowls;

            for (const auto& ovV : cur.value("overs").toArray()) {
                for (const auto& bV : ovV.toObject().value("balls").toArray()) {
                    const QJsonObject b = bV.toObject();
                    const QString bType = b.value("type").toString("Normal");
                    const int runs = b.value("runs").toInt();
                    const int extras = b.value("extras").toInt();
                    const QString batId = b.value("batsmanId").toString();
                    const QString bowlId = b.value("bowlerId").toString();

                    if (!batId.isEmpty()) {
                        auto& bs = bats[batId];
                        if (bs.name.isEmpty()) bs.name = playerNameById(batId);
                        if (bType == "Normal" || bType == "NoBall" || bType.isEmpty()) {
                            bs.runs += runs;
                            if (runs == 4) bs.fours++;
                            if (runs == 6) bs.sixes++;
                        }
                        if (bType != "Wide") bs.balls++;
                    }
                    if (b.value("isWicket").toBool(false)) {
                        const QString outId = b.value("wicketPlayerId").toString().isEmpty()
                                                  ? batId
                                                  : b.value("wicketPlayerId").toString();
                        if (!outId.isEmpty()) bats[outId].out = true;
                    }
                    if (!bowlId.isEmpty()) {
                        auto& bw = bowls[bowlId];
                        if (bw.name.isEmpty()) bw.name = playerNameById(bowlId);
                        if (!b.value("isExtraBall").toBool(false)) bw.balls++;
                        if (bType != "Bye" && bType != "LegBye" && bType != "Penalty") {
                            bw.runs += (runs + extras);
                        }
                        const QString wt = b.value("wicketType").toString();
                        if (b.value("isWicket").toBool(false) && wt != "RunOut" && wt != "RetiredHurt" && wt != "RetiredOut") {
                            bw.wickets++;
                        }
                    }
                }
            }

            const QString strikerId = rec.value("strikerId").toString();
            const QString nonStrikerId = rec.value("nonStrikerId").toString();
            if (!strikerId.isEmpty()) {
                const auto it = bats.find(strikerId);
                d.strikerLine = it != bats.end()
                    ? QString("%1*  %2 (%3)").arg(it->second.name).arg(it->second.runs).arg(it->second.balls)
                    : (playerNameById(strikerId) + "*  0 (0)");
            }
            if (!nonStrikerId.isEmpty()) {
                const auto it = bats.find(nonStrikerId);
                d.nonStrikerLine = it != bats.end()
                    ? QString("%1  %2 (%3)").arg(it->second.name).arg(it->second.runs).arg(it->second.balls)
                    : (playerNameById(nonStrikerId) + "  0 (0)");
            }

            std::vector<BatStat> sortedBats;
            for (const auto& kv : bats) sortedBats.push_back(kv.second);
            std::sort(sortedBats.begin(), sortedBats.end(), [](const BatStat& a, const BatStat& b) {
                return a.runs != b.runs ? a.runs > b.runs : a.balls < b.balls;
            });
            for (size_t i = 0; i < std::min<size_t>(4, sortedBats.size()); ++i) {
                const auto& bs = sortedBats[i];
                d.topBatters.push_back(QString("%1%2   %3 (%4)").arg(bs.name, bs.out ? "" : "*").arg(bs.runs).arg(bs.balls));
            }

            std::vector<BowlStat> sortedBowls;
            for (const auto& kv : bowls) sortedBowls.push_back(kv.second);
            std::sort(sortedBowls.begin(), sortedBowls.end(), [](const BowlStat& a, const BowlStat& b) {
                return a.wickets != b.wickets ? a.wickets > b.wickets : a.runs < b.runs;
            });
            for (size_t i = 0; i < std::min<size_t>(4, sortedBowls.size()); ++i) {
                const auto& bw = sortedBowls[i];
                d.topBowlers.push_back(QString("%1   %2/%3 (%4.%5)").arg(bw.name).arg(bw.wickets).arg(bw.runs)
                                           .arg(bw.balls / bpo).arg(bw.balls % bpo));
            }

            if (!sortedBats.empty() && (sortedBowls.empty() || sortedBats[0].runs >= sortedBowls[0].wickets * 20)) {
                d.potmName = sortedBats[0].name;
                d.potmStats = QString("%1 RUNS (%2 BALLS)  •  %3x4  %4x6")
                                  .arg(sortedBats[0].runs).arg(sortedBats[0].balls)
                                  .arg(sortedBats[0].fours).arg(sortedBats[0].sixes);
            } else if (!sortedBowls.empty()) {
                d.potmName = sortedBowls[0].name;
                d.potmStats = QString("%1 WICKETS FOR %2 RUNS (%3.%4 OV)")
                                  .arg(sortedBowls[0].wickets).arg(sortedBowls[0].runs)
                                  .arg(sortedBowls[0].balls / bpo).arg(sortedBowls[0].balls % bpo);
            }
        }

        const QString winnerId = rec.value("winnerId").toString();
        if (!winnerId.isEmpty()) d.winnerName = teamNameById(winnerId);
        d.resultText = rec.value("resultString").toString();
        d.statusLine = rec.value("playStatus").toString(rec.value("status").toString("LIVE"));
        d.detailLine = rec.value("abandonedReason").toString();
        return d;
    }
};

enum class MatchGraphicKind {
    TeamVsTeam,
    ScoreAtBreak,
    MatchResult,
    StartingSoon,
    TossResult,
    PlayingXI,
    DrinksBreak,
    TargetChase,
    RainDelayLive,
    FullScorecard,
    PlayerOfTheMatch
};

struct MatchGraphicSpec {
    std::string id;
    std::string presetKey;
    std::string displayName;
    std::string sceneGroup; // "Team vs Team", "Score at the Break", "Match Result", "Match Graphics"
    MatchGraphicKind kind;
    int themeStyle = 0; // 0=Stadium Emerald, 1=Championship Gold, 2=Broadcast Crimson, 3=World Cup Violet / Arctic
    QColor bgTop;
    QColor bgBottom;
    QColor accent;
    QColor accentSecondary;
};

inline const std::vector<MatchGraphicSpec>& builtInMatchGraphics() {
    static const std::vector<MatchGraphicSpec> kSpecs = {
        // 1. Dedicated Scene: Team vs Team (4 design options)
        {
            "mg_tvt_emerald", "tvt_emerald", "Team vs Team — Stadium Emerald",
            "Team vs Team", MatchGraphicKind::TeamVsTeam, 0,
            QColor("#040B14"), QColor("#09222C"), QColor("#10B981"), QColor("#34D399")
        },
        {
            "mg_tvt_gold", "tvt_gold", "Team vs Team — Championship Gold",
            "Team vs Team", MatchGraphicKind::TeamVsTeam, 1,
            QColor("#0B0E24"), QColor("#1D1F4A"), QColor("#F59E0B"), QColor("#FDE68A")
        },
        {
            "mg_tvt_crimson", "tvt_crimson", "Team vs Team — Broadcast Crimson",
            "Team vs Team", MatchGraphicKind::TeamVsTeam, 2,
            QColor("#0E090D"), QColor("#2B0B17"), QColor("#EF4444"), QColor("#FB7185")
        },
        {
            "mg_tvt_violet", "tvt_violet", "Team vs Team — World Cup Neon",
            "Team vs Team", MatchGraphicKind::TeamVsTeam, 3,
            QColor("#0F0624"), QColor("#291052"), QColor("#EC4899"), QColor("#A855F7")
        },

        // 2. Dedicated Scene: Score at the Break (4 design options)
        {
            "mg_break_emerald", "score_break_emerald", "Score at Break — Pitch Emerald",
            "Score at the Break", MatchGraphicKind::ScoreAtBreak, 0,
            QColor("#03130D"), QColor("#0A3020"), QColor("#22C55E"), QColor("#86EFAC")
        },
        {
            "mg_break_gold", "score_break_gold", "Score at Break — Royal Gold",
            "Score at the Break", MatchGraphicKind::ScoreAtBreak, 1,
            QColor("#0B0E24"), QColor("#1D1F4A"), QColor("#F59E0B"), QColor("#FDE68A")
        },
        {
            "mg_break_amber", "score_break_amber", "Score at Break — Sunset Amber",
            "Score at the Break", MatchGraphicKind::ScoreAtBreak, 2,
            QColor("#160E08"), QColor("#331B0B"), QColor("#F97316"), QColor("#FBBF24")
        },
        {
            "mg_break_cyan", "score_break_cyan", "Score at Break — Arctic Glass",
            "Score at the Break", MatchGraphicKind::ScoreAtBreak, 3,
            QColor("#04111F"), QColor("#0C2C47"), QColor("#06B6D4"), QColor("#67E8F9")
        },

        // 3. Dedicated Scene: Match Result (4 design options)
        {
            "mg_result_gold", "match_result_gold", "Match Result — Championship Gold",
            "Match Result", MatchGraphicKind::MatchResult, 1,
            QColor("#0B0E24"), QColor("#1D1F4A"), QColor("#F59E0B"), QColor("#FDE68A")
        },
        {
            "mg_result_emerald", "match_result_emerald", "Match Result — Stadium Emerald",
            "Match Result", MatchGraphicKind::MatchResult, 0,
            QColor("#040B14"), QColor("#09222C"), QColor("#10B981"), QColor("#34D399")
        },
        {
            "mg_result_crimson", "match_result_crimson", "Match Result — Broadcast Crimson",
            "Match Result", MatchGraphicKind::MatchResult, 2,
            QColor("#0E090D"), QColor("#2B0B17"), QColor("#EF4444"), QColor("#FB7185")
        },
        {
            "mg_result_violet", "match_result_violet", "Match Result — World Cup Violet",
            "Match Result", MatchGraphicKind::MatchResult, 3,
            QColor("#0F0624"), QColor("#291052"), QColor("#EC4899"), QColor("#A855F7")
        },

        // 4. Grouped Scene: Match Graphics (all remaining live match scenes)
        {
            "mg_starting_soon", "starting_soon", "Starting Soon — Match Preview",
            "Match Graphics", MatchGraphicKind::StartingSoon, 0,
            QColor("#040B14"), QColor("#0C2338"), QColor("#10B981"), QColor("#38BDF8")
        },
        {
            "mg_toss_result", "toss_result", "Toss Result — Broadcast Gold",
            "Match Graphics", MatchGraphicKind::TossResult, 1,
            QColor("#0B0E24"), QColor("#1D1F4A"), QColor("#F59E0B"), QColor("#FDE68A")
        },
        {
            "mg_playing_xi", "playing_xi", "Playing XI — Team Lineups",
            "Match Graphics", MatchGraphicKind::PlayingXI, 3,
            QColor("#04111F"), QColor("#0C2C47"), QColor("#06B6D4"), QColor("#67E8F9")
        },
        {
            "mg_drinks_break", "drinks_break", "Drinks Break — Live Score",
            "Match Graphics", MatchGraphicKind::DrinksBreak, 0,
            QColor("#03130D"), QColor("#0A3020"), QColor("#22C55E"), QColor("#86EFAC")
        },
        {
            "mg_target_chase", "target_chase", "Target / Run Chase — Neon Violet",
            "Match Graphics", MatchGraphicKind::TargetChase, 3,
            QColor("#0F0624"), QColor("#291052"), QColor("#EC4899"), QColor("#A855F7")
        },
        {
            "mg_rain_delay", "rain_delay_live", "Rain Delay — Live Score (Storm)",
            "Match Graphics", MatchGraphicKind::RainDelayLive, 3,
            QColor("#09111F"), QColor("#182942"), QColor("#38BDF8"), QColor("#93C5FD")
        },
        {
            "mg_full_scorecard", "full_scorecard", "Full Innings Scorecard",
            "Match Graphics", MatchGraphicKind::FullScorecard, 1,
            QColor("#090D1A"), QColor("#141E36"), QColor("#F59E0B"), QColor("#38BDF8")
        },
        {
            "mg_potm", "player_of_match", "Player of the Match — Spotlight",
            "Match Graphics", MatchGraphicKind::PlayerOfTheMatch, 1,
            QColor("#110A1E"), QColor("#2A1548"), QColor("#F59E0B"), QColor("#FDE68A")
        },
    };
    return kSpecs;
}

inline const MatchGraphicSpec* findMatchGraphicByKey(const std::string& key) {
    for (const auto& s : builtInMatchGraphics()) {
        if (s.presetKey == key) return &s;
    }
    return nullptr;
}

class MatchGraphicSource final : public cc::IVideoSource {
public:
    MatchGraphicSource(std::string id, std::string name, std::string presetKey,
                       uint32_t width = 1280, uint32_t height = 720)
        : m_id(std::move(id)),
          m_name(std::move(name)),
          m_presetKey(std::move(presetKey)),
          m_width(width),
          m_height(height) {
        renderGraphic();
    }

    ~MatchGraphicSource() override = default;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    cc::SourceKind kind() const override { return cc::SourceKind::ImageFile; }
    std::string presetKey() const { return m_presetKey; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }

    bool start() override {
        m_running.store(true);
        return true;
    }

    void stop() override {
        m_running.store(false);
    }

    bool isRunning() const override { return m_running.load(); }

    uint64_t frameRevision() const override { return m_revision.load(); }

    void updateMatchData(const LiveMatchGraphicData& data) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_data = data;
        }
        renderGraphic();
    }

    bool latestFrame(cc::VideoFrame& outFrame) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_frame.data.empty()) return false;
        outFrame = m_frame;
        return true;
    }

private:
    static QImage loadBrandLogo() {
        static QImage cached;
        static bool tried = false;
        if (!tried) {
            tried = true;
            const QString appDir = QCoreApplication::applicationDirPath();
            const QStringList candidates = {
                appDir + "/assets/cricket_core_pro_transparent.png",
                "app/assets/cricket_core_pro_transparent.png",
                ":/assets/cricket_core_pro_transparent.png"
            };
            for (const auto& p : candidates) {
                if (QFileInfo::exists(p)) {
                    QImage img(p);
                    if (!img.isNull()) {
                        cached = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                        break;
                    }
                }
            }
        }
        return cached;
    }

    static void drawPill(QPainter& p, const QRectF& rect, const QColor& fill,
                         const QColor& border, const QString& text, const QFont& font,
                         const QColor& textColor) {
        p.setPen(QPen(border, 1.8));
        p.setBrush(fill);
        p.drawRoundedRect(rect, rect.height() * 0.5, rect.height() * 0.5);
        p.setFont(font);
        p.setPen(textColor);
        p.drawText(rect, Qt::AlignCenter, text);
    }

    static void drawCard(QPainter& p, const QRectF& rect, const QColor& fill,
                         const QColor& border, qreal radius = 16.0) {
        p.setPen(QPen(border, 1.6));
        p.setBrush(fill);
        p.drawRoundedRect(rect, radius, radius);
    }

    void drawBackdrop(QPainter& p, int W, int H, const MatchGraphicSpec& spec) {
        QLinearGradient bg(0, 0, W, H);
        bg.setColorAt(0.0, spec.bgTop);
        bg.setColorAt(1.0, spec.bgBottom);
        p.fillRect(0, 0, W, H, bg);

        QRadialGradient glow1(W * 0.25, H * 0.35, W * 0.55);
        QColor g1 = spec.accent;
        g1.setAlpha(46);
        glow1.setColorAt(0.0, g1);
        glow1.setColorAt(1.0, Qt::transparent);
        p.fillRect(0, 0, W, H, glow1);

        QRadialGradient glow2(W * 0.78, H * 0.68, W * 0.48);
        QColor g2 = spec.accentSecondary;
        g2.setAlpha(34);
        glow2.setColorAt(0.0, g2);
        glow2.setColorAt(1.0, Qt::transparent);
        p.fillRect(0, 0, W, H, glow2);

        // Subtle broadcast diagonal accent lines
        p.save();
        QColor lineCol(255, 255, 255, 11);
        p.setPen(QPen(lineCol, 1.5));
        for (int x = -H; x < W + H; x += 64) {
            p.drawLine(x, 0, x + H, H);
        }
        p.restore();

        // Top & bottom accent bars
        QLinearGradient bar(0, 0, W, 0);
        bar.setColorAt(0.0, spec.accent);
        bar.setColorAt(0.5, spec.accentSecondary);
        bar.setColorAt(1.0, spec.accent);
        p.fillRect(0, 0, W, 6, bar);
        p.fillRect(0, H - 6, W, 6, bar);

        // Optional outer gold frame for style 1
        if (spec.themeStyle == 1) {
            QColor frameCol = spec.accent;
            frameCol.setAlpha(130);
            p.setPen(QPen(frameCol, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(24, 24, W - 48, H - 48), 18, 18);
        }

        // Top-right subtle brand watermark
        const QImage logo = loadBrandLogo();
        if (!logo.isNull()) {
            const QImage scaled = logo.scaled(110, 44, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            p.save();
            p.setOpacity(0.85);
            p.drawImage(W - scaled.width() - 42, 34, scaled);
            p.restore();
        }
    }

    void drawHeaderBar(QPainter& p, int W, const MatchGraphicSpec& spec,
                       const QString& badge, const QString& rightMeta) {
        QFont badgeFont("Segoe UI", 13, QFont::Bold);
        badgeFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
        QColor fill = spec.accent;
        fill.setAlpha(45);
        drawPill(p, QRectF(48, 36, 260, 38), fill, spec.accent, badge.toUpper(), badgeFont, spec.accentSecondary);

        if (!rightMeta.isEmpty()) {
            QFont metaFont("Segoe UI", 13, QFont::DemiBold);
            p.setFont(metaFont);
            p.setPen(QColor(215, 226, 240, 210));
            p.drawText(QRectF(330, 36, W - 500, 38), Qt::AlignVCenter | Qt::AlignLeft, rightMeta);
        }
    }

    void drawTeamVsTeam(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, d.matchFormat + "  •  MATCHDAY", d.venue);

        // Two opposing team cards
        const QRectF leftCard(72, 160, 480, 370);
        const QRectF rightCard(W - 552, 160, 480, 370);

        QColor cardBg(10, 18, 32, 195);
        drawCard(p, leftCard, cardBg, d.teamAColor, 22);
        drawCard(p, rightCard, cardBg, d.teamBColor, 22);

        // Team color top strips
        p.setPen(Qt::NoPen);
        p.setBrush(d.teamAColor);
        p.drawRoundedRect(QRectF(leftCard.left() + 24, leftCard.top() + 20, leftCard.width() - 48, 8), 4, 4);
        p.setBrush(d.teamBColor);
        p.drawRoundedRect(QRectF(rightCard.left() + 24, rightCard.top() + 20, rightCard.width() - 48, 8), 4, 4);

        // Team monograms
        QFont monoFont("Segoe UI", 58, QFont::Black);
        p.setFont(monoFont);
        p.setPen(d.teamAColor.lighter(135));
        p.drawText(QRectF(leftCard.left(), leftCard.top() + 70, leftCard.width(), 110), Qt::AlignCenter, d.teamAShort);
        p.setPen(d.teamBColor.lighter(135));
        p.drawText(QRectF(rightCard.left(), rightCard.top() + 70, rightCard.width(), 110), Qt::AlignCenter, d.teamBShort);

        // Full team names
        QFont nameFont("Segoe UI", 26, QFont::Bold);
        p.setFont(nameFont);
        p.setPen(Qt::white);
        p.drawText(QRectF(leftCard.left() + 20, leftCard.top() + 200, leftCard.width() - 40, 80),
                   Qt::AlignCenter | Qt::TextWordWrap, d.teamAName.toUpper());
        p.drawText(QRectF(rightCard.left() + 20, rightCard.top() + 200, rightCard.width() - 40, 80),
                   Qt::AlignCenter | Qt::TextWordWrap, d.teamBName.toUpper());

        // Live scores if available
        QFont subFont("Segoe UI", 18, QFont::DemiBold);
        p.setFont(subFont);
        p.setPen(QColor(210, 225, 240));
        if (d.hasInn1) {
            const QString sA = (d.inn1Team == d.teamAName) ? (d.inn1Score + " (" + d.inn1Overs + ")")
                             : (d.hasInn2 && d.inn2Team == d.teamAName ? (d.inn2Score + " (" + d.inn2Overs + ")") : "");
            const QString sB = (d.inn1Team == d.teamBName) ? (d.inn1Score + " (" + d.inn1Overs + ")")
                             : (d.hasInn2 && d.inn2Team == d.teamBName ? (d.inn2Score + " (" + d.inn2Overs + ")") : "");
            if (!sA.isEmpty()) p.drawText(QRectF(leftCard.left(), leftCard.bottom() - 72, leftCard.width(), 44), Qt::AlignCenter, sA);
            if (!sB.isEmpty()) p.drawText(QRectF(rightCard.left(), rightCard.bottom() - 72, rightCard.width(), 44), Qt::AlignCenter, sB);
        }

        // Center VS medallion
        const QRectF vsRect(W * 0.5 - 64, 280, 128, 128);
        QRadialGradient vsGrad(vsRect.center(), 70);
        vsGrad.setColorAt(0.0, spec.accentSecondary);
        vsGrad.setColorAt(1.0, spec.accent);
        p.setPen(QPen(Qt::white, 3.0));
        p.setBrush(vsGrad);
        p.drawEllipse(vsRect);

        QFont vsFont("Segoe UI", 34, QFont::Black);
        p.setFont(vsFont);
        p.setPen(QColor("#07101C"));
        p.drawText(vsRect, Qt::AlignCenter, "VS");

        // Bottom banner
        QString footer = d.venue.toUpper();
        if (!d.tossWinner.isEmpty()) {
            footer = d.tossWinner.toUpper() + " WON THE TOSS & ELECTED TO " + d.tossDecision.toUpper();
        }
        drawPill(p, QRectF(180, H - 110, W - 360, 52), QColor(12, 22, 38, 210), spec.accent,
                 footer, QFont("Segoe UI", 16, QFont::Bold), Qt::white);
    }

    void drawScoreAtBreak(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "SCORE AT THE BREAK", d.matchTitle + "  •  " + d.matchFormat);

        // Main Score Hero Card
        const QRectF hero(80, 120, W - 160, 270);
        drawCard(p, hero, QColor(8, 16, 28, 210), spec.accent, 22);

        QFont teamFont("Segoe UI", 28, QFont::Bold);
        p.setFont(teamFont);
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(hero.left() + 40, hero.top() + 26, hero.width() - 80, 44),
                   Qt::AlignLeft | Qt::AlignVCenter, d.battingTeam.toUpper());

        QFont bigScore("Segoe UI", 86, QFont::Black);
        p.setFont(bigScore);
        p.setPen(Qt::white);
        p.drawText(QRectF(hero.left() + 40, hero.top() + 78, 560, 120),
                   Qt::AlignLeft | Qt::AlignVCenter, d.currentScore);

        QFont oversFont("Segoe UI", 30, QFont::DemiBold);
        p.setFont(oversFont);
        p.setPen(QColor(200, 218, 238));
        p.drawText(QRectF(hero.left() + 610, hero.top() + 100, hero.width() - 650, 50),
                   Qt::AlignRight | Qt::AlignVCenter, d.currentOvers);
        p.drawText(QRectF(hero.left() + 610, hero.top() + 154, hero.width() - 650, 42),
                   Qt::AlignRight | Qt::AlignVCenter, d.crrText + (d.rrrText.isEmpty() ? "" : ("   •   " + d.rrrText)));

        // Target / Break summary bar inside hero
        const QString breakMsg = !d.targetText.isEmpty() ? d.targetText : "INNINGS BREAK  •  PLAY RESUMES SHORTLY";
        drawPill(p, QRectF(hero.left() + 40, hero.bottom() - 62, hero.width() - 80, 42),
                 QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 48),
                 spec.accent, breakMsg, QFont("Segoe UI", 16, QFont::Bold), Qt::white);

        // Two performer cards below: Top Batters & Top Bowlers
        const QRectF leftBox(80, 420, (W - 190) / 2, 235);
        const QRectF rightBox(leftBox.right() + 30, 420, (W - 190) / 2, 235);
        drawCard(p, leftBox, QColor(8, 16, 28, 195), QColor(255, 255, 255, 35), 16);
        drawCard(p, rightBox, QColor(8, 16, 28, 195), QColor(255, 255, 255, 35), 16);

        QFont secFont("Segoe UI", 15, QFont::Bold);
        p.setFont(secFont);
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(leftBox.left() + 24, leftBox.top() + 16, leftBox.width() - 48, 30), "TOP BATTERS");
        p.drawText(QRectF(rightBox.left() + 24, rightBox.top() + 16, rightBox.width() - 48, 30), "TOP BOWLERS");

        QFont rowFont("Segoe UI", 18, QFont::DemiBold);
        p.setFont(rowFont);
        const QFontMetrics rowFm(rowFont);
        p.setPen(Qt::white);
        for (int i = 0; i < std::min(4, static_cast<int>(d.topBatters.size())); ++i) {
            const QString elided = rowFm.elidedText(d.topBatters[i], Qt::ElideRight, static_cast<int>(leftBox.width() - 48));
            p.drawText(QRectF(leftBox.left() + 24, leftBox.top() + 58 + i * 40, leftBox.width() - 48, 34),
                       Qt::AlignVCenter | Qt::AlignLeft, elided);
        }
        if (d.topBatters.isEmpty()) {
            p.setPen(QColor(170, 185, 205));
            p.drawText(QRectF(leftBox.left() + 24, leftBox.top() + 90, leftBox.width() - 48, 40),
                       "Awaiting live batting figures...");
        }

        p.setPen(Qt::white);
        for (int i = 0; i < std::min(4, static_cast<int>(d.topBowlers.size())); ++i) {
            const QString elided = rowFm.elidedText(d.topBowlers[i], Qt::ElideRight, static_cast<int>(rightBox.width() - 48));
            p.drawText(QRectF(rightBox.left() + 24, rightBox.top() + 58 + i * 40, rightBox.width() - 48, 34),
                       Qt::AlignVCenter | Qt::AlignLeft, elided);
        }
        if (d.topBowlers.isEmpty()) {
            p.setPen(QColor(170, 185, 205));
            p.drawText(QRectF(rightBox.left() + 24, rightBox.top() + 90, rightBox.width() - 48, 40),
                       "Awaiting live bowling figures...");
        }
    }

    void drawMatchResult(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "FULL TIME  •  MATCH RESULT", d.venue);

        const QString headline = !d.resultText.isEmpty() ? d.resultText.toUpper()
                               : (!d.winnerName.isEmpty() ? (d.winnerName.toUpper() + " WINS!")
                                                          : "MATCH COMPLETED");
        QFont resFont("Segoe UI", 42, QFont::Black);
        p.setFont(resFont);
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(60, 118, W - 120, 84), Qt::AlignCenter | Qt::TextWordWrap, headline);

        // Two innings score cards
        const QRectF c1(80, 230, (W - 196) / 2, 230);
        const QRectF c2(c1.right() + 36, 230, (W - 196) / 2, 230);
        drawCard(p, c1, QColor(10, 18, 32, 210), d.teamAColor, 20);
        drawCard(p, c2, QColor(10, 18, 32, 210), d.teamBColor, 20);

        auto drawInnCard = [&](const QRectF& r, const QString& team, const QString& score, const QString& ov) {
            p.setFont(QFont("Segoe UI", 22, QFont::Bold));
            p.setPen(QColor(215, 228, 245));
            p.drawText(QRectF(r.left() + 24, r.top() + 24, r.width() - 48, 38), Qt::AlignCenter, team.toUpper());
            p.setFont(QFont("Segoe UI", 62, QFont::Black));
            p.setPen(Qt::white);
            p.drawText(QRectF(r.left() + 24, r.top() + 78, r.width() - 48, 90), Qt::AlignCenter, score);
            p.setFont(QFont("Segoe UI", 20, QFont::DemiBold));
            p.setPen(spec.accentSecondary);
            p.drawText(QRectF(r.left() + 24, r.bottom() - 52, r.width() - 48, 34), Qt::AlignCenter, ov);
        };

        drawInnCard(c1, d.hasInn1 ? d.inn1Team : d.teamAName, d.hasInn1 ? d.inn1Score : "—", d.hasInn1 ? d.inn1Overs : "1st Innings");
        drawInnCard(c2, d.hasInn2 ? d.inn2Team : d.teamBName, d.hasInn2 ? d.inn2Score : "—", d.hasInn2 ? d.inn2Overs : "2nd Innings");

        // POTM / Thank you footer
        const QString potmBar = !d.potmName.isEmpty()
            ? QString("PLAYER OF THE MATCH:  %1  —  %2").arg(d.potmName.toUpper(), d.potmStats)
            : "THANK YOU FOR WATCHING  •  CRICKETCORE PRO";
        drawPill(p, QRectF(100, H - 150, W - 200, 62), QColor(12, 22, 38, 220), spec.accent,
                 potmBar, QFont("Segoe UI", 18, QFont::Bold), Qt::white);
    }

    void drawStartingSoon(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "STARTING SOON", d.matchFormat + "  •  " + d.venue);
        QFont hFont("Segoe UI", 56, QFont::Black);
        p.setFont(hFont);
        p.setPen(Qt::white);
        p.drawText(QRectF(60, 170, W - 120, 88), Qt::AlignCenter, "COVERAGE STARTS SHORTLY");

        QFont vsFont("Segoe UI", 36, QFont::Bold);
        p.setFont(vsFont);
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(60, 290, W - 120, 64), Qt::AlignCenter,
                   d.teamAName.toUpper() + "   VS   " + d.teamBName.toUpper());

        drawPill(p, QRectF(240, 410, W - 480, 56), QColor(12, 22, 38, 210), spec.accent,
                 d.venue.toUpper() + (d.dateText.isEmpty() ? "" : ("  •  " + d.dateText)),
                 QFont("Segoe UI", 18, QFont::DemiBold), Qt::white);
    }

    void drawTossResult(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "TOSS UPDATE", d.matchTitle);
        const QRectF card(140, 165, W - 280, 380);
        drawCard(p, card, QColor(10, 18, 32, 215), spec.accent, 24);

        const QString winner = d.tossWinner.isEmpty() ? d.teamAName : d.tossWinner;
        const QString decision = d.tossDecision.isEmpty() ? "BAT FIRST" : (d.tossDecision.toUpper() + " FIRST");

        p.setFont(QFont("Segoe UI", 22, QFont::Bold));
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(card.left(), card.top() + 50, card.width(), 40), Qt::AlignCenter, "WON THE TOSS");

        p.setFont(QFont("Segoe UI", 58, QFont::Black));
        p.setPen(Qt::white);
        p.drawText(QRectF(card.left() + 30, card.top() + 110, card.width() - 60, 96), Qt::AlignCenter, winner.toUpper());

        drawPill(p, QRectF(card.left() + 160, card.top() + 240, card.width() - 320, 64),
                 QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 55), spec.accent,
                 "ELECTED TO " + decision, QFont("Segoe UI", 24, QFont::Black), Qt::white);
    }

    void drawPlayingXI(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "PLAYING XI", d.matchTitle + "  •  " + d.matchFormat);
        const QRectF c1(72, 106, (W - 180) / 2, H - 156);
        const QRectF c2(c1.right() + 36, 106, (W - 180) / 2, H - 156);
        drawCard(p, c1, QColor(8, 16, 28, 210), d.teamAColor, 18);
        drawCard(p, c2, QColor(8, 16, 28, 210), d.teamBColor, 18);

        auto drawList = [&](const QRectF& r, const QString& team, const QColor& col, const QStringList& players) {
            p.setFont(QFont("Segoe UI", 22, QFont::Black));
            p.setPen(col.lighter(130));
            p.drawText(QRectF(r.left() + 24, r.top() + 18, r.width() - 48, 38), Qt::AlignLeft | Qt::AlignVCenter, team.toUpper());
            const QFont xiFont("Segoe UI", 16, QFont::DemiBold);
            p.setFont(xiFont);
            const QFontMetrics xiFm(xiFont);
            p.setPen(Qt::white);
            const int count = std::min(11, static_cast<int>(players.size()));
            for (int i = 0; i < count; ++i) {
                const QString line = xiFm.elidedText(QString("%1.  %2").arg(i + 1).arg(players[i]),
                                                     Qt::ElideRight, static_cast<int>(r.width() - 56));
                p.drawText(QRectF(r.left() + 28, r.top() + 68 + i * 42, r.width() - 56, 36),
                           Qt::AlignLeft | Qt::AlignVCenter, line);
            }
            if (count == 0) {
                p.setPen(QColor(170, 185, 205));
                p.drawText(QRectF(r.left() + 28, r.top() + 110, r.width() - 56, 40), "Lineup will populate from active match...");
            }
        };
        drawList(c1, d.teamAName, d.teamAColor, d.teamAPlayers);
        drawList(c2, d.teamBName, d.teamBColor, d.teamBPlayers);
    }

    void drawDrinksOrDelay(QPainter& p, int W, int H, const MatchGraphicSpec& spec,
                           const LiveMatchGraphicData& d, const QString& badge, const QString& title) {
        drawHeaderBar(p, W, spec, badge, d.matchTitle);
        const QRectF card(100, 140, W - 200, 440);
        drawCard(p, card, QColor(8, 16, 28, 215), spec.accent, 22);

        p.setFont(QFont("Segoe UI", 42, QFont::Black));
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(card.left(), card.top() + 34, card.width(), 64), Qt::AlignCenter, title);

        p.setFont(QFont("Segoe UI", 76, QFont::Black));
        p.setPen(Qt::white);
        p.drawText(QRectF(card.left(), card.top() + 120, card.width(), 110), Qt::AlignCenter,
                   d.battingTeam.toUpper() + "  " + d.currentScore);

        p.setFont(QFont("Segoe UI", 24, QFont::DemiBold));
        p.setPen(QColor(200, 218, 238));
        p.drawText(QRectF(card.left(), card.top() + 238, card.width(), 44), Qt::AlignCenter,
                   d.currentOvers + "   •   " + d.crrText + (d.rrrText.isEmpty() ? "" : ("   •   " + d.rrrText)));

        const QString crease = (!d.strikerLine.isEmpty() || !d.nonStrikerLine.isEmpty())
            ? (d.strikerLine + "     |     " + d.nonStrikerLine)
            : (!d.detailLine.isEmpty() ? d.detailLine : "PLAY RESUMES SHORTLY");
        drawPill(p, QRectF(card.left() + 60, card.bottom() - 84, card.width() - 120, 52),
                 QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 42), spec.accent,
                 crease, QFont("Segoe UI", 17, QFont::Bold), Qt::white);
    }

    void drawTargetChase(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "RUN CHASE  •  TARGET", d.matchTitle);
        const QRectF card(110, 150, W - 220, 420);
        drawCard(p, card, QColor(10, 14, 30, 220), spec.accent, 24);

        p.setFont(QFont("Segoe UI", 24, QFont::Bold));
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(card.left(), card.top() + 44, card.width(), 40), Qt::AlignCenter, "2ND INNINGS TARGET");

        const QString big = !d.targetText.isEmpty() ? d.targetText : "TARGET TO BE SET";
        p.setFont(QFont("Segoe UI", 38, QFont::Black));
        p.setPen(Qt::white);
        p.drawText(QRectF(card.left() + 40, card.top() + 130, card.width() - 80, 120),
                   Qt::AlignCenter | Qt::TextWordWrap, big);

        if (d.hasInn1) {
            drawPill(p, QRectF(card.left() + 140, card.bottom() - 96, card.width() - 280, 56),
                     QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 45), spec.accent,
                     "1ST INNINGS:  " + d.inn1Team.toUpper() + "  " + d.inn1Score + " (" + d.inn1Overs + ")",
                     QFont("Segoe UI", 18, QFont::Bold), Qt::white);
        }
    }

    void drawPlayerOfMatch(QPainter& p, int W, int H, const MatchGraphicSpec& spec, const LiveMatchGraphicData& d) {
        drawHeaderBar(p, W, spec, "PLAYER OF THE MATCH", d.matchTitle);
        const QRectF card(140, 150, W - 280, 420);
        drawCard(p, card, QColor(12, 16, 32, 220), spec.accent, 24);

        p.setFont(QFont("Segoe UI", 22, QFont::Bold));
        p.setPen(spec.accentSecondary);
        p.drawText(QRectF(card.left(), card.top() + 48, card.width(), 38), Qt::AlignCenter, "STANDOUT PERFORMANCE");

        p.setFont(QFont("Segoe UI", 58, QFont::Black));
        p.setPen(Qt::white);
        p.drawText(QRectF(card.left() + 30, card.top() + 118, card.width() - 60, 96), Qt::AlignCenter,
                   d.potmName.isEmpty() ? "MATCH MVP" : d.potmName.toUpper());

        drawPill(p, QRectF(card.left() + 90, card.top() + 258, card.width() - 180, 64),
                 QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 52), spec.accent,
                 d.potmStats.isEmpty() ? "CRICKETCORE PRO BROADCAST" : d.potmStats,
                 QFont("Segoe UI", 20, QFont::Bold), Qt::white);
    }

    void renderGraphic() {
        const MatchGraphicSpec* specPtr = findMatchGraphicByKey(m_presetKey);
        const MatchGraphicSpec& spec = specPtr ? *specPtr : builtInMatchGraphics().front();

        LiveMatchGraphicData d;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            d = m_data;
        }

        const int W = static_cast<int>(m_width);
        const int H = static_cast<int>(m_height);
        QImage img(W, H, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);

        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        drawBackdrop(p, W, H, spec);

        switch (spec.kind) {
            case MatchGraphicKind::TeamVsTeam:
                drawTeamVsTeam(p, W, H, spec, d);
                break;
            case MatchGraphicKind::ScoreAtBreak:
            case MatchGraphicKind::FullScorecard:
                drawScoreAtBreak(p, W, H, spec, d);
                break;
            case MatchGraphicKind::MatchResult:
                drawMatchResult(p, W, H, spec, d);
                break;
            case MatchGraphicKind::StartingSoon:
                drawStartingSoon(p, W, H, spec, d);
                break;
            case MatchGraphicKind::TossResult:
                drawTossResult(p, W, H, spec, d);
                break;
            case MatchGraphicKind::PlayingXI:
                drawPlayingXI(p, W, H, spec, d);
                break;
            case MatchGraphicKind::DrinksBreak:
                drawDrinksOrDelay(p, W, H, spec, d, "DRINKS BREAK", "STRATEGIC TIMEOUT");
                break;
            case MatchGraphicKind::RainDelayLive:
                drawDrinksOrDelay(p, W, H, spec, d, "WEATHER / DELAY", "MATCH DELAYED");
                break;
            case MatchGraphicKind::TargetChase:
                drawTargetChase(p, W, H, spec, d);
                break;
            case MatchGraphicKind::PlayerOfTheMatch:
                drawPlayerOfMatch(p, W, H, spec, d);
                break;
        }
        p.end();

        QImage bgra = img.convertToFormat(QImage::Format_ARGB32);
        cc::VideoFrame vf;
        vf.width = m_width;
        vf.height = m_height;
        vf.stride = m_width * 4;
        vf.data.resize(static_cast<size_t>(vf.stride) * vf.height);
        for (uint32_t y = 0; y < m_height; ++y) {
            std::memcpy(vf.data.data() + static_cast<size_t>(y) * vf.stride,
                        bgra.constScanLine(static_cast<int>(y)),
                        vf.stride);
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_frame = std::move(vf);
        }
        m_revision.fetch_add(1);
    }

    std::string m_id;
    std::string m_name;
    std::string m_presetKey;
    uint32_t m_width = 1280;
    uint32_t m_height = 720;
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_revision{1};
    mutable std::mutex m_mutex;
    LiveMatchGraphicData m_data;
    cc::VideoFrame m_frame;
};
