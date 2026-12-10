#include "ScoringAnalyticsWidgets.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

class MatchAnalysisWidget::ManhattanCanvas : public QWidget {
public:
    explicit ManhattanCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(180);
    }

    struct OverBar {
        int runs = 0;
        int wickets = 0;
    };

    void setData(const QString& team1, const std::vector<OverBar>& inn1,
                 const QString& team2, const std::vector<OverBar>& inn2) {
        m_team1 = team1;
        m_inn1 = inn1;
        m_team2 = team2;
        m_inn2 = inn2;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));

        const QRectF plot(42, 28, std::max(40, width() - 56), std::max(40, height() - 54));
        p.setPen(QColor("#e2e8f0"));
        QFont tf = p.font();
        tf.setBold(true);
        tf.setPointSize(9);
        p.setFont(tf);
        p.drawText(QRectF(12, 4, width() - 24, 20), Qt::AlignLeft | Qt::AlignVCenter,
                   QString("MANHATTAN (RUNS / OVER)   ■ %1   ■ %2")
                       .arg(m_team1.isEmpty() ? "Inn 1" : m_team1,
                            m_team2.isEmpty() ? "Inn 2" : m_team2));

        const int maxOvers = std::max<int>({6, static_cast<int>(m_inn1.size()), static_cast<int>(m_inn2.size())});
        int maxRuns = 10;
        for (const auto& b : m_inn1) maxRuns = std::max(maxRuns, b.runs + 2);
        for (const auto& b : m_inn2) maxRuns = std::max(maxRuns, b.runs + 2);

        // Gridlines
        QFont gf = p.font();
        gf.setBold(false);
        gf.setPointSize(8);
        p.setFont(gf);
        for (int i = 0; i <= 4; ++i) {
            const double frac = static_cast<double>(i) / 4.0;
            const double y = plot.bottom() - frac * plot.height();
            p.setPen(QPen(QColor(148, 163, 184, 45), 1.0));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(QColor("#94a3b8"));
            p.drawText(QRectF(2, y - 8, 34, 16), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(static_cast<int>(std::round(frac * maxRuns))));
        }

        const double slotW = plot.width() / static_cast<double>(maxOvers);
        const bool hasTwo = !m_inn2.empty();
        const double barW = std::max(3.0, hasTwo ? slotW * 0.36 : slotW * 0.58);

        for (int ov = 0; ov < maxOvers; ++ov) {
            const double cx = plot.left() + (ov + 0.5) * slotW;
            auto drawBar = [&](const std::vector<OverBar>& data, double xLeft, const QColor& col) {
                if (ov >= static_cast<int>(data.size())) return;
                const double h = (static_cast<double>(data[ov].runs) / static_cast<double>(maxRuns)) * plot.height();
                const QRectF r(xLeft, plot.bottom() - h, barW, std::max(1.0, h));
                p.setPen(Qt::NoPen);
                p.setBrush(col);
                p.drawRoundedRect(r, 2, 2);
                for (int w = 0; w < data[ov].wickets; ++w) {
                    p.setBrush(QColor("#ef4444"));
                    p.setPen(QPen(QColor("#ffffff"), 1.0));
                    p.drawEllipse(QPointF(xLeft + barW * 0.5, r.top() - 6.0 - w * 9.0), 3.8, 3.8);
                }
            };
            if (hasTwo) {
                drawBar(m_inn1, cx - barW - 1.0, QColor("#38bdf8"));
                drawBar(m_inn2, cx + 1.0, QColor("#10b981"));
            } else {
                drawBar(m_inn1, cx - barW * 0.5, QColor("#38bdf8"));
            }

            if (maxOvers <= 20 || (ov + 1) % 2 == 0 || ov == 0) {
                p.setPen(QColor("#94a3b8"));
                p.drawText(QRectF(cx - slotW * 0.5, plot.bottom() + 4, slotW, 16),
                           Qt::AlignCenter, QString::number(ov + 1));
            }
        }
    }

private:
    QString m_team1;
    QString m_team2;
    std::vector<OverBar> m_inn1;
    std::vector<OverBar> m_inn2;
};

class MatchAnalysisWidget::WormCanvas : public QWidget {
public:
    explicit WormCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(180);
    }

    struct WormPoint {
        int over = 0;
        int cumRuns = 0;
        int wickets = 0;
    };

    void setData(const QString& team1, const std::vector<WormPoint>& inn1,
                 const QString& team2, const std::vector<WormPoint>& inn2) {
        m_team1 = team1;
        m_inn1 = inn1;
        m_team2 = team2;
        m_inn2 = inn2;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));

        const QRectF plot(42, 28, std::max(40, width() - 56), std::max(40, height() - 54));
        p.setPen(QColor("#e2e8f0"));
        QFont tf = p.font();
        tf.setBold(true);
        tf.setPointSize(9);
        p.setFont(tf);
        p.drawText(QRectF(12, 4, width() - 24, 20), Qt::AlignLeft | Qt::AlignVCenter,
                   QString("WORM PROGRESSION   — %1 (Blue)   — %2 (Green)")
                       .arg(m_team1.isEmpty() ? "Inn 1" : m_team1,
                            m_team2.isEmpty() ? "Inn 2" : m_team2));

        int maxOver = 6;
        int maxRuns = 30;
        for (const auto& pt : m_inn1) { maxOver = std::max(maxOver, pt.over); maxRuns = std::max(maxRuns, pt.cumRuns + 10); }
        for (const auto& pt : m_inn2) { maxOver = std::max(maxOver, pt.over); maxRuns = std::max(maxRuns, pt.cumRuns + 10); }

        QFont gf = p.font();
        gf.setBold(false);
        gf.setPointSize(8);
        p.setFont(gf);
        for (int i = 0; i <= 4; ++i) {
            const double frac = static_cast<double>(i) / 4.0;
            const double y = plot.bottom() - frac * plot.height();
            p.setPen(QPen(QColor(148, 163, 184, 45), 1.0));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(QColor("#94a3b8"));
            p.drawText(QRectF(2, y - 8, 34, 16), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(static_cast<int>(std::round(frac * maxRuns))));
        }

        auto drawCurve = [&](const std::vector<WormPoint>& pts, const QColor& col) {
            if (pts.empty()) return;
            QPainterPath path;
            path.moveTo(plot.left(), plot.bottom());
            for (const auto& pt : pts) {
                const double x = plot.left() + (static_cast<double>(pt.over) / static_cast<double>(maxOver)) * plot.width();
                const double y = plot.bottom() - (static_cast<double>(pt.cumRuns) / static_cast<double>(maxRuns)) * plot.height();
                path.lineTo(x, y);
            }
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(col, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(path);

            for (const auto& pt : pts) {
                if (pt.wickets <= 0) continue;
                const double x = plot.left() + (static_cast<double>(pt.over) / static_cast<double>(maxOver)) * plot.width();
                const double y = plot.bottom() - (static_cast<double>(pt.cumRuns) / static_cast<double>(maxRuns)) * plot.height();
                p.setBrush(QColor("#ef4444"));
                p.setPen(QPen(QColor("#ffffff"), 1.2));
                p.drawEllipse(QPointF(x, y), 4.2, 4.2);
            }
        };

        drawCurve(m_inn1, QColor("#38bdf8"));
        drawCurve(m_inn2, QColor("#10b981"));
    }

private:
    QString m_team1;
    QString m_team2;
    std::vector<WormPoint> m_inn1;
    std::vector<WormPoint> m_inn2;
};

MatchAnalysisWidget::MatchAnalysisWidget(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->setSpacing(8);

    m_manhattan = new ManhattanCanvas(this);
    m_worm = new WormCanvas(this);
    m_phaseSummaryLbl = new QLabel("Phase Breakdown: --", this);
    m_phaseSummaryLbl->setWordWrap(true);
    m_phaseSummaryLbl->setStyleSheet("background: rgba(255,255,255,0.04); padding: 6px 8px; border-radius: 6px; font-size: 12px;");
    m_fowSummaryLbl = new QLabel("Fall of Wickets: --", this);
    m_fowSummaryLbl->setWordWrap(true);
    m_fowSummaryLbl->setStyleSheet("background: rgba(255,255,255,0.04); padding: 6px 8px; border-radius: 6px; font-size: 12px;");

    lay->addWidget(m_manhattan, 1);
    lay->addWidget(m_worm, 1);
    lay->addWidget(m_phaseSummaryLbl);
    lay->addWidget(m_fowSummaryLbl);
}

void MatchAnalysisWidget::updateFromEngine(const cc::cricket::CricketEngine& engine) {
    const auto& st = engine.state();
    std::vector<ManhattanCanvas::OverBar> m1, m2;
    std::vector<WormCanvas::WormPoint> w1, w2;

    auto extract = [](const cc::cricket::InningsData& inn,
                      std::vector<ManhattanCanvas::OverBar>& mb,
                      std::vector<WormCanvas::WormPoint>& wp) {
        int cum = inn.penaltyRuns;
        for (int i = 0; i < static_cast<int>(inn.overs.size()); ++i) {
            const auto& ov = inn.overs[i];
            const int r = ov.totalRuns();
            const int wk = ov.wicketsCount();
            cum += r;
            mb.push_back({r, wk});
            wp.push_back({i + 1, cum, wk});
        }
    };

    QString t1, t2;
    if (st.innings.size() >= 1) {
        t1 = QString::fromStdString(engine.battingTeam(0).name);
        extract(st.innings[0], m1, w1);
    }
    if (st.innings.size() >= 2) {
        t2 = QString::fromStdString(engine.battingTeam(1).name);
        extract(st.innings[1], m2, w2);
    }
    m_manhattan->setData(t1, m1, t2, m2);
    m_worm->setData(t1, w1, t2, w2);

    // Phase breakdown for active innings (Powerplay 1-6, Middle 7-15, Death 16+)
    const int curIdx = std::clamp(st.currentInningsIndex, 0, std::max(0, static_cast<int>(st.innings.size()) - 1));
    if (curIdx < static_cast<int>(st.innings.size())) {
        const auto& inn = st.innings[curIdx];
        int ppR = 0, ppW = 0, midR = 0, midW = 0, dthR = 0, dthW = 0;
        for (int i = 0; i < static_cast<int>(inn.overs.size()); ++i) {
            const int r = inn.overs[i].totalRuns();
            const int w = inn.overs[i].wicketsCount();
            if (i < 6) { ppR += r; ppW += w; }
            else if (i < 15) { midR += r; midW += w; }
            else { dthR += r; dthW += w; }
        }
        m_phaseSummaryLbl->setText(
            QString("<b>Phase Breakdown (Innings %1):</b>   Powerplay (1–6): %2/%3   •   Middle (7–15): %4/%5   •   Death (16+): %6/%7")
                .arg(curIdx + 1).arg(ppR).arg(ppW).arg(midR).arg(midW).arg(dthR).arg(dthW));

        // Fall of Wickets
        QStringList fowList;
        int runAcc = inn.penaltyRuns;
        int wktAcc = 0;
        int legalAcc = 0;
        const int bpo = std::max(1, st.rules.ballsPerOver);
        for (const auto& ov : inn.overs) {
            for (const auto& b : ov.balls) {
                runAcc += b.totalBallRuns();
                if (!b.isExtraBall && b.type != cc::cricket::BallType::Penalty) ++legalAcc;
                if (b.isWicket && b.wicketType != cc::cricket::WicketType::RetiredHurt) {
                    ++wktAcc;
                    fowList << QString("%1-%2 (%3.%4 ov, %5)")
                                   .arg(wktAcc).arg(runAcc)
                                   .arg(legalAcc / bpo).arg(legalAcc % bpo)
                                   .arg(QString::fromStdString(engine.playerName(
                                       b.wicketPlayerId.empty() ? b.batsmanId : b.wicketPlayerId)));
                }
            }
        }
        m_fowSummaryLbl->setText(fowList.isEmpty()
                                     ? "<b>Fall of Wickets:</b> None yet"
                                     : ("<b>Fall of Wickets:</b> " + fowList.join("  •  ")));
    }
}

// ---------------- DigitalScoreboardWindow ----------------

DigitalScoreboardWindow::DigitalScoreboardWindow(QWidget* parent) : QWidget(parent) {
    setWindowTitle("CricketCore Pro — Digital Stadium Scoreboard");
    resize(980, 440);
    setStyleSheet("background: #070b12; color: #f8fafc;");

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(28, 22, 28, 22);
    lay->setSpacing(12);

    m_headerLbl = new QLabel("CRICKETCORE PRO LIVE SCOREBOARD", this);
    m_headerLbl->setStyleSheet("font-size: 20px; font-weight: 800; color: #38bdf8; letter-spacing: 1px;");
    lay->addWidget(m_headerLbl);

    auto* mid = new QHBoxLayout();
    m_scoreLbl = new QLabel("0/0", this);
    m_scoreLbl->setStyleSheet("font-size: 86px; font-weight: 900; color: #ffffff;");
    m_oversLbl = new QLabel("(0.0 ov)", this);
    m_oversLbl->setStyleSheet("font-size: 34px; font-weight: 700; color: #94a3b8; margin-left: 16px;");
    mid->addWidget(m_scoreLbl);
    mid->addWidget(m_oversLbl);
    mid->addStretch();
    lay->addLayout(mid);

    m_statusLbl = new QLabel("CRR 0.00", this);
    m_statusLbl->setStyleSheet("font-size: 22px; font-weight: 700; color: #10b981;");
    lay->addWidget(m_statusLbl);

    m_battersLbl = new QLabel("Batters: --", this);
    m_battersLbl->setStyleSheet("font-size: 22px; font-weight: 700; color: #e2e8f0;");
    lay->addWidget(m_battersLbl);

    m_bowlerLbl = new QLabel("Bowler: --", this);
    m_bowlerLbl->setStyleSheet("font-size: 20px; font-weight: 700; color: #f59e0b;");
    lay->addWidget(m_bowlerLbl);

    m_overStrip = new QWidget(this);
    auto* stripLay = new QHBoxLayout(m_overStrip);
    stripLay->setContentsMargins(0, 8, 0, 0);
    stripLay->setSpacing(8);
    lay->addWidget(m_overStrip);
    lay->addStretch();
}

void DigitalScoreboardWindow::updateFromEngine(const cc::cricket::CricketEngine& engine) {
    const auto& st = engine.state();
    if (st.id.empty()) return;
    const auto sum = engine.computeInningsSummary();
    m_headerLbl->setText(QString("%1  vs  %2  •  INNINGS %3")
                             .arg(QString::fromStdString(engine.battingTeam().name).toUpper(),
                                  QString::fromStdString(engine.bowlingTeam().name).toUpper())
                             .arg(st.currentInningsIndex + 1));
    m_scoreLbl->setText(QString("%1/%2").arg(sum.totalRuns).arg(sum.wickets));
    m_oversLbl->setText(QString("(%1 / %2 ov)").arg(QString::fromStdString(sum.oversText)).arg(st.maxOvers));

    QString status = QString("CRR %1   •   Partnership %2 (%3)")
                         .arg(sum.crr, 0, 'f', 2).arg(sum.partnershipRuns).arg(sum.partnershipBalls);
    if (st.currentInningsIndex == 1 && sum.target > 0) {
        status = QString("TARGET %1  •  NEED %2 OFF %3  •  RRR %4")
                     .arg(sum.target).arg(sum.runsNeeded).arg(sum.ballsRemaining).arg(sum.rrr, 0, 'f', 2);
    }
    if (st.isFreeHit) status += "   •   ⚡ FREE HIT";
    if (!st.resultString.empty()) status = QString::fromStdString(st.resultString);
    m_statusLbl->setText(status);

    auto fmtB = [&](const std::string& pid, bool striker) {
        if (pid.empty()) return QString("--");
        const QString name = QString::fromStdString(engine.playerName(pid)) + (striker ? "*" : "");
        if (auto bs = engine.batterStatFor(pid)) {
            return QString("%1 %2 (%3)").arg(name).arg(bs->runs).arg(bs->balls);
        }
        return name;
    };
    m_battersLbl->setText(fmtB(st.strikerId, true) + "     |     " + fmtB(st.nonStrikerId, false));

    if (auto bw = engine.bowlerStatFor(st.bowlerId)) {
        m_bowlerLbl->setText(QString("Bowler: %1   %2-%3-%4-%5  (Econ %6)")
                                 .arg(QString::fromStdString(bw->playerName),
                                      QString::fromStdString(bw->oversText(st.rules.ballsPerOver)))
                                 .arg(bw->maidens).arg(bw->runsConceded).arg(bw->wickets)
                                 .arg(bw->economy(st.rules.ballsPerOver), 0, 'f', 2));
    }

    if (auto* lay = qobject_cast<QHBoxLayout*>(m_overStrip->layout())) {
        while (lay->count() > 0) {
            auto* item = lay->takeAt(0);
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        for (const auto& b : sum.currentOverBalls) {
            auto* pill = new QLabel(QString::fromStdString(b.shortBadge()), m_overStrip);
            QString bg = "#334155";
            if (b.isWicket) bg = "#dc2626";
            else if (b.runs == 6) bg = "#d97706";
            else if (b.runs == 4) bg = "#059669";
            pill->setStyleSheet(QString("background: %1; color: #fff; font-size: 18px; font-weight: 900; "
                                        "padding: 6px 14px; border-radius: 14px;").arg(bg));
            lay->addWidget(pill);
        }
        lay->addStretch();
    }
}

// ---------------- TrackerPopoutWindow ----------------

class TrackerPopoutWindow::SimplePitchView : public QWidget {
public:
    explicit SimplePitchView(QWidget* parent = nullptr) : QWidget(parent) {}
    void setBalls(const std::vector<cc::cricket::BallEvent>& balls) { m_balls = balls; update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));
        const double h = std::max(60.0, static_cast<double>(height()) - 32.0);
        const double w = std::min(static_cast<double>(width()) - 40.0, h * 0.48);
        const QRectF pr((width() - w) * 0.5, (height() - h) * 0.5, w, h);
        p.setBrush(QColor("#14532d"));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(rect().adjusted(8, 8, -8, -8), 10, 10);
        p.setBrush(QColor("#d4b483"));
        p.setPen(QPen(QColor("#a18055"), 1.5));
        p.drawRect(pr);
        for (const auto& b : m_balls) {
            if (!b.pitchLocation.valid) continue;
            const QPointF pt(pr.left() + b.pitchLocation.x / 100.0 * pr.width(),
                             pr.top() + b.pitchLocation.y / 100.0 * pr.height());
            QColor col = b.isWicket ? QColor("#ef4444") : (b.runs == 6 ? QColor("#f59e0b") : (b.runs == 4 ? QColor("#10b981") : QColor("#38bdf8")));
            p.setBrush(col);
            p.setPen(QPen(QColor("#0f172a"), 1.0));
            p.drawEllipse(pt, 5.5, 5.5);
        }
    }
private:
    std::vector<cc::cricket::BallEvent> m_balls;
};

class TrackerPopoutWindow::SimpleWagonView : public QWidget {
public:
    explicit SimpleWagonView(QWidget* parent = nullptr) : QWidget(parent) {}
    void setBalls(const std::vector<cc::cricket::BallEvent>& balls) { m_balls = balls; update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));
        const double side = std::max(60.0, static_cast<double>(std::min(width(), height())) - 32.0);
        const QRectF field((width() - side) * 0.5, (height() - side) * 0.5, side, side);
        const QPointF center = field.center();
        p.setBrush(QColor("#166534"));
        p.setPen(QPen(QColor("#e2e8f0"), 2.0));
        p.drawEllipse(field);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 110), 1.2, Qt::DashLine));
        p.drawEllipse(center, side * 0.24, side * 0.24);
        for (const auto& b : m_balls) {
            if (!b.shotLocation.valid) continue;
            const QPointF dst(field.left() + b.shotLocation.x / 100.0 * field.width(),
                              field.top() + b.shotLocation.y / 100.0 * field.height());
            QColor col = b.isWicket ? QColor("#ef4444") : (b.runs == 6 ? QColor("#f59e0b") : (b.runs == 4 ? QColor("#10b981") : QColor("#38bdf8")));
            p.setPen(QPen(col, b.runs >= 4 ? 3.0 : 2.0, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(center, dst);
            p.setBrush(col);
            p.drawEllipse(dst, 4.0, 4.0);
        }
    }
private:
    std::vector<cc::cricket::BallEvent> m_balls;
};

TrackerPopoutWindow::TrackerPopoutWindow(QWidget* parent) : QWidget(parent) {
    setWindowTitle("CricketCore Pro — Live Pitch Map & Wagon Wheel");
    resize(840, 480);
    setStyleSheet("background: #0c1118; color: #f8fafc;");
    auto* lay = new QVBoxLayout(this);
    m_titleLbl = new QLabel("LIVE DELIVERY TRACKER", this);
    m_titleLbl->setStyleSheet("font-size: 15px; font-weight: 800; color: #38bdf8;");
    lay->addWidget(m_titleLbl);
    auto* row = new QHBoxLayout();
    m_pitch = new SimplePitchView(this);
    m_wagon = new SimpleWagonView(this);
    row->addWidget(m_pitch, 2);
    row->addWidget(m_wagon, 3);
    lay->addLayout(row, 1);
}

void TrackerPopoutWindow::updateFromEngine(const cc::cricket::CricketEngine& engine) {
    const auto& st = engine.state();
    std::vector<cc::cricket::BallEvent> balls;
    if (st.currentInningsIndex >= 0 && st.currentInningsIndex < static_cast<int>(st.innings.size())) {
        for (const auto& ov : st.innings[st.currentInningsIndex].overs) {
            for (const auto& b : ov.balls) balls.push_back(b);
        }
    }
    m_titleLbl->setText(QString("LIVE TRACKER — %1 (Innings %2 • %3 deliveries)")
                            .arg(QString::fromStdString(engine.battingTeam().name))
                            .arg(st.currentInningsIndex + 1)
                            .arg(balls.size()));
    m_pitch->setBalls(balls);
    m_wagon->setBalls(balls);
}
