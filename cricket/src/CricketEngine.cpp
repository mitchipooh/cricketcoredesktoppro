#include "cc/CricketEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <set>
#include <sstream>

namespace cc::cricket {

std::string ballTypeToString(BallType t) {
    switch (t) {
        case BallType::Normal: return "Normal";
        case BallType::Wide: return "Wide";
        case BallType::NoBall: return "No Ball";
        case BallType::Bye: return "Bye";
        case BallType::LegBye: return "Leg Bye";
        case BallType::Penalty: return "Penalty";
    }
    return "Normal";
}

BallType ballTypeFromString(const std::string& s) {
    if (s == "Wide") return BallType::Wide;
    if (s == "No Ball") return BallType::NoBall;
    if (s == "Bye") return BallType::Bye;
    if (s == "Leg Bye") return BallType::LegBye;
    if (s == "Penalty") return BallType::Penalty;
    return BallType::Normal;
}

std::string wicketTypeToString(WicketType t) {
    switch (t) {
        case WicketType::None: return "";
        case WicketType::Bowled: return "Bowled";
        case WicketType::Caught: return "Caught";
        case WicketType::CaughtAndBowled: return "Caught & Bowled";
        case WicketType::LBW: return "LBW";
        case WicketType::RunOut: return "Run Out";
        case WicketType::Stumped: return "Stumped";
        case WicketType::HitWicket: return "Hit Wicket";
        case WicketType::ObstructingField: return "Obstructing Field";
        case WicketType::HitBallTwice: return "Hit Ball Twice";
        case WicketType::TimedOut: return "Timed Out";
        case WicketType::RetiredHurt: return "Retired Hurt";
        case WicketType::RetiredOut: return "Retired Out";
        case WicketType::Other: return "Other";
    }
    return "";
}

WicketType wicketTypeFromString(const std::string& s) {
    if (s == "Bowled") return WicketType::Bowled;
    if (s == "Caught") return WicketType::Caught;
    if (s == "Caught & Bowled") return WicketType::CaughtAndBowled;
    if (s == "LBW") return WicketType::LBW;
    if (s == "Run Out") return WicketType::RunOut;
    if (s == "Stumped") return WicketType::Stumped;
    if (s == "Hit Wicket") return WicketType::HitWicket;
    if (s == "Obstructing Field") return WicketType::ObstructingField;
    if (s == "Hit Ball Twice") return WicketType::HitBallTwice;
    if (s == "Timed Out") return WicketType::TimedOut;
    if (s == "Retired Hurt") return WicketType::RetiredHurt;
    if (s == "Retired Out") return WicketType::RetiredOut;
    if (s == "Other") return WicketType::Other;
    return WicketType::None;
}

bool wicketCreditsBowler(WicketType t) {
    switch (t) {
        case WicketType::Bowled:
        case WicketType::Caught:
        case WicketType::CaughtAndBowled:
        case WicketType::LBW:
        case WicketType::Stumped:
        case WicketType::HitWicket:
            return true;
        default:
            return false;
    }
}

std::string BallEvent::shortBadge() const {
    if (isWicket) {
        if (runs > 0) return std::to_string(runs) + "+W";
        if (type == BallType::Wide) return "Wd+W";
        if (type == BallType::NoBall) return "Nb+W";
        return "W";
    }
    switch (type) {
        case BallType::Normal:
            return runs == 0 ? "•" : std::to_string(runs);
        case BallType::Wide:
            return runs > 0 ? ("Wd+" + std::to_string(runs)) : "Wd";
        case BallType::NoBall:
            return runs > 0 ? ("Nb+" + std::to_string(runs)) : "Nb";
        case BallType::Bye:
            return std::to_string(runs) + "B";
        case BallType::LegBye:
            return std::to_string(runs) + "LB";
        case BallType::Penalty:
            return "P+" + std::to_string(totalBallRuns());
    }
    return std::to_string(runs);
}

int OverData::legalBallsCount() const {
    int count = 0;
    for (const auto& b : balls) {
        if (!b.isExtraBall && b.type != BallType::Penalty) {
            ++count;
        }
    }
    return count;
}

int OverData::totalRuns() const {
    int sum = 0;
    for (const auto& b : balls) {
        sum += b.totalBallRuns();
    }
    return sum;
}

int OverData::wicketsCount() const {
    int w = 0;
    for (const auto& b : balls) {
        if (b.isWicket && b.wicketType != WicketType::RetiredHurt) {
            ++w;
        }
    }
    return w;
}

std::string BowlerStat::oversText(int ballsPerOver) const {
    const int bpo = std::max(1, ballsPerOver);
    return std::to_string(legalBalls / bpo) + "." + std::to_string(legalBalls % bpo);
}

double BowlerStat::economy(int ballsPerOver) const {
    if (legalBalls <= 0) return 0.0;
    const double overs = static_cast<double>(legalBalls) / static_cast<double>(std::max(1, ballsPerOver));
    return static_cast<double>(runsConceded) / overs;
}

void CricketEngine::setState(const MatchState& state) {
    m_state = state;
    for (auto& inn : m_state.innings) {
        recomputeInningsTotals(inn);
    }
}

void CricketEngine::initNewMatch(const MatchState& initial, const std::string& strikerId,
                                 const std::string& nonStrikerId, const std::string& openingBowlerId) {
    m_state = initial;
    m_state.status = "Live";
    m_state.playStatus = "Playing";
    m_state.isFreeHit = false;
    m_state.currentInningsIndex = 0;
    m_state.strikerId = strikerId;
    m_state.nonStrikerId = nonStrikerId;
    m_state.bowlerId = openingBowlerId;

    const bool teamABatsFirst =
        (m_state.tossWinnerId == m_state.teamA.id && m_state.tossChoice == "Bat") ||
        (m_state.tossWinnerId == m_state.teamB.id && m_state.tossChoice == "Bowl") ||
        m_state.tossWinnerId.empty();

    InningsData inn1;
    inn1.id = generateId("inn");
    inn1.battingTeamId = teamABatsFirst ? m_state.teamA.id : m_state.teamB.id;
    inn1.bowlingTeamId = teamABatsFirst ? m_state.teamB.id : m_state.teamA.id;
    ensureBattingOrderIncludes(inn1, strikerId);
    ensureBattingOrderIncludes(inn1, nonStrikerId);
    m_state.innings.clear();
    m_state.innings.push_back(std::move(inn1));
    ++m_state.scoreVersion;
}

int CricketEngine::resolveInningsIndex(int inningsIndex) const {
    if (inningsIndex >= 0 && inningsIndex < static_cast<int>(m_state.innings.size())) {
        return inningsIndex;
    }
    if (m_state.currentInningsIndex >= 0 &&
        m_state.currentInningsIndex < static_cast<int>(m_state.innings.size())) {
        return m_state.currentInningsIndex;
    }
    return -1;
}

void CricketEngine::ensureBattingOrderIncludes(InningsData& inn, const std::string& playerId) {
    if (playerId.empty()) return;
    if (std::find(inn.battingOrder.begin(), inn.battingOrder.end(), playerId) == inn.battingOrder.end()) {
        inn.battingOrder.push_back(playerId);
    }
}

void CricketEngine::recomputeInningsTotals(InningsData& inn) {
    int runs = inn.penaltyRuns;
    int wickets = 0;
    for (const auto& ov : inn.overs) {
        for (const auto& b : ov.balls) {
            runs += b.totalBallRuns();
            if (b.isWicket && b.wicketType != WicketType::RetiredHurt) {
                ++wickets;
            }
        }
    }
    inn.totalRuns = runs;
    inn.wickets = wickets;
}

std::string CricketEngine::generateId(const std::string& prefix) const {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return prefix + "_" + std::to_string(ms) + "_" + std::to_string(m_idSeq++);
}

BallResult CricketEngine::recordBall(const BallInput& input) {
    BallResult res;
    const int idx = resolveInningsIndex(-1);
    if (idx < 0) {
        res.error = "No active innings.";
        return res;
    }
    InningsData& inn = m_state.innings[idx];
    if (inn.isCompleted) {
        res.error = "Current innings is already completed.";
        return res;
    }
    if (m_state.strikerId.empty() || m_state.bowlerId.empty()) {
        res.error = "Select striker and bowler before recording a delivery.";
        return res;
    }

    const int bpo = std::max(1, m_state.rules.ballsPerOver);

    // Start a new over if needed
    if (inn.overs.empty() || inn.overs.back().legalBallsCount() >= bpo) {
        OverData ov;
        ov.id = generateId("ov");
        ov.bowlerId = m_state.bowlerId;
        inn.overs.push_back(std::move(ov));
    }
    OverData& curOver = inn.overs.back();
    if (curOver.bowlerId.empty()) curOver.bowlerId = m_state.bowlerId;

    ensureBattingOrderIncludes(inn, m_state.strikerId);
    ensureBattingOrderIncludes(inn, m_state.nonStrikerId);

    BallEvent ev;
    ev.id = generateId("ball");
    ev.batsmanId = m_state.strikerId;
    ev.nonStrikerId = m_state.nonStrikerId;
    ev.bowlerId = m_state.bowlerId;
    ev.prevStrikerId = m_state.strikerId;
    ev.prevNonStrikerId = m_state.nonStrikerId;
    ev.prevBowlerId = m_state.bowlerId;
    ev.prevWasFreeHit = m_state.isFreeHit;
    ev.type = input.type;
    ev.shotLocation = input.shotLocation;
    ev.pitchLocation = input.pitchLocation;
    ev.shotAngle = input.shotAngle;
    ev.shotType = input.shotType;
    ev.footwork = input.footwork;

    // Runs & extras accounting
    if (input.type == BallType::Wide) {
        ev.extras = m_state.rules.simpleExtras ? 2 : std::max(1, m_state.rules.wideRuns);
        ev.runs = std::max(0, input.runs);
        ev.isExtraBall = !m_state.rules.simpleExtras;
    } else if (input.type == BallType::NoBall) {
        ev.extras = m_state.rules.simpleExtras ? 2 : std::max(1, m_state.rules.noBallRuns);
        ev.runs = std::max(0, input.runs);
        ev.isExtraBall = !m_state.rules.simpleExtras;
    } else if (input.type == BallType::Penalty) {
        ev.extras = std::max(1, input.runs > 0 ? input.runs : 5);
        ev.runs = 0;
        ev.isExtraBall = true;
    } else {
        ev.runs = std::max(0, input.runs);
        ev.extras = 0;
        ev.isExtraBall = false;
    }

    // Free hit update: No Ball triggers next ball as Free Hit; legal ball clears it; Wide retains it
    bool nextFreeHit = m_state.isFreeHit;
    if (input.type == BallType::NoBall && m_state.rules.hasFreeHits) {
        nextFreeHit = true;
    } else if (!ev.isExtraBall) {
        nextFreeHit = false;
    }

    // Wicket handling
    ev.isWicket = input.isWicket;
    if (ev.isWicket) {
        ev.wicketType = (input.wicketType != WicketType::None) ? input.wicketType : WicketType::Bowled;
        ev.wicketPlayerId = input.wicketPlayerId.empty() ? m_state.strikerId : input.wicketPlayerId;
        ev.wicketAssistId = input.wicketAssistId;
        ev.wicketAssistName = input.wicketAssistName;
    }

    curOver.balls.push_back(ev);
    recomputeInningsTotals(inn);
    m_state.isFreeHit = nextFreeHit;

    // Auto broadcast event detection
    if (ev.isWicket && ev.wicketType != WicketType::RetiredHurt) {
        res.autoEvent = "WICKET";
    } else if ((ev.type == BallType::Normal || ev.type == BallType::NoBall) && ev.runs == 6) {
        res.autoEvent = "SIX";
    } else if ((ev.type == BallType::Normal || ev.type == BallType::NoBall) && ev.runs == 4) {
        res.autoEvent = "FOUR";
    }

    // Strike rotation on odd runs completed
    if ((ev.runs % 2) == 1) {
        std::swap(m_state.strikerId, m_state.nonStrikerId);
    }

    // Replace dismissed batter (or clear slot if none chosen yet)
    if (ev.isWicket) {
        if (ev.wicketPlayerId == m_state.strikerId) {
            m_state.strikerId = input.nextBatterId;
        } else if (ev.wicketPlayerId == m_state.nonStrikerId) {
            m_state.nonStrikerId = input.nextBatterId;
        }
        if (!input.nextBatterId.empty()) {
            ensureBattingOrderIncludes(inn, input.nextBatterId);
        }
    }

    // End of over check
    if (!ev.isExtraBall && curOver.legalBallsCount() >= bpo) {
        res.overCompleted = true;
        std::swap(m_state.strikerId, m_state.nonStrikerId);
    }

    // Innings completion checks (all out, max overs, or target reached in 2nd innings)
    const int maxWickets = m_state.rules.unlimitedBatters
        ? 999
        : std::max(1, std::min(m_state.rules.maxPlayers, static_cast<int>(battingTeam(idx).players.size())) - 1);
    const int completedOvers = static_cast<int>(inn.overs.size()) - (curOver.legalBallsCount() < bpo ? 1 : 0);
    const bool allOut = inn.wickets >= maxWickets;
    const bool oversDone = (m_state.maxOvers > 0 && completedOvers >= m_state.maxOvers);
    const int target = (idx == 1)
        ? (inn.revisedTarget > 0 ? inn.revisedTarget : (m_state.targetRuns > 0 ? m_state.targetRuns : (m_state.innings[0].totalRuns + 1)))
        : 0;
    const bool targetReached = (idx == 1 && target > 0 && inn.totalRuns >= target);

    if (allOut || oversDone || targetReached) {
        inn.isCompleted = true;
        res.inningsCompleted = true;
        if (idx == 0) {
            m_state.targetRuns = inn.totalRuns + 1;
            m_state.playStatus = "InningsBreak";
        } else {
            evaluateMatchResult();
            res.matchCompleted = true;
        }
    }

    ++m_state.scoreVersion;
    res.ok = true;
    return res;
}

bool CricketEngine::undoLastBall() {
    const int idx = resolveInningsIndex(-1);
    if (idx < 0) return false;
    InningsData& inn = m_state.innings[idx];
    while (!inn.overs.empty() && inn.overs.back().balls.empty()) {
        inn.overs.pop_back();
    }
    if (inn.overs.empty()) return false;

    BallEvent last = inn.overs.back().balls.back();
    inn.overs.back().balls.pop_back();
    if (inn.overs.back().balls.empty()) {
        inn.overs.pop_back();
    }

    if (!last.prevStrikerId.empty()) m_state.strikerId = last.prevStrikerId;
    if (!last.prevNonStrikerId.empty()) m_state.nonStrikerId = last.prevNonStrikerId;
    if (!last.prevBowlerId.empty()) m_state.bowlerId = last.prevBowlerId;
    m_state.isFreeHit = last.prevWasFreeHit;

    inn.isCompleted = false;
    inn.declared = false;
    m_state.status = "Live";
    m_state.playStatus = "Playing";
    m_state.winnerId.clear();
    m_state.resultString.clear();
    recomputeInningsTotals(inn);
    ++m_state.scoreVersion;
    return true;
}

void CricketEngine::swapStrike() {
    std::swap(m_state.strikerId, m_state.nonStrikerId);
    ++m_state.scoreVersion;
}

void CricketEngine::setStriker(const std::string& playerId) {
    m_state.strikerId = playerId;
    const int idx = resolveInningsIndex(-1);
    if (idx >= 0) ensureBattingOrderIncludes(m_state.innings[idx], playerId);
    ++m_state.scoreVersion;
}

void CricketEngine::setNonStriker(const std::string& playerId) {
    m_state.nonStrikerId = playerId;
    const int idx = resolveInningsIndex(-1);
    if (idx >= 0) ensureBattingOrderIncludes(m_state.innings[idx], playerId);
    ++m_state.scoreVersion;
}

void CricketEngine::setBowler(const std::string& playerId) {
    m_state.bowlerId = playerId;
    ++m_state.scoreVersion;
}

void CricketEngine::addPenaltyRuns(int runs) {
    if (runs <= 0) return;
    BallInput bi;
    bi.type = BallType::Penalty;
    bi.runs = runs;
    recordBall(bi);
}

bool CricketEngine::endCurrentInnings(bool declared) {
    const int idx = resolveInningsIndex(-1);
    if (idx < 0) return false;
    InningsData& inn = m_state.innings[idx];
    inn.isCompleted = true;
    inn.declared = declared;
    if (idx == 0) {
        m_state.targetRuns = inn.totalRuns + 1;
        m_state.playStatus = "InningsBreak";
    } else {
        evaluateMatchResult();
    }
    ++m_state.scoreVersion;
    return true;
}

bool CricketEngine::startSecondInnings(const std::string& strikerId, const std::string& nonStrikerId,
                                       const std::string& openingBowlerId, const std::string& forcedBattingTeamId) {
    if (m_state.innings.empty()) return false;
    m_state.innings[0].isCompleted = true;
    m_state.targetRuns = m_state.innings[0].totalRuns + 1;

    InningsData inn2;
    inn2.id = generateId("inn");
    if (!forcedBattingTeamId.empty()) {
        inn2.battingTeamId = forcedBattingTeamId;
        inn2.bowlingTeamId = (forcedBattingTeamId == m_state.teamA.id) ? m_state.teamB.id : m_state.teamA.id;
    } else {
        inn2.battingTeamId = m_state.innings[0].bowlingTeamId;
        inn2.bowlingTeamId = m_state.innings[0].battingTeamId;
    }
    ensureBattingOrderIncludes(inn2, strikerId);
    ensureBattingOrderIncludes(inn2, nonStrikerId);

    if (m_state.innings.size() >= 2) {
        m_state.innings[1] = std::move(inn2);
    } else {
        m_state.innings.push_back(std::move(inn2));
    }
    m_state.currentInningsIndex = 1;
    m_state.strikerId = strikerId;
    m_state.nonStrikerId = nonStrikerId;
    m_state.bowlerId = openingBowlerId;
    m_state.isFreeHit = false;
    m_state.status = "Live";
    m_state.playStatus = "Playing";
    ++m_state.scoreVersion;
    return true;
}

bool CricketEngine::editBall(int inningsIndex, int overIndex, const std::string& ballId,
                             int runs, BallType type, bool isWicket, WicketType wicketType,
                             const std::string& assistName) {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return false;
    auto& inn = m_state.innings[idx];
    if (overIndex < 0 || overIndex >= static_cast<int>(inn.overs.size())) return false;
    auto& ov = inn.overs[overIndex];
    for (auto& b : ov.balls) {
        if (b.id != ballId) continue;
        b.type = type;
        if (type == BallType::Wide) {
            b.extras = m_state.rules.simpleExtras ? 2 : std::max(1, m_state.rules.wideRuns);
            b.runs = std::max(0, runs);
            b.isExtraBall = !m_state.rules.simpleExtras;
        } else if (type == BallType::NoBall) {
            b.extras = m_state.rules.simpleExtras ? 2 : std::max(1, m_state.rules.noBallRuns);
            b.runs = std::max(0, runs);
            b.isExtraBall = !m_state.rules.simpleExtras;
        } else if (type == BallType::Penalty) {
            b.extras = std::max(1, runs > 0 ? runs : 5);
            b.runs = 0;
            b.isExtraBall = true;
        } else {
            b.runs = std::max(0, runs);
            b.extras = 0;
            b.isExtraBall = false;
        }
        b.isWicket = isWicket;
        if (isWicket) {
            b.wicketType = (wicketType != WicketType::None) ? wicketType : WicketType::Bowled;
            if (b.wicketPlayerId.empty()) b.wicketPlayerId = b.batsmanId;
            b.wicketAssistName = assistName;
        } else {
            b.wicketType = WicketType::None;
            b.wicketPlayerId.clear();
            b.wicketAssistName.clear();
            b.wicketAssistId.clear();
        }
        recomputeInningsTotals(inn);
        ++m_state.scoreVersion;
        return true;
    }
    return false;
}

bool CricketEngine::updateOverBowler(int inningsIndex, int overIndex, const std::string& newBowlerId) {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0 || newBowlerId.empty()) return false;
    auto& inn = m_state.innings[idx];
    if (overIndex < 0 || overIndex >= static_cast<int>(inn.overs.size())) return false;
    auto& ov = inn.overs[overIndex];
    ov.bowlerId = newBowlerId;
    for (auto& b : ov.balls) {
        b.bowlerId = newBowlerId;
    }
    if (idx == m_state.currentInningsIndex && overIndex == static_cast<int>(inn.overs.size()) - 1) {
        m_state.bowlerId = newBowlerId;
    }
    ++m_state.scoreVersion;
    return true;
}

bool CricketEngine::setManualInningsScore(int inningsIndex, int targetTotalRuns, int targetWickets) {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return false;
    auto& inn = m_state.innings[idx];
    int ballRuns = 0;
    for (const auto& ov : inn.overs) {
        for (const auto& b : ov.balls) ballRuns += b.totalBallRuns();
    }
    inn.penaltyRuns = targetTotalRuns - ballRuns;
    inn.totalRuns = std::max(0, targetTotalRuns);
    inn.wickets = std::clamp(targetWickets, 0, std::max(1, m_state.rules.maxPlayers));
    ++m_state.scoreVersion;
    return true;
}

void CricketEngine::toggleFreeHit(std::optional<bool> overrideVal) {
    m_state.isFreeHit = overrideVal.has_value() ? *overrideVal : !m_state.isFreeHit;
    ++m_state.scoreVersion;
}

void CricketEngine::updateRules(const MatchRules& newRules, int newMaxOvers) {
    m_state.rules = newRules;
    if (newMaxOvers > 0) m_state.maxOvers = newMaxOvers;
    ++m_state.scoreVersion;
}

void CricketEngine::setRevisedTarget(int revisedTarget) {
    const int idx = resolveInningsIndex(-1);
    if (idx >= 0) {
        m_state.innings[idx].revisedTarget = std::max(0, revisedTarget);
    }
    if (revisedTarget > 0) m_state.targetRuns = revisedTarget;
    ++m_state.scoreVersion;
}

void CricketEngine::pausePlay(const std::string& reason, const std::string& isoTimestamp) {
    m_state.playStatus = "Interrupted";
    MatchEvent ev;
    ev.id = generateId("evt");
    ev.type = "Interruption";
    ev.timestamp = isoTimestamp;
    ev.reason = reason.empty() ? "Play Interrupted" : reason;
    m_state.events.push_back(std::move(ev));
    ++m_state.scoreVersion;
}

void CricketEngine::resumePlay(const std::string& isoTimestamp) {
    m_state.playStatus = "Playing";
    MatchEvent ev;
    ev.id = generateId("evt");
    ev.type = "Resume";
    ev.timestamp = isoTimestamp;
    ev.reason = "Play Resumed";
    m_state.events.push_back(std::move(ev));
    ++m_state.scoreVersion;
}

void CricketEngine::callStumps(const std::string& isoTimestamp) {
    m_state.playStatus = "Stumps";
    MatchEvent ev;
    ev.id = generateId("evt");
    ev.type = "Stumps";
    ev.timestamp = isoTimestamp;
    ev.reason = "Stumps Called";
    m_state.events.push_back(std::move(ev));
    ++m_state.scoreVersion;
}

void CricketEngine::abandonMatch(const std::string& reason, const std::string& isoTimestamp) {
    m_state.status = "Abandoned";
    m_state.playStatus = "Abandoned";
    m_state.isAbandoned = true;
    m_state.abandonedReason = reason.empty() ? "Match Abandoned" : reason;
    m_state.resultString = "Match Abandoned (" + m_state.abandonedReason + ")";
    MatchEvent ev;
    ev.id = generateId("evt");
    ev.type = "End";
    ev.timestamp = isoTimestamp;
    ev.reason = m_state.abandonedReason;
    m_state.events.push_back(std::move(ev));
    ++m_state.scoreVersion;
}

bool CricketEngine::startSuperOver(const std::string& battingTeamId, const std::string& strikerId,
                                   const std::string& nonStrikerId, const std::string& bowlerId) {
    if (battingTeamId.empty()) return false;
    for (auto& inn : m_state.innings) inn.isCompleted = true;

    InningsData so;
    so.id = generateId("inn_so");
    so.battingTeamId = battingTeamId;
    so.bowlingTeamId = (battingTeamId == m_state.teamA.id) ? m_state.teamB.id : m_state.teamA.id;
    ensureBattingOrderIncludes(so, strikerId);
    ensureBattingOrderIncludes(so, nonStrikerId);
    m_state.innings.push_back(std::move(so));
    m_state.currentInningsIndex = static_cast<int>(m_state.innings.size()) - 1;
    m_state.maxOvers = 1;
    m_state.strikerId = strikerId;
    m_state.nonStrikerId = nonStrikerId;
    m_state.bowlerId = bowlerId;
    m_state.isFreeHit = false;
    m_state.status = "Live";
    m_state.playStatus = "Playing";
    m_state.resultString.clear();
    m_state.winnerId.clear();
    ++m_state.scoreVersion;
    return true;
}

PlayerInfo CricketEngine::addPlayerToTeam(const std::string& teamId, const std::string& playerName) {
    PlayerInfo p;
    p.id = generateId("pl");
    p.name = playerName;
    if (teamId == m_state.teamA.id) {
        m_state.teamA.players.push_back(p);
    } else if (teamId == m_state.teamB.id) {
        m_state.teamB.players.push_back(p);
    }
    ++m_state.scoreVersion;
    return p;
}

void CricketEngine::evaluateMatchResult() {
    if (m_state.innings.size() < 2) return;
    const auto& inn1 = m_state.innings[0];
    const auto& inn2 = m_state.innings[1];
    const int target = inn2.revisedTarget > 0 ? inn2.revisedTarget : (inn1.totalRuns + 1);
    const auto& team1 = (inn1.battingTeamId == m_state.teamA.id) ? m_state.teamA : m_state.teamB;
    const auto& team2 = (inn2.battingTeamId == m_state.teamA.id) ? m_state.teamA : m_state.teamB;

    m_state.status = "Completed";
    m_state.playStatus = "Completed";
    if (inn2.totalRuns >= target) {
        const int maxWickets = std::max(1, std::min(m_state.rules.maxPlayers, static_cast<int>(team2.players.size())) - 1);
        const int wkRemaining = std::max(1, maxWickets - inn2.wickets);
        m_state.winnerId = team2.id;
        m_state.resultString = team2.name + " won by " + std::to_string(wkRemaining) +
                               (wkRemaining == 1 ? " wicket" : " wickets");
    } else if (inn2.totalRuns == target - 1) {
        m_state.winnerId.clear();
        m_state.resultString = "Match Tied";
    } else {
        const int margin = (target - 1) - inn2.totalRuns;
        m_state.winnerId = team1.id;
        m_state.resultString = team1.name + " won by " + std::to_string(margin) +
                               (margin == 1 ? " run" : " runs");
    }
}

const TeamInfo& CricketEngine::battingTeam(int inningsIndex) const {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx >= 0 && m_state.innings[idx].battingTeamId == m_state.teamB.id) {
        return m_state.teamB;
    }
    return m_state.teamA;
}

const TeamInfo& CricketEngine::bowlingTeam(int inningsIndex) const {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx >= 0 && m_state.innings[idx].bowlingTeamId == m_state.teamA.id) {
        return m_state.teamA;
    }
    return m_state.teamB;
}

std::string CricketEngine::playerName(const std::string& playerId) const {
    if (playerId.empty()) return {};
    for (const auto& p : m_state.teamA.players) {
        if (p.id == playerId) return p.name;
    }
    for (const auto& p : m_state.teamB.players) {
        if (p.id == playerId) return p.name;
    }
    return playerId;
}

bool CricketEngine::isPlayerOut(const std::string& playerId, int inningsIndex) const {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0 || playerId.empty()) return false;
    for (const auto& ov : m_state.innings[idx].overs) {
        for (const auto& b : ov.balls) {
            if (b.isWicket && b.wicketType != WicketType::RetiredHurt && b.wicketPlayerId == playerId) {
                return true;
            }
        }
    }
    return false;
}

std::vector<PlayerInfo> CricketEngine::availableBatters(int inningsIndex) const {
    std::vector<PlayerInfo> out;
    const auto& team = battingTeam(inningsIndex);
    for (const auto& p : team.players) {
        if (!isPlayerOut(p.id, inningsIndex) && p.id != m_state.strikerId && p.id != m_state.nonStrikerId) {
            out.push_back(p);
        }
    }
    return out;
}

std::vector<PlayerInfo> CricketEngine::availableBowlers(int inningsIndex) const {
    return bowlingTeam(inningsIndex).players;
}

std::string CricketEngine::lastCompletedOverBowlerId(int inningsIndex) const {
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return {};
    const auto& overs = m_state.innings[idx].overs;
    const int bpo = std::max(1, m_state.rules.ballsPerOver);
    if (!overs.empty() && overs.back().legalBallsCount() >= bpo) {
        return overs.back().bowlerId;
    }
    return {};
}

bool CricketEngine::needsNewBowler() const {
    const std::string lastBowler = lastCompletedOverBowlerId(-1);
    return !lastBowler.empty() && lastBowler == m_state.bowlerId;
}

bool CricketEngine::needsNewBatter() const {
    return m_state.strikerId.empty() || m_state.nonStrikerId.empty();
}

InningsSummary CricketEngine::computeInningsSummary(int inningsIndex) const {
    InningsSummary s;
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return s;

    const auto& inn = m_state.innings[idx];
    const int bpo = std::max(1, m_state.rules.ballsPerOver);
    s.totalRuns = inn.totalRuns;
    s.wickets = inn.wickets;
    s.penalties = inn.penaltyRuns;

    int partRuns = 0;
    int partBalls = 0;
    for (const auto& ov : inn.overs) {
        for (const auto& b : ov.balls) {
            if (!b.isExtraBall && b.type != BallType::Penalty) {
                ++s.totalLegalBalls;
                ++partBalls;
            }
            partRuns += b.totalBallRuns();
            switch (b.type) {
                case BallType::Wide: s.wides += b.totalBallRuns(); break;
                case BallType::NoBall: s.noBalls += b.extras; break;
                case BallType::Bye: s.byes += b.runs; break;
                case BallType::LegBye: s.legByes += b.runs; break;
                case BallType::Penalty: s.penalties += b.totalBallRuns(); break;
                case BallType::Normal: break;
            }
            if (b.isWicket && b.wicketType != WicketType::RetiredHurt) {
                partRuns = 0;
                partBalls = 0;
            }
        }
    }

    s.extrasTotal = s.wides + s.noBalls + s.byes + s.legByes + s.penalties;
    s.partnershipRuns = partRuns;
    s.partnershipBalls = partBalls;
    s.completedOvers = s.totalLegalBalls / bpo;
    s.ballsInCurrentOver = s.totalLegalBalls % bpo;
    s.oversText = std::to_string(s.completedOvers) + "." + std::to_string(s.ballsInCurrentOver);
    if (s.totalLegalBalls > 0) {
        s.crr = (static_cast<double>(s.totalRuns) * bpo) / static_cast<double>(s.totalLegalBalls);
    }

    if (!inn.overs.empty()) {
        s.currentOverBalls = inn.overs.back().balls;
    }

    if (idx == 1) {
        s.target = inn.revisedTarget > 0
            ? inn.revisedTarget
            : (m_state.targetRuns > 0 ? m_state.targetRuns : (m_state.innings[0].totalRuns + 1));
        s.runsNeeded = std::max(0, s.target - s.totalRuns);
        const int maxBalls = m_state.maxOvers * bpo;
        s.ballsRemaining = std::max(0, maxBalls - s.totalLegalBalls);
        if (s.ballsRemaining > 0 && s.runsNeeded > 0) {
            s.rrr = (static_cast<double>(s.runsNeeded) * bpo) / static_cast<double>(s.ballsRemaining);
        }
    }
    return s;
}

std::vector<BatterStat> CricketEngine::computeBatterStats(int inningsIndex) const {
    std::vector<BatterStat> result;
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return result;

    const auto& inn = m_state.innings[idx];
    const auto& team = battingTeam(idx);
    std::map<std::string, BatterStat> stats;
    std::vector<std::string> order;

    auto ensure = [&](const std::string& pid) -> BatterStat& {
        auto it = stats.find(pid);
        if (it == stats.end()) {
            BatterStat bs;
            bs.playerId = pid;
            bs.playerName = playerName(pid);
            stats[pid] = bs;
            order.push_back(pid);
        }
        return stats[pid];
    };

    for (const auto& pid : inn.battingOrder) {
        ensure(pid).hasBatted = true;
    }
    if (idx == m_state.currentInningsIndex) {
        if (!m_state.strikerId.empty()) ensure(m_state.strikerId).hasBatted = true;
        if (!m_state.nonStrikerId.empty()) ensure(m_state.nonStrikerId).hasBatted = true;
    }

    for (const auto& ov : inn.overs) {
        for (const auto& b : ov.balls) {
            if (b.batsmanId.empty()) continue;
            auto& bs = ensure(b.batsmanId);
            bs.hasBatted = true;
            if (b.type == BallType::Normal || b.type == BallType::NoBall) {
                bs.runs += b.runs;
                if (b.runs == 4) ++bs.fours;
                if (b.runs == 6) ++bs.sixes;
            }
            if (b.type != BallType::Wide && b.type != BallType::Penalty) {
                ++bs.balls;
            }
            if (b.isWicket) {
                const std::string outId = b.wicketPlayerId.empty() ? b.batsmanId : b.wicketPlayerId;
                auto& outBs = ensure(outId);
                outBs.hasBatted = true;
                if (b.wicketType == WicketType::RetiredHurt) {
                    outBs.isRetiredHurt = true;
                    outBs.dismissalText = "retired hurt";
                } else {
                    outBs.isOut = true;
                    const std::string bName = playerName(b.bowlerId);
                    const std::string fName = !b.wicketAssistName.empty()
                        ? b.wicketAssistName
                        : playerName(b.wicketAssistId);
                    switch (b.wicketType) {
                        case WicketType::Bowled: outBs.dismissalText = "b " + bName; break;
                        case WicketType::LBW: outBs.dismissalText = "lbw b " + bName; break;
                        case WicketType::CaughtAndBowled: outBs.dismissalText = "c & b " + bName; break;
                        case WicketType::Caught:
                            outBs.dismissalText = (fName.empty() ? "c sub b " : ("c " + fName + " b ")) + bName;
                            break;
                        case WicketType::Stumped:
                            outBs.dismissalText = (fName.empty() ? "st wk b " : ("st " + fName + " b ")) + bName;
                            break;
                        case WicketType::RunOut:
                            outBs.dismissalText = fName.empty() ? "run out" : ("run out (" + fName + ")");
                            break;
                        default:
                            outBs.dismissalText = wicketTypeToString(b.wicketType);
                            break;
                    }
                }
            }
        }
    }

    // Add remaining squad members who haven't batted yet
    for (const auto& p : team.players) {
        if (stats.find(p.id) == stats.end()) {
            ensure(p.id);
        }
    }

    result.reserve(order.size());
    for (const auto& pid : order) {
        auto bs = stats[pid];
        if (!bs.isOut && !bs.isRetiredHurt && bs.hasBatted) {
            bs.dismissalText = "not out";
        }
        result.push_back(std::move(bs));
    }
    return result;
}

std::vector<BowlerStat> CricketEngine::computeBowlerStats(int inningsIndex) const {
    std::vector<BowlerStat> result;
    const int idx = resolveInningsIndex(inningsIndex);
    if (idx < 0) return result;

    const auto& inn = m_state.innings[idx];
    const int bpo = std::max(1, m_state.rules.ballsPerOver);
    std::map<std::string, BowlerStat> stats;
    std::vector<std::string> order;

    auto ensure = [&](const std::string& pid) -> BowlerStat& {
        auto it = stats.find(pid);
        if (it == stats.end()) {
            BowlerStat bs;
            bs.playerId = pid;
            bs.playerName = playerName(pid);
            stats[pid] = bs;
            order.push_back(pid);
        }
        return stats[pid];
    };

    for (const auto& ov : inn.overs) {
        int overBowlerRuns = 0;
        int overLegal = 0;
        std::string overBowler = ov.bowlerId;
        for (const auto& b : ov.balls) {
            const std::string bid = !b.bowlerId.empty() ? b.bowlerId : overBowler;
            if (bid.empty()) continue;
            overBowler = bid;
            auto& bs = ensure(bid);
            if (!b.isExtraBall && b.type != BallType::Penalty) {
                ++bs.legalBalls;
                ++overLegal;
            }
            if (b.type == BallType::Normal) {
                bs.runsConceded += b.runs;
                overBowlerRuns += b.runs;
            } else if (b.type == BallType::Wide) {
                bs.runsConceded += b.totalBallRuns();
                overBowlerRuns += b.totalBallRuns();
                ++bs.wides;
            } else if (b.type == BallType::NoBall) {
                bs.runsConceded += b.totalBallRuns();
                overBowlerRuns += b.totalBallRuns();
                ++bs.noBalls;
            }
            if (b.isWicket && wicketCreditsBowler(b.wicketType)) {
                ++bs.wickets;
            }
        }
        if (!overBowler.empty() && overLegal >= bpo && overBowlerRuns == 0) {
            ++ensure(overBowler).maidens;
        }
    }

    if (idx == m_state.currentInningsIndex && !m_state.bowlerId.empty()) {
        ensure(m_state.bowlerId);
    }

    result.reserve(order.size());
    for (const auto& pid : order) {
        result.push_back(stats[pid]);
    }
    return result;
}

std::optional<BatterStat> CricketEngine::batterStatFor(const std::string& playerId, int inningsIndex) const {
    if (playerId.empty()) return std::nullopt;
    for (const auto& b : computeBatterStats(inningsIndex)) {
        if (b.playerId == playerId) return b;
    }
    return std::nullopt;
}

std::optional<BowlerStat> CricketEngine::bowlerStatFor(const std::string& playerId, int inningsIndex) const {
    if (playerId.empty()) return std::nullopt;
    for (const auto& b : computeBowlerStats(inningsIndex)) {
        if (b.playerId == playerId) return b;
    }
    return std::nullopt;
}

} // namespace cc::cricket
