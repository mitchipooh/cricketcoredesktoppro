#include "cc/DlsCalculator.h"

#include <algorithm>
#include <cmath>

namespace cc::cricket {

namespace {

constexpr double kResourceTable[51][10] = {
    {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0},
    {4.7, 4.6, 4.5, 4.4, 4.2, 3.9, 3.5, 2.8, 2.2, 1.3},
    {9.3, 9.0, 8.7, 8.4, 8.0, 7.4, 6.5, 5.1, 3.8, 2.2},
    {13.7, 13.2, 12.7, 12.2, 11.5, 10.6, 9.2, 7.1, 5.1, 2.9},
    {18.0, 17.2, 16.5, 15.7, 14.7, 13.5, 11.6, 8.8, 6.3, 3.5},
    {22.1, 21.1, 20.1, 19.0, 17.7, 16.1, 13.7, 10.3, 7.3, 4.0},
    {26.1, 24.8, 23.5, 22.1, 20.5, 18.5, 15.6, 11.6, 8.1, 4.4},
    {29.9, 28.3, 26.7, 25.0, 23.1, 20.7, 17.4, 12.7, 8.8, 4.7},
    {33.5, 31.6, 29.7, 27.7, 25.5, 22.7, 18.9, 13.7, 9.4, 5.0},
    {37.0, 34.8, 32.6, 30.3, 27.7, 24.6, 20.3, 14.6, 10.0, 5.3},
    {40.3, 37.8, 35.3, 32.7, 29.8, 26.3, 21.6, 15.4, 10.4, 5.5},
    {43.5, 40.7, 37.8, 34.9, 31.7, 27.9, 22.8, 16.1, 10.8, 5.7},
    {46.5, 43.4, 40.2, 37.0, 33.5, 29.4, 23.9, 16.8, 11.2, 5.9},
    {49.4, 46.0, 42.5, 39.0, 35.2, 30.8, 24.9, 17.4, 11.5, 6.0},
    {52.2, 48.5, 44.7, 40.9, 36.8, 32.1, 25.9, 17.9, 11.8, 6.2},
    {54.8, 50.8, 46.7, 42.7, 38.3, 33.3, 26.8, 18.4, 12.1, 6.3},
    {57.4, 53.1, 48.7, 44.4, 39.7, 34.4, 27.6, 18.9, 12.4, 6.4},
    {59.8, 55.2, 50.5, 46.0, 41.1, 35.5, 28.4, 19.3, 12.6, 6.5},
    {62.1, 57.2, 52.3, 47.5, 42.3, 36.5, 29.1, 19.7, 12.8, 6.6},
    {64.3, 59.2, 54.0, 48.9, 43.5, 37.4, 29.8, 20.1, 13.0, 6.7},
    {66.4, 61.0, 55.6, 50.3, 44.7, 38.3, 30.4, 20.4, 13.2, 6.8},
    {68.4, 62.8, 57.1, 51.6, 45.8, 39.2, 31.1, 20.8, 13.4, 6.9},
    {70.3, 64.5, 58.6, 52.8, 46.8, 40.0, 31.6, 21.1, 13.5, 7.0},
    {72.2, 66.1, 59.9, 54.0, 47.8, 40.7, 32.2, 21.4, 13.7, 7.0},
    {74.0, 67.6, 61.3, 55.1, 48.7, 41.5, 32.7, 21.7, 13.8, 7.1},
    {75.7, 69.1, 62.5, 56.2, 49.6, 42.1, 33.2, 21.9, 14.0, 7.1},
    {77.3, 70.5, 63.7, 57.2, 50.4, 42.8, 33.6, 22.2, 14.1, 7.2},
    {78.9, 71.8, 64.9, 58.2, 51.2, 43.4, 34.1, 22.4, 14.2, 7.2},
    {80.3, 73.0, 66.0, 59.1, 52.0, 44.0, 34.5, 22.6, 14.3, 7.3},
    {81.8, 74.3, 67.0, 60.0, 52.7, 44.5, 34.9, 22.8, 14.4, 7.3},
    {83.1, 75.4, 68.0, 60.8, 53.4, 45.1, 35.2, 23.0, 14.5, 7.4},
    {84.4, 76.5, 69.0, 61.7, 54.1, 45.6, 35.6, 23.2, 14.6, 7.4},
    {85.7, 77.6, 69.9, 62.4, 54.7, 46.1, 35.9, 23.4, 14.7, 7.5},
    {86.9, 78.6, 70.8, 63.2, 55.4, 46.5, 36.3, 23.6, 14.8, 7.5},
    {88.0, 79.5, 71.6, 63.9, 56.0, 47.0, 36.6, 23.7, 14.9, 7.6},
    {89.1, 80.5, 72.4, 64.6, 56.5, 47.4, 36.9, 23.9, 15.0, 7.6},
    {90.2, 81.3, 73.1, 65.3, 57.1, 47.9, 37.2, 24.0, 15.1, 7.6},
    {91.2, 82.2, 73.9, 65.9, 57.6, 48.3, 37.5, 24.2, 15.2, 7.7},
    {92.1, 83.0, 74.6, 66.5, 58.1, 48.7, 37.8, 24.3, 15.3, 7.7},
    {93.0, 83.7, 75.3, 67.1, 58.6, 49.0, 38.0, 24.5, 15.3, 7.7},
    {93.9, 84.5, 75.9, 67.7, 59.0, 49.4, 38.3, 24.6, 15.4, 7.8},
    {94.7, 85.2, 76.5, 68.2, 59.5, 49.7, 38.5, 24.7, 15.5, 7.8},
    {95.5, 85.9, 77.1, 68.7, 59.9, 50.1, 38.7, 24.8, 15.6, 7.8},
    {96.3, 86.5, 77.7, 69.2, 60.3, 50.4, 39.0, 25.0, 15.6, 7.9},
    {97.0, 87.1, 78.2, 69.7, 60.7, 50.7, 39.2, 25.1, 15.7, 7.9},
    {97.7, 87.7, 78.7, 70.2, 61.0, 51.0, 39.4, 25.2, 15.8, 7.9},
    {98.3, 88.3, 79.2, 70.6, 61.4, 51.3, 39.6, 25.3, 15.8, 8.0},
    {98.9, 88.8, 79.7, 71.0, 61.7, 51.5, 39.8, 25.4, 15.9, 8.0},
    {99.4, 89.3, 80.1, 71.4, 62.0, 51.8, 40.0, 25.5, 16.0, 8.0},
    {99.8, 89.6, 80.5, 71.7, 62.3, 52.0, 40.2, 25.6, 16.0, 8.1},
    {100.0, 89.8, 80.8, 71.9, 62.5, 52.2, 40.3, 25.7, 16.1, 8.1},
};

} // namespace

double DlsCalculator::getResource(double oversRemaining, int wicketsLost) {
    if (oversRemaining <= 0.0 || wicketsLost >= 10) return 0.0;
    const int fullOvers = static_cast<int>(std::floor(oversRemaining));
    const double partOvers = oversRemaining - static_cast<double>(fullOvers);
    const double fraction = std::clamp((partOvers * 10.0) / 6.0, 0.0, 1.0);
    const int row1 = std::clamp(fullOvers, 0, 50);
    const int row2 = std::clamp(fullOvers + 1, 0, 50);
    const int col = std::clamp(wicketsLost, 0, 9);
    const double v1 = kResourceTable[row1][col];
    const double v2 = kResourceTable[row2][col];
    return v1 + (v2 - v1) * fraction;
}

int DlsCalculator::calculateRevisedTarget(int team1Score, double r1, double r2, double g50) {
    if (r1 <= 0.0) return team1Score + 1;
    if (r2 < r1) {
        return static_cast<int>(std::floor(static_cast<double>(team1Score) * (r2 / r1))) + 1;
    }
    if (r2 > r1) {
        return static_cast<int>(std::floor(static_cast<double>(team1Score) + (g50 * (r2 - r1)) / 100.0)) + 1;
    }
    return team1Score + 1;
}

int DlsCalculator::calculateParScore(int team1Score, double r1, double r2Total,
                                     double oversRemaining, int wicketsLost, double g50) {
    if (r1 <= 0.0) return 0;
    const double rCur = getResource(oversRemaining, wicketsLost);
    const double rUsed = std::max(0.0, r2Total - rCur);
    if (r2Total <= r1) {
        return std::max(0, static_cast<int>(std::floor(static_cast<double>(team1Score) * (rUsed / r1))));
    }
    return std::max(0, static_cast<int>(std::floor(static_cast<double>(team1Score) + (g50 * (rUsed - r1)) / 100.0)));
}

std::vector<DlsTableRow> DlsCalculator::generateParTable(int team1Score, int maxOvers,
                                                         double team1Overs, int team1Wickets,
                                                         int team2MaxOvers, double g50) {
    double r1 = getResource(team1Overs, team1Wickets);
    if (r1 <= 0.0) r1 = getResource(static_cast<double>(maxOvers), 0);
    if (r1 <= 0.0) r1 = 100.0;
    double r2Total = getResource(static_cast<double>(team2MaxOvers), 0);
    if (r2Total <= 0.0) r2Total = 100.0;
    const int targetToWin = calculateRevisedTarget(team1Score, r1, r2Total, g50);

    std::vector<DlsTableRow> rows;
    const int totalOv = std::clamp(team2MaxOvers, 1, 50);
    rows.reserve(totalOv);
    for (int over = 1; over <= totalOv; ++over) {
        DlsTableRow row;
        row.oversBowled = over;
        row.oversRemaining = std::max(0, totalOv - over);
        row.wickets.reserve(10);
        for (int w = 0; w <= 9; ++w) {
            DlsWicketEntry e;
            e.wicketsLost = w;
            e.resourceRemaining = getResource(static_cast<double>(row.oversRemaining), w);
            e.resourceUsed = std::max(0.0, r2Total - e.resourceRemaining);
            e.parScore = calculateParScore(team1Score, r1, r2Total, static_cast<double>(row.oversRemaining), w, g50);
            e.targetScore = e.parScore + 1;
            const int runsNeeded = std::max(0, targetToWin - e.parScore);
            e.requiredRunRate = row.oversRemaining > 0
                ? (static_cast<double>(runsNeeded) / static_cast<double>(row.oversRemaining))
                : 0.0;
            row.wickets.push_back(e);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace cc::cricket
