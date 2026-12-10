#pragma once

#include "cc/CricketEngine.h"

#include <QWidget>

class QLabel;
class QHBoxLayout;

class MatchAnalysisWidget : public QWidget {
    Q_OBJECT
public:
    explicit MatchAnalysisWidget(QWidget* parent = nullptr);
    void updateFromEngine(const cc::cricket::CricketEngine& engine);

private:
    class ManhattanCanvas;
    class WormCanvas;

    ManhattanCanvas* m_manhattan = nullptr;
    WormCanvas* m_worm = nullptr;
    QLabel* m_phaseSummaryLbl = nullptr;
    QLabel* m_fowSummaryLbl = nullptr;
};

class DigitalScoreboardWindow : public QWidget {
    Q_OBJECT
public:
    explicit DigitalScoreboardWindow(QWidget* parent = nullptr);
    void updateFromEngine(const cc::cricket::CricketEngine& engine);

private:
    QLabel* m_headerLbl = nullptr;
    QLabel* m_scoreLbl = nullptr;
    QLabel* m_oversLbl = nullptr;
    QLabel* m_statusLbl = nullptr;
    QLabel* m_battersLbl = nullptr;
    QLabel* m_bowlerLbl = nullptr;
    QWidget* m_overStrip = nullptr;
};

class TrackerPopoutWindow : public QWidget {
    Q_OBJECT
public:
    explicit TrackerPopoutWindow(QWidget* parent = nullptr);
    void updateFromEngine(const cc::cricket::CricketEngine& engine);

private:
    class SimplePitchView;
    class SimpleWagonView;
    QLabel* m_titleLbl = nullptr;
    SimplePitchView* m_pitch = nullptr;
    SimpleWagonView* m_wagon = nullptr;
};
