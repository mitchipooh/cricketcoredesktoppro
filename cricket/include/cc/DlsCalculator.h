#pragma once

#include <vector>

namespace cc::cricket {

struct DlsWicketEntry {
    int wicketsLost = 0;
    double resourceRemaining = 0.0;
    double resourceUsed = 0.0;
    int parScore = 0;
    int targetScore = 0;
    double requiredRunRate = 0.0;
};

struct DlsTableRow {
    int oversBowled = 0;
    int oversRemaining = 0;
    std::vector<DlsWicketEntry> wickets; // 0..9
};

class DlsCalculator {
public:
    static double getResource(double oversRemaining, int wicketsLost);
    static int calculateRevisedTarget(int team1Score, double r1, double r2, double g50 = 235.0);
    static int calculateParScore(int team1Score, double r1, double r2Total,
                                 double oversRemaining, int wicketsLost, double g50 = 235.0);
    static std::vector<DlsTableRow> generateParTable(int team1Score, int maxOvers,
                                                     double team1Overs, int team1Wickets,
                                                     int team2MaxOvers, double g50 = 235.0);
};

} // namespace cc::cricket
