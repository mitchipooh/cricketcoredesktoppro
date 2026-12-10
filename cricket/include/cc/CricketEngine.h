#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cc::cricket {

enum class BallType {
    Normal,
    Wide,
    NoBall,
    Bye,
    LegBye,
    Penalty
};

enum class WicketType {
    None,
    Bowled,
    Caught,
    CaughtAndBowled,
    LBW,
    RunOut,
    Stumped,
    HitWicket,
    ObstructingField,
    HitBallTwice,
    TimedOut,
    RetiredHurt,
    RetiredOut,
    Other
};

std::string ballTypeToString(BallType t);
BallType ballTypeFromString(const std::string& s);
std::string wicketTypeToString(WicketType t);
WicketType wicketTypeFromString(const std::string& s);
bool wicketCreditsBowler(WicketType t);

struct Point2D {
    double x = 0.0;
    double y = 0.0;
    bool valid = false;
};

struct PlayerInfo {
    std::string id;
    std::string name;
    std::string role;
    bool isWicketKeeper = false;
};

struct TeamInfo {
    std::string id;
    std::string name;
    std::string shortName;
    std::string color;
    std::vector<PlayerInfo> players;
};

struct BallEvent {
    std::string id;
    std::string batsmanId;
    std::string nonStrikerId;
    std::string bowlerId;
    int runs = 0;         // Runs scored off the bat (or byes/leg-byes/overthrows when non-normal)
    int extras = 0;       // Extra penalty runs (e.g. 1 for wide/noball, 5 for penalty)
    BallType type = BallType::Normal;
    bool isWicket = false;
    WicketType wicketType = WicketType::None;
    std::string wicketPlayerId;
    std::string wicketAssistId;
    std::string wicketAssistName;
    bool isExtraBall = false; // true for Wide/NoBall when rebowled
    std::string prevStrikerId;
    std::string prevNonStrikerId;
    std::string prevBowlerId;
    bool prevWasFreeHit = false;
    Point2D shotLocation;
    Point2D pitchLocation;
    double shotAngle = -1.0;
    std::string shotType;
    std::string footwork;

    int totalBallRuns() const { return runs + extras; }
    std::string shortBadge() const;
};

struct OverData {
    std::string id;
    std::string bowlerId;
    std::vector<BallEvent> balls;

    int legalBallsCount() const;
    int totalRuns() const;
    int wicketsCount() const;
};

struct InningsData {
    std::string id;
    std::string battingTeamId;
    std::string bowlingTeamId;
    std::vector<OverData> overs;
    std::vector<std::string> battingOrder;
    int wickets = 0;
    int totalRuns = 0;
    int penaltyRuns = 0;
    bool isCompleted = false;
    bool declared = false;
    int revisedTarget = 0;
};

struct MatchEvent {
    std::string id;
    std::string type;      // "Start", "Interruption", "Resume", "Stumps", "End"
    std::string timestamp; // ISO timestamp
    std::string reason;
};

struct MatchRules {
    int ballsPerOver = 6;
    int maxPlayers = 11;
    bool unlimitedBatters = false;
    int maxOversPerBowler = 0; // 0 = unlimited
    bool hasFreeHits = true;
    bool simpleExtras = false; // If true: Wide/NoBall = 2 runs, not rebowled
    int wideRuns = 1;
    int noBallRuns = 1;
    int allottedInningsMinutes = 85;
    std::string teamACaptainId;
    std::string teamBCaptainId;
    std::string teamAWicketKeeperId;
    std::string teamBWicketKeeperId;
};

struct MatchState {
    std::string id;
    std::string type = "T20"; // T20, ODI, Test, Custom
    int maxOvers = 20;
    TeamInfo teamA;
    TeamInfo teamB;
    std::string tossWinnerId;
    std::string tossChoice = "Bat"; // "Bat" or "Bowl"
    std::string strikerId;
    std::string nonStrikerId;
    std::string bowlerId;
    std::vector<InningsData> innings;
    int currentInningsIndex = 0;
    std::string status = "Live"; // Setup, Live, Completed, Abandoned, Upcoming
    std::string playStatus = "Playing"; // Playing, Interrupted, Stumps, InningsBreak, Completed, Abandoned
    std::string winnerId;
    std::string resultString;
    std::string abandonedReason;
    std::string venue;
    std::string date;
    bool isFreeHit = false;
    bool isAbandoned = false;
    int targetRuns = 0;
    int scoreVersion = 0;
    std::string scoreToken;
    std::string activeScorerId;
    std::string activeScorerName;
    std::string activeScorerSession;
    std::vector<MatchEvent> events;
    MatchRules rules;
};

struct BallInput {
    int runs = 0;
    BallType type = BallType::Normal;
    bool isWicket = false;
    WicketType wicketType = WicketType::None;
    std::string wicketPlayerId;    // Defaults to striker if empty
    std::string wicketAssistId;
    std::string wicketAssistName;
    std::string nextBatterId;      // Optional incoming batter after wicket
    Point2D shotLocation;
    Point2D pitchLocation;
    double shotAngle = -1.0;
    std::string shotType;
    std::string footwork;
};

struct BallResult {
    bool ok = false;
    std::string error;
    bool overCompleted = false;
    bool inningsCompleted = false;
    bool matchCompleted = false;
    std::string autoEvent; // "FOUR", "SIX", "WICKET", or ""
};

struct BatterStat {
    std::string playerId;
    std::string playerName;
    int runs = 0;
    int balls = 0;
    int fours = 0;
    int sixes = 0;
    bool isOut = false;
    bool isRetiredHurt = false;
    bool hasBatted = false;
    std::string dismissalText;
    double strikeRate() const { return balls > 0 ? (runs * 100.0 / balls) : 0.0; }
};

struct BowlerStat {
    std::string playerId;
    std::string playerName;
    int legalBalls = 0;
    int maidens = 0;
    int runsConceded = 0;
    int wickets = 0;
    int wides = 0;
    int noBalls = 0;
    std::string oversText(int ballsPerOver = 6) const;
    double economy(int ballsPerOver = 6) const;
};

struct InningsSummary {
    int totalRuns = 0;
    int wickets = 0;
    int totalLegalBalls = 0;
    int completedOvers = 0;
    int ballsInCurrentOver = 0;
    std::string oversText = "0.0";
    double crr = 0.0;
    double rrr = 0.0;
    int target = 0;
    int runsNeeded = 0;
    int ballsRemaining = 0;
    int extrasTotal = 0;
    int wides = 0;
    int noBalls = 0;
    int byes = 0;
    int legByes = 0;
    int penalties = 0;
    int partnershipRuns = 0;
    int partnershipBalls = 0;
    std::vector<BallEvent> currentOverBalls;
};

class CricketEngine {
public:
    CricketEngine() = default;

    void setState(const MatchState& state);
    const MatchState& state() const { return m_state; }
    MatchState& mutableState() { return m_state; }

    // Setup helpers
    void initNewMatch(const MatchState& initial, const std::string& strikerId,
                      const std::string& nonStrikerId, const std::string& openingBowlerId);

    // Core scoring actions
    BallResult recordBall(const BallInput& input);
    bool undoLastBall();
    void swapStrike();
    void setStriker(const std::string& playerId);
    void setNonStriker(const std::string& playerId);
    void setBowler(const std::string& playerId);
    void addPenaltyRuns(int runs);
    bool endCurrentInnings(bool declared = false);
    bool startSecondInnings(const std::string& strikerId, const std::string& nonStrikerId,
                            const std::string& openingBowlerId, const std::string& forcedBattingTeamId = {});

    // Batch 1: Retroactive Editing, Rules, Delays, Super Over & Mid-Match Roster
    bool editBall(int inningsIndex, int overIndex, const std::string& ballId,
                  int runs, BallType type, bool isWicket, WicketType wicketType,
                  const std::string& assistName);
    bool updateOverBowler(int inningsIndex, int overIndex, const std::string& newBowlerId);
    bool setManualInningsScore(int inningsIndex, int targetTotalRuns, int targetWickets);
    void toggleFreeHit(std::optional<bool> overrideVal = std::nullopt);
    void updateRules(const MatchRules& newRules, int newMaxOvers);
    void setRevisedTarget(int revisedTarget);
    void pausePlay(const std::string& reason, const std::string& isoTimestamp);
    void resumePlay(const std::string& isoTimestamp);
    void callStumps(const std::string& isoTimestamp);
    void abandonMatch(const std::string& reason, const std::string& isoTimestamp);
    bool startSuperOver(const std::string& battingTeamId, const std::string& strikerId,
                        const std::string& nonStrikerId, const std::string& bowlerId);
    PlayerInfo addPlayerToTeam(const std::string& teamId, const std::string& playerName);

    // Query & Statistics
    const TeamInfo& battingTeam(int inningsIndex = -1) const;
    const TeamInfo& bowlingTeam(int inningsIndex = -1) const;
    std::string playerName(const std::string& playerId) const;
    bool isPlayerOut(const std::string& playerId, int inningsIndex = -1) const;
    std::vector<PlayerInfo> availableBatters(int inningsIndex = -1) const;
    std::vector<PlayerInfo> availableBowlers(int inningsIndex = -1) const;
    std::string lastCompletedOverBowlerId(int inningsIndex = -1) const;
    bool needsNewBowler() const;
    bool needsNewBatter() const;

    InningsSummary computeInningsSummary(int inningsIndex = -1) const;
    std::vector<BatterStat> computeBatterStats(int inningsIndex = -1) const;
    std::vector<BowlerStat> computeBowlerStats(int inningsIndex = -1) const;
    std::optional<BatterStat> batterStatFor(const std::string& playerId, int inningsIndex = -1) const;
    std::optional<BowlerStat> bowlerStatFor(const std::string& playerId, int inningsIndex = -1) const;

private:
    int resolveInningsIndex(int inningsIndex) const;
    void ensureBattingOrderIncludes(InningsData& inn, const std::string& playerId);
    void recomputeInningsTotals(InningsData& inn);
    void evaluateMatchResult();
    std::string generateId(const std::string& prefix) const;

    MatchState m_state;
    mutable uint64_t m_idSeq = 1;
};

} // namespace cc::cricket
