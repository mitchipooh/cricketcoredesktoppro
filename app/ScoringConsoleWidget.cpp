#include "ScoringConsoleWidget.h"
#include "ScoringAnalyticsWidgets.h"
#include "cc/DlsCalculator.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

class WagonWheelCanvas : public QWidget {
    Q_OBJECT
public:
    explicit WagonWheelCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(280, 280);
        setCursor(Qt::CrossCursor);
    }

    void setBalls(const std::vector<cc::cricket::BallEvent>& balls) {
        m_balls = balls;
        update();
    }

    void setPendingPoint(const cc::cricket::Point2D& pt) {
        m_pending = pt;
        update();
    }

signals:
    void shotSelected(double nx, double ny);

protected:
    void mousePressEvent(QMouseEvent* event) override {
        const QRectF field = fieldRect();
        if (field.width() <= 10.0) return;
        const double nx = std::clamp((event->position().x() - field.left()) / field.width() * 100.0, 0.0, 100.0);
        const double ny = std::clamp((event->position().y() - field.top()) / field.height() * 100.0, 0.0, 100.0);
        m_pending = {nx, ny, true};
        emit shotSelected(nx, ny);
        update();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));

        const QRectF field = fieldRect();
        const QPointF center = field.center();
        const double r = field.width() * 0.5;

        // Outfield grass gradient
        QRadialGradient grad(center, r);
        grad.setColorAt(0.0, QColor("#1f6b3a"));
        grad.setColorAt(0.85, QColor("#15502a"));
        grad.setColorAt(1.0, QColor("#0d361c"));
        p.setBrush(grad);
        p.setPen(QPen(QColor("#e2e8f0"), 2.0));
        p.drawEllipse(field);

        // 30-yard circle
        const double innerR = r * 0.48;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 115), 1.2, Qt::DashLine));
        p.drawEllipse(center, innerR, innerR);

        // Pitch rectangle
        const QRectF pitch(center.x() - r * 0.055, center.y() - r * 0.16, r * 0.11, r * 0.32);
        p.setBrush(QColor("#d4b483"));
        p.setPen(QPen(QColor("#8c6d46"), 1.0));
        p.drawRect(pitch);

        // Draw recorded shot rays
        for (const auto& b : m_balls) {
            if (!b.shotLocation.valid) continue;
            const QPointF dst(
                field.left() + (b.shotLocation.x / 100.0) * field.width(),
                field.top() + (b.shotLocation.y / 100.0) * field.height());
            QColor col("#38bdf8");
            double width = 2.0;
            if (b.isWicket) {
                col = QColor("#ef4444");
                width = 2.5;
            } else if (b.runs == 6) {
                col = QColor("#f59e0b");
                width = 3.0;
            } else if (b.runs == 4) {
                col = QColor("#10b981");
                width = 2.6;
            }
            p.setPen(QPen(col, width, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(center, dst);
            p.setBrush(col);
            p.drawEllipse(dst, 3.5, 3.5);
        }

        // Draw pending selected target
        if (m_pending.valid) {
            const QPointF dst(
                field.left() + (m_pending.x / 100.0) * field.width(),
                field.top() + (m_pending.y / 100.0) * field.height());
            p.setPen(QPen(QColor("#ffffff"), 1.8, Qt::DotLine));
            p.drawLine(center, dst);
            p.setBrush(QColor("#ffffff"));
            p.drawEllipse(dst, 5.0, 5.0);
        }
    }

private:
    QRectF fieldRect() const {
        const double side = std::max(40.0, static_cast<double>(std::min(width(), height())) - 28.0);
        return QRectF((width() - side) * 0.5, (height() - side) * 0.5, side, side);
    }

    std::vector<cc::cricket::BallEvent> m_balls;
    cc::cricket::Point2D m_pending;
};

class PitchMapCanvas : public QWidget {
    Q_OBJECT
public:
    explicit PitchMapCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(180, 280);
        setCursor(Qt::CrossCursor);
    }

    void setBalls(const std::vector<cc::cricket::BallEvent>& balls) {
        m_balls = balls;
        update();
    }

    void setPendingPoint(const cc::cricket::Point2D& pt) {
        m_pending = pt;
        update();
    }

signals:
    void pitchSelected(double nx, double ny);

protected:
    void mousePressEvent(QMouseEvent* event) override {
        const QRectF pr = pitchRect();
        if (pr.width() <= 10.0 || pr.height() <= 10.0) return;
        const double nx = std::clamp((event->position().x() - pr.left()) / pr.width() * 100.0, 0.0, 100.0);
        const double ny = std::clamp((event->position().y() - pr.top()) / pr.height() * 100.0, 0.0, 100.0);
        m_pending = {nx, ny, true};
        emit pitchSelected(nx, ny);
        update();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor("#0c1118"));

        const QRectF pr = pitchRect();
        // Turf surround
        p.setBrush(QColor("#14532d"));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(rect().adjusted(6, 6, -6, -6), 8, 8);

        // Pitch strip
        p.setBrush(QColor("#d4b483"));
        p.setPen(QPen(QColor("#a18055"), 1.5));
        p.drawRect(pr);

        // Length zone horizontal bands (Yorker, Full, Good, Short)
        struct Zone { double y0; double y1; const char* name; QColor tint; };
        const Zone zones[] = {
            {0.00, 0.16, "YORKER", QColor(239, 68, 68, 45)},
            {0.16, 0.36, "FULL",   QColor(16, 185, 129, 40)},
            {0.36, 0.62, "GOOD",   QColor(56, 189, 248, 40)},
            {0.62, 0.88, "SHORT",  QColor(245, 158, 11, 40)},
        };
        QFont zf = p.font();
        zf.setPointSize(7);
        zf.setBold(true);
        p.setFont(zf);
        for (const auto& z : zones) {
            const QRectF zr(pr.left(), pr.top() + z.y0 * pr.height(), pr.width(), (z.y1 - z.y0) * pr.height());
            p.fillRect(zr, z.tint);
            p.setPen(QPen(QColor(255, 255, 255, 90), 1.0, Qt::DashLine));
            p.drawLine(QPointF(pr.left(), zr.bottom()), QPointF(pr.right(), zr.bottom()));
            p.setPen(QColor(15, 23, 42, 180));
            p.drawText(zr.adjusted(4, 2, -4, -2), Qt::AlignRight | Qt::AlignTop, z.name);
        }

        // Line guides (Off / Middle / Leg stump lines)
        p.setPen(QPen(QColor(255, 255, 255, 110), 1.0, Qt::DotLine));
        p.drawLine(QPointF(pr.left() + pr.width() * 0.35, pr.top()), QPointF(pr.left() + pr.width() * 0.35, pr.bottom()));
        p.drawLine(QPointF(pr.left() + pr.width() * 0.50, pr.top()), QPointF(pr.left() + pr.width() * 0.50, pr.bottom()));
        p.drawLine(QPointF(pr.left() + pr.width() * 0.65, pr.top()), QPointF(pr.left() + pr.width() * 0.65, pr.bottom()));

        // Popping crease & stumps at batter end (top) and bowler end (bottom)
        p.setPen(QPen(QColor("#ffffff"), 2.0));
        p.drawLine(QPointF(pr.left(), pr.top() + pr.height() * 0.09), QPointF(pr.right(), pr.top() + pr.height() * 0.09));
        p.drawLine(QPointF(pr.left(), pr.bottom() - pr.height() * 0.08), QPointF(pr.right(), pr.bottom() - pr.height() * 0.08));

        // Plotted deliveries
        for (const auto& b : m_balls) {
            if (!b.pitchLocation.valid) continue;
            const QPointF pt(
                pr.left() + (b.pitchLocation.x / 100.0) * pr.width(),
                pr.top() + (b.pitchLocation.y / 100.0) * pr.height());
            QColor col("#38bdf8");
            if (b.isWicket) col = QColor("#ef4444");
            else if (b.runs == 6) col = QColor("#f59e0b");
            else if (b.runs == 4) col = QColor("#10b981");
            else if (b.runs == 0) col = QColor("#cbd5e1");
            p.setPen(QPen(QColor("#0f172a"), 1.0));
            p.setBrush(col);
            p.drawEllipse(pt, 4.5, 4.5);
        }

        // Pending bounce point
        if (m_pending.valid) {
            const QPointF pt(
                pr.left() + (m_pending.x / 100.0) * pr.width(),
                pr.top() + (m_pending.y / 100.0) * pr.height());
            p.setPen(QPen(QColor("#ffffff"), 2.0));
            p.setBrush(QColor("#ec4899"));
            p.drawEllipse(pt, 5.5, 5.5);
        }
    }

private:
    QRectF pitchRect() const {
        const double h = std::max(60.0, static_cast<double>(height()) - 28.0);
        const double w = std::min(static_cast<double>(width()) - 36.0, h * 0.48);
        return QRectF((width() - w) * 0.5, (height() - h) * 0.5, w, h);
    }

    std::vector<cc::cricket::BallEvent> m_balls;
    cc::cricket::Point2D m_pending;
};

#include "ScoringConsoleWidget.moc"

namespace {

QString offlineMatchesDir() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) base = ".";
    QDir dir(base + "/offline_matches");
    dir.mkpath(".");
    return dir.absolutePath();
}

QFrame* makeCard(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setObjectName("scoringCard");
    f->setStyleSheet(
        "#scoringCard { background: rgba(255,255,255,0.035); border: 1px solid rgba(148,163,184,0.18); "
        "border-radius: 8px; }");
    return f;
}

} // namespace

ScoringConsoleWidget::ScoringConsoleWidget(PocketBaseSession* pb, QWidget* parent)
    : QWidget(parent), m_pb(pb) {
    m_desktopSessionId = "desktop_" + QString::number(QDateTime::currentMSecsSinceEpoch());
    setupUi();
    m_inningsClockTimer.setInterval(1000);
    connect(&m_inningsClockTimer, &QTimer::timeout, this, [this]() {
        const auto& st = m_engine.state();
        if (!st.id.empty() && st.status == "Live" && st.playStatus == "Playing") {
            ++m_inningsElapsedSec;
        }
        if (m_inningsTimerLbl) {
            const int mins = m_inningsElapsedSec / 60;
            const int secs = m_inningsElapsedSec % 60;
            const int allotted = std::max(1, st.rules.allottedInningsMinutes);
            m_inningsTimerLbl->setText(QString("⏱ %1:%2 / %3m")
                                           .arg(mins, 2, 10, QChar('0'))
                                           .arg(secs, 2, 10, QChar('0'))
                                           .arg(allotted));
            m_inningsTimerLbl->setStyleSheet(
                mins >= allotted
                    ? "color: #ef4444; font-weight: 800; padding: 2px 6px;"
                    : "color: #94a3b8; font-weight: 700; padding: 2px 6px;");
        }
    });
    m_inningsClockTimer.start();
    refreshAllViews();
}

void ScoringConsoleWidget::setupUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(8);

    // 1. Top Match Bar
    auto* topBar = new QHBoxLayout();
    topBar->setSpacing(8);
    auto* matchLbl = new QLabel("Active Match:", this);
    matchLbl->setStyleSheet("font-weight: 700;");
    m_matchCombo = new QComboBox(this);
    m_matchCombo->setMinimumWidth(340);
    m_matchCombo->addItem("Select a live PocketBase match or create a new match...", "");
    m_refreshBtn = new QPushButton("↻ Refresh", this);
    m_newMatchBtn = new QPushButton("+ New Match", this);
    m_newMatchBtn->setStyleSheet("background: #0ea5e9; color: #fff; font-weight: 700; padding: 5px 12px; border-radius: 5px;");

    m_scorerLockBtn = new QPushButton("🔓 Scorer Session", this);
    m_scorerLockBtn->setToolTip("Manage Multi-Scorer Lock & Handover");
    m_scorerLockBtn->setStyleSheet("font-weight: 700; padding: 4px 10px; border-radius: 5px; background: rgba(148,163,184,0.16); border: 1px solid rgba(148,163,184,0.3);");
    connect(m_scorerLockBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openScorerHandoverDialog);

    m_shareBtn = new QPushButton("🔗 Share ▾", this);
    m_shareBtn->setStyleSheet("font-weight: 700; padding: 4px 10px; border-radius: 5px; background: rgba(148,163,184,0.16); border: 1px solid rgba(148,163,184,0.3);");
    auto* shareMenu = new QMenu(m_shareBtn);
    auto copyLink = [this](const QString& suffix, const QString& label) {
        const QString mid = QString::fromStdString(m_engine.state().id);
        if (mid.isEmpty() || mid.startsWith("local_")) {
            QMessageBox::information(this, "Local Match", "Create or select an online PocketBase match to share a live link.");
            return;
        }
        const QString url = "https://cricketcore.pro" + suffix.arg(mid);
        QApplication::clipboard()->setText(url);
        emit statusNotification("Copied " + label + ": " + url);
    };
    shareMenu->addAction("Public Live Match Viewer", this, [copyLink]() { copyLink("/live/%1", "Public Viewer Link"); });
    shareMenu->addAction("Broadcast Overlay URL", this, [copyLink]() { copyLink("/match/%1/broadcast", "Broadcast Overlay Link"); });
    shareMenu->addAction("Digital Scoreboard URL", this, [copyLink]() { copyLink("/match/%1/scoreboard", "Scoreboard Link"); });
    m_shareBtn->setMenu(shareMenu);

    m_syncStatusLbl = new QLabel("● Ready", this);
    m_syncStatusLbl->setStyleSheet("color: #94a3b8; font-weight: 600; padding: 3px 8px;");

    topBar->addWidget(matchLbl);
    topBar->addWidget(m_matchCombo, 1);
    topBar->addWidget(m_refreshBtn);
    topBar->addWidget(m_newMatchBtn);
    topBar->addWidget(m_scorerLockBtn);
    topBar->addWidget(m_shareBtn);
    topBar->addWidget(m_syncStatusLbl);
    root->addLayout(topBar);

    // 2. Hero Scoreboard Banner
    auto* heroCard = makeCard(this);
    auto* heroLayout = new QVBoxLayout(heroCard);
    heroLayout->setContentsMargins(14, 10, 14, 10);
    heroLayout->setSpacing(6);

    auto* heroTop = new QHBoxLayout();
    m_matchTitleLbl = new QLabel("NO MATCH LOADED", heroCard);
    m_matchTitleLbl->setStyleSheet("font-size: 13px; font-weight: 700; letter-spacing: 0.5px; color: #94a3b8;");
    m_freeHitBadge = new QLabel("FREE HIT", heroCard);
    m_freeHitBadge->setStyleSheet("background: #dc2626; color: #fff; font-weight: 800; padding: 2px 8px; border-radius: 4px;");
    m_freeHitBadge->hide();
    m_playStatusBadge = new QLabel("", heroCard);
    m_playStatusBadge->setStyleSheet("background: #b45309; color: #fff; font-weight: 800; padding: 2px 8px; border-radius: 4px;");
    m_playStatusBadge->hide();
    m_resultBadge = new QLabel("", heroCard);
    m_resultBadge->setStyleSheet("background: #059669; color: #fff; font-weight: 700; padding: 2px 10px; border-radius: 4px;");
    m_resultBadge->hide();
    m_inningsTimerLbl = new QLabel("⏱ 00:00 / 85m", heroCard);
    m_inningsTimerLbl->setStyleSheet("color: #94a3b8; font-weight: 700; padding: 2px 6px;");
    heroTop->addWidget(m_matchTitleLbl);
    heroTop->addStretch();
    heroTop->addWidget(m_inningsTimerLbl);
    heroTop->addWidget(m_playStatusBadge);
    heroTop->addWidget(m_freeHitBadge);
    heroTop->addWidget(m_resultBadge);
    heroLayout->addLayout(heroTop);

    auto* heroMid = new QHBoxLayout();
    m_scoreBigLbl = new QLabel("0/0", heroCard);
    m_scoreBigLbl->setStyleSheet("font-size: 36px; font-weight: 900; color: #f8fafc;");
    m_oversBigLbl = new QLabel("(0.0 / 20 ov)", heroCard);
    m_oversBigLbl->setStyleSheet("font-size: 18px; font-weight: 700; color: #cbd5e1; margin-left: 6px;");
    m_ratesLbl = new QLabel("CRR 0.00  •  Partnership 0 (0)", heroCard);
    m_ratesLbl->setStyleSheet("font-size: 13px; font-weight: 600; color: #38bdf8;");
    heroMid->addWidget(m_scoreBigLbl);
    heroMid->addWidget(m_oversBigLbl);
    heroMid->addStretch();
    heroMid->addWidget(m_ratesLbl);
    heroLayout->addLayout(heroMid);

    auto* overRow = new QHBoxLayout();
    auto* overTag = new QLabel("THIS OVER:", heroCard);
    overTag->setStyleSheet("font-size: 11px; font-weight: 700; color: #94a3b8;");
    m_overBallsStrip = new QWidget(heroCard);
    auto* stripLay = new QHBoxLayout(m_overBallsStrip);
    stripLay->setContentsMargins(0, 0, 0, 0);
    stripLay->setSpacing(5);
    overRow->addWidget(overTag);
    overRow->addWidget(m_overBallsStrip);
    overRow->addStretch();
    auto* clickHint = new QLabel("(Click any ball pill to edit)", heroCard);
    clickHint->setStyleSheet("font-size: 10px; color: #64748b;");
    overRow->addWidget(clickHint);
    heroLayout->addLayout(overRow);

    // Pro Match Control Toolbar (Batch 1 Parity Controls)
    auto* ctrlBar = new QHBoxLayout();
    ctrlBar->setSpacing(6);
    auto makeToolBtn = [&](const QString& text, const QString& tip) {
        auto* b = new QPushButton(text, heroCard);
        b->setToolTip(tip);
        b->setStyleSheet(
            "QPushButton { font-size: 11px; font-weight: 700; padding: 4px 9px; border-radius: 5px; "
            "background: rgba(148,163,184,0.14); border: 1px solid rgba(148,163,184,0.28); }"
            "QPushButton:hover { background: rgba(148,163,184,0.26); }"
            "QPushButton:checked { background: #dc2626; color: #fff; border-color: #f87171; }");
        return b;
    };
    m_freeHitToggleBtn = makeToolBtn("⚡ Free Hit", "Toggle Free Hit manually");
    m_freeHitToggleBtn->setCheckable(true);
    m_oneClickToggleBtn = makeToolBtn("⚡ One-Click", "Show instant 1-tap Wide/NoBall/Bye/Wicket bar");
    m_oneClickToggleBtn->setCheckable(true);
    auto* rulesBtn = makeToolBtn("⚙ Rules", "Edit overs, balls/over, extras, free hits, revised target");
    auto* dlsBtn = makeToolBtn("📊 DLS Calculator", "Duckworth-Lewis-Stern revised target & par score sheet");
    m_delayBtn = makeToolBtn("⏱ Pause / Delay", "Log Rain / Bad Light / Drinks / Stumps or Resume play");
    auto* manualScoreBtn = makeToolBtn("✏ Manual Score", "Manually adjust innings runs & wickets");
    auto* addPlayerBtn = makeToolBtn("+ Player", "Add a new player to Team A or Team B mid-match");
    auto* superOverBtn = makeToolBtn("⚡ Super Over", "Start a 1-over Super Over tiebreaker");
    auto* abandonBtn = makeToolBtn("🚫 Abandon", "Abandon match with reason");
    auto* popoutsBtn = makeToolBtn("↗ Popouts ▾", "Open detachable Digital Scoreboard, Charts, or Tracker windows");
    auto* popMenu = new QMenu(popoutsBtn);
    popMenu->addAction("🖥 Digital Stadium Scoreboard", this, [this]() {
        if (!m_scoreboardPopout) m_scoreboardPopout = new DigitalScoreboardWindow(nullptr);
        m_scoreboardPopout->updateFromEngine(m_engine);
        m_scoreboardPopout->show();
        m_scoreboardPopout->raise();
    });
    popMenu->addAction("📈 Live Analytics Charts Popout", this, [this]() {
        if (!m_analysisPopout) {
            m_analysisPopout = new MatchAnalysisWidget(nullptr);
            m_analysisPopout->setWindowTitle("CricketCore Pro — Live Match Analytics");
            m_analysisPopout->resize(860, 620);
        }
        m_analysisPopout->updateFromEngine(m_engine);
        m_analysisPopout->show();
        m_analysisPopout->raise();
    });
    popMenu->addAction("🎯 Live Pitch & Wagon Tracker Popout", this, [this]() {
        if (!m_trackerPopout) m_trackerPopout = new TrackerPopoutWindow(nullptr);
        m_trackerPopout->updateFromEngine(m_engine);
        m_trackerPopout->show();
        m_trackerPopout->raise();
    });
    popoutsBtn->setMenu(popMenu);

    ctrlBar->addWidget(m_freeHitToggleBtn);
    ctrlBar->addWidget(m_oneClickToggleBtn);
    ctrlBar->addWidget(rulesBtn);
    ctrlBar->addWidget(dlsBtn);
    ctrlBar->addWidget(m_delayBtn);
    ctrlBar->addWidget(manualScoreBtn);
    ctrlBar->addWidget(addPlayerBtn);
    ctrlBar->addWidget(superOverBtn);
    ctrlBar->addWidget(abandonBtn);
    ctrlBar->addWidget(popoutsBtn);
    ctrlBar->addStretch();
    heroLayout->addLayout(ctrlBar);
    root->addWidget(heroCard);

    connect(m_freeHitToggleBtn, &QPushButton::clicked, this, [this](bool checked) {
        m_engine.toggleFreeHit(checked);
        persistAndSync();
        refreshAllViews();
    });
    connect(m_oneClickToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        if (m_oneClickBar) m_oneClickBar->setVisible(checked);
    });
    connect(rulesBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openRulesDialog);
    connect(dlsBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openDlsDialog);
    connect(m_delayBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openDelayTrackerDialog);
    connect(manualScoreBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openManualScoreDialog);
    connect(addPlayerBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openAddPlayerDialog);
    connect(superOverBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openSuperOverDialog);
    connect(abandonBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openAbandonDialog);

    // 3. Main Split: Left (Crease + Keypad) | Right (Scorecard / Ball Log / Wagon Wheel)
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // --- LEFT PANE ---
    auto* leftPane = new QWidget(splitter);
    auto* leftLay = new QVBoxLayout(leftPane);
    leftLay->setContentsMargins(0, 0, 4, 0);
    leftLay->setSpacing(8);

    // Crease Card (Batters + Bowler)
    auto* creaseCard = makeCard(leftPane);
    auto* creaseGrid = new QGridLayout(creaseCard);
    creaseGrid->setContentsMargins(10, 8, 10, 8);
    creaseGrid->setSpacing(6);

    auto* strikerTag = new QLabel("STRIKER *", creaseCard);
    strikerTag->setStyleSheet("font-size: 11px; font-weight: 800; color: #10b981;");
    m_strikerCombo = new QComboBox(creaseCard);
    m_strikerStatLbl = new QLabel("0 (0) • 0x4 0x6 • SR 0.0", creaseCard);
    m_strikerStatLbl->setStyleSheet("font-size: 12px; font-weight: 600;");

    auto* nonStrikerTag = new QLabel("NON-STRIKER", creaseCard);
    nonStrikerTag->setStyleSheet("font-size: 11px; font-weight: 700; color: #94a3b8;");
    m_nonStrikerCombo = new QComboBox(creaseCard);
    m_nonStrikerStatLbl = new QLabel("0 (0) • 0x4 0x6 • SR 0.0", creaseCard);
    m_nonStrikerStatLbl->setStyleSheet("font-size: 12px;");

    auto* swapBtn = new QPushButton("⇄ Swap Strike (S)", creaseCard);
    swapBtn->setStyleSheet("padding: 4px 10px; font-weight: 600;");

    auto* bowlerTag = new QLabel("BOWLER", creaseCard);
    bowlerTag->setStyleSheet("font-size: 11px; font-weight: 800; color: #f59e0b;");
    m_bowlerCombo = new QComboBox(creaseCard);
    m_bowlerStatLbl = new QLabel("0.0-0-0-0 • Econ 0.00", creaseCard);
    m_bowlerStatLbl->setStyleSheet("font-size: 12px; font-weight: 600;");
    m_newBowlerHintLbl = new QLabel("⚠ Over Complete — Select New Bowler", creaseCard);
    m_newBowlerHintLbl->setStyleSheet("color: #f59e0b; font-weight: 800; font-size: 11px;");
    m_newBowlerHintLbl->hide();

    creaseGrid->addWidget(strikerTag, 0, 0);
    creaseGrid->addWidget(m_strikerCombo, 0, 1);
    creaseGrid->addWidget(m_strikerStatLbl, 0, 2);
    creaseGrid->addWidget(nonStrikerTag, 1, 0);
    creaseGrid->addWidget(m_nonStrikerCombo, 1, 1);
    creaseGrid->addWidget(m_nonStrikerStatLbl, 1, 2);
    creaseGrid->addWidget(swapBtn, 2, 1);
    creaseGrid->addWidget(bowlerTag, 3, 0);
    creaseGrid->addWidget(m_bowlerCombo, 3, 1);
    creaseGrid->addWidget(m_bowlerStatLbl, 3, 2);
    creaseGrid->addWidget(m_newBowlerHintLbl, 4, 0, 1, 3);
    creaseGrid->setColumnStretch(1, 1);
    leftLay->addWidget(creaseCard);

    // Keypad Card
    auto* padCard = makeCard(leftPane);
    auto* padLay = new QVBoxLayout(padCard);
    padLay->setContentsMargins(10, 10, 10, 10);
    padLay->setSpacing(8);

    // Extras Modifiers Row
    auto* extrasRow = new QHBoxLayout();
    extrasRow->setSpacing(6);
    auto makeExtraBtn = [&](const QString& text, cc::cricket::BallType type) {
        auto* btn = new QPushButton(text, padCard);
        btn->setCheckable(true);
        btn->setMinimumHeight(34);
        btn->setStyleSheet(
            "QPushButton { font-weight: 700; border-radius: 6px; padding: 4px 10px; "
            "background: rgba(245,158,11,0.12); border: 1px solid rgba(245,158,11,0.4); }"
            "QPushButton:checked { background: #f59e0b; color: #0f172a; }");
        connect(btn, &QPushButton::toggled, this, [this, btn, type](bool checked) {
            if (checked) {
                m_activeExtra = type;
                for (auto* other : {m_wideBtn, m_noBallBtn, m_byeBtn, m_legByeBtn}) {
                    if (other && other != btn) {
                        other->blockSignals(true);
                        other->setChecked(false);
                        other->blockSignals(false);
                    }
                }
            } else if (m_activeExtra == type) {
                m_activeExtra = cc::cricket::BallType::Normal;
            }
        });
        return btn;
    };
    m_wideBtn = makeExtraBtn("Wide", cc::cricket::BallType::Wide);
    m_noBallBtn = makeExtraBtn("No Ball", cc::cricket::BallType::NoBall);
    m_byeBtn = makeExtraBtn("Bye", cc::cricket::BallType::Bye);
    m_legByeBtn = makeExtraBtn("Leg Bye", cc::cricket::BallType::LegBye);
    auto* penBtn = new QPushButton("Penalty +5", padCard);
    penBtn->setMinimumHeight(34);
    penBtn->setStyleSheet("font-weight: 700; border-radius: 6px; padding: 4px 8px; background: rgba(168,85,247,0.18); border: 1px solid rgba(168,85,247,0.5);");
    connect(penBtn, &QPushButton::clicked, this, [this]() {
        m_engine.addPenaltyRuns(5);
        persistAndSync();
        refreshAllViews();
    });
    extrasRow->addWidget(m_wideBtn);
    extrasRow->addWidget(m_noBallBtn);
    extrasRow->addWidget(m_byeBtn);
    extrasRow->addWidget(m_legByeBtn);
    extrasRow->addWidget(penBtn);
    padLay->addLayout(extrasRow);

    // Big Run Buttons Grid
    auto* runsGrid = new QGridLayout();
    runsGrid->setSpacing(8);
    auto makeRunBtn = [&](const QString& label, int runs, const QString& bg, const QString& fg) {
        auto* b = new QPushButton(label, padCard);
        b->setMinimumHeight(56);
        b->setStyleSheet(QString("QPushButton { font-size: 20px; font-weight: 900; border-radius: 8px; "
                                 "background: %1; color: %2; border: 1px solid rgba(255,255,255,0.14); }"
                                 "QPushButton:hover { opacity: 0.9; }").arg(bg, fg));
        connect(b, &QPushButton::clicked, this, [this, runs]() { handleRunClick(runs); });
        return b;
    };
    runsGrid->addWidget(makeRunBtn("0", 0, "#334155", "#f8fafc"), 0, 0);
    runsGrid->addWidget(makeRunBtn("1", 1, "#1e293b", "#f8fafc"), 0, 1);
    runsGrid->addWidget(makeRunBtn("2", 2, "#1e293b", "#f8fafc"), 0, 2);
    runsGrid->addWidget(makeRunBtn("3", 3, "#1e293b", "#f8fafc"), 0, 3);
    runsGrid->addWidget(makeRunBtn("4", 4, "#059669", "#ffffff"), 1, 0, 1, 2);
    runsGrid->addWidget(makeRunBtn("6", 6, "#d97706", "#ffffff"), 1, 2);
    auto* customRunsBtn = new QPushButton("5 / 7+", padCard);
    customRunsBtn->setMinimumHeight(56);
    customRunsBtn->setStyleSheet("font-size: 15px; font-weight: 800; border-radius: 8px; background: #1e293b; color: #e2e8f0; border: 1px solid rgba(255,255,255,0.14);");
    connect(customRunsBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const int r = QInputDialog::getInt(this, "Custom Runs", "Runs scored on delivery:", 5, 0, 12, 1, &ok);
        if (ok) handleRunClick(r);
    });
    runsGrid->addWidget(customRunsBtn, 1, 3);
    padLay->addLayout(runsGrid);

    // One-Click Instant Delivery Bar (toggled by "⚡ One-Click" mode)
    m_oneClickBar = new QWidget(padCard);
    auto* ocGrid = new QGridLayout(m_oneClickBar);
    ocGrid->setContentsMargins(0, 2, 0, 2);
    ocGrid->setSpacing(5);
    auto addQuick = [&](int row, int col, const QString& lbl, cc::cricket::BallType t, int runs, bool wkt, cc::cricket::WicketType wt, const QString& bg) {
        auto* b = new QPushButton(lbl, m_oneClickBar);
        b->setMinimumHeight(32);
        b->setStyleSheet(QString("font-size: 11px; font-weight: 800; border-radius: 5px; background: %1; color: #fff;").arg(bg));
        connect(b, &QPushButton::clicked, this, [this, t, runs, wkt, wt]() {
            cc::cricket::BallInput bi;
            bi.type = t;
            bi.runs = runs;
            bi.isWicket = wkt;
            bi.wicketType = wt;
            bi.shotLocation = m_pendingShotPoint;
            bi.pitchLocation = m_pendingPitchPoint;
            commitBall(bi);
        });
        ocGrid->addWidget(b, row, col);
    };
    addQuick(0, 0, "Wd",   cc::cricket::BallType::Wide,   0, false, cc::cricket::WicketType::None, "#b45309");
    addQuick(0, 1, "Wd+1", cc::cricket::BallType::Wide,   1, false, cc::cricket::WicketType::None, "#b45309");
    addQuick(0, 2, "Wd+4", cc::cricket::BallType::Wide,   4, false, cc::cricket::WicketType::None, "#b45309");
    addQuick(0, 3, "Nb",   cc::cricket::BallType::NoBall, 0, false, cc::cricket::WicketType::None, "#c2410c");
    addQuick(0, 4, "Nb+4", cc::cricket::BallType::NoBall, 4, false, cc::cricket::WicketType::None, "#c2410c");
    addQuick(1, 0, "Nb+6", cc::cricket::BallType::NoBall, 6, false, cc::cricket::WicketType::None, "#c2410c");
    addQuick(1, 1, "1B",   cc::cricket::BallType::Bye,    1, false, cc::cricket::WicketType::None, "#475569");
    addQuick(1, 2, "1LB",  cc::cricket::BallType::LegBye, 1, false, cc::cricket::WicketType::None, "#475569");
    addQuick(1, 3, "Bowled", cc::cricket::BallType::Normal, 0, true, cc::cricket::WicketType::Bowled, "#dc2626");
    addQuick(1, 4, "Caught", cc::cricket::BallType::Normal, 0, true, cc::cricket::WicketType::Caught, "#dc2626");
    m_oneClickBar->hide();
    padLay->addWidget(m_oneClickBar);

    // Wicket & Undo / Innings Controls
    auto* actionRow = new QHBoxLayout();
    actionRow->setSpacing(8);
    auto* wicketBtn = new QPushButton("WICKET (W)", padCard);
    wicketBtn->setMinimumHeight(46);
    wicketBtn->setStyleSheet("font-size: 16px; font-weight: 900; background: #dc2626; color: #fff; border-radius: 8px;");
    auto* undoBtn = new QPushButton("↩ Undo Ball", padCard);
    undoBtn->setMinimumHeight(46);
    undoBtn->setStyleSheet("font-size: 14px; font-weight: 700; border-radius: 8px;");
    auto* endInnBtn = new QPushButton("End / 2nd Innings", padCard);
    endInnBtn->setMinimumHeight(46);
    endInnBtn->setStyleSheet("font-size: 13px; font-weight: 700; border-radius: 8px;");
    actionRow->addWidget(wicketBtn, 2);
    actionRow->addWidget(undoBtn, 1);
    actionRow->addWidget(endInnBtn, 1);
    padLay->addLayout(actionRow);

    leftLay->addWidget(padCard);
    leftLay->addStretch();

    // --- RIGHT PANE (Tabs: Scorecard, Ball Log, Wagon Wheel) ---
    m_rightTabs = new QTabWidget(splitter);

    // Tab 1: Full Scorecard
    auto* scTab = new QWidget(m_rightTabs);
    auto* scLay = new QVBoxLayout(scTab);
    scLay->setContentsMargins(6, 6, 6, 6);
    scLay->setSpacing(6);
    auto* scTop = new QHBoxLayout();
    scTop->addWidget(new QLabel("Innings:", scTab));
    m_scorecardInningsCombo = new QComboBox(scTab);
    scTop->addWidget(m_scorecardInningsCombo, 1);
    scLay->addLayout(scTop);

    m_battingTable = new QTableWidget(0, 7, scTab);
    m_battingTable->setHorizontalHeaderLabels({"Batter", "Status", "R", "B", "4s", "6s", "SR"});
    m_battingTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_battingTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    for (int c = 2; c < 7; ++c) m_battingTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_battingTable->verticalHeader()->setVisible(false);
    m_battingTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_battingTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    scLay->addWidget(m_battingTable, 3);

    m_extrasSummaryLbl = new QLabel("Extras: 0 (Wd 0, Nb 0, B 0, Lb 0, P 0)", scTab);
    m_extrasSummaryLbl->setStyleSheet("font-weight: 700; padding: 3px 4px; color: #cbd5e1;");
    scLay->addWidget(m_extrasSummaryLbl);

    m_bowlingTable = new QTableWidget(0, 6, scTab);
    m_bowlingTable->setHorizontalHeaderLabels({"Bowler", "O", "M", "R", "W", "Econ"});
    m_bowlingTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 6; ++c) m_bowlingTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_bowlingTable->verticalHeader()->setVisible(false);
    m_bowlingTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    scLay->addWidget(m_bowlingTable, 2);
    m_rightTabs->addTab(scTab, "📋 Full Scorecard");

    // Tab 2: Ball-by-Ball Commentary Log (double-click any over to edit bowler or balls)
    auto* logTab = new QWidget(m_rightTabs);
    auto* logLay = new QVBoxLayout(logTab);
    logLay->setContentsMargins(6, 6, 6, 6);
    auto* logHint = new QLabel("Double-click any over to edit its bowler or fix a delivery.", logTab);
    logHint->setStyleSheet("font-size: 11px; color: #94a3b8;");
    m_ballLogList = new QListWidget(logTab);
    logLay->addWidget(logHint);
    logLay->addWidget(m_ballLogList);
    m_rightTabs->addTab(logTab, "🕒 Ball-by-Ball");
    connect(m_ballLogList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const int overIdx = item->data(Qt::UserRole).toInt();
        openEditOverDialog(m_engine.state().currentInningsIndex, overIdx);
    });

    // Tab 3: Delivery Placement (Pitch Map + Wagon Wheel + Shot Type & Footwork)
    auto* wwTab = new QWidget(m_rightTabs);
    auto* wwLay = new QVBoxLayout(wwTab);
    wwLay->setContentsMargins(6, 6, 6, 6);
    wwLay->setSpacing(6);

    auto* metaRow = new QHBoxLayout();
    metaRow->addWidget(new QLabel("Shot:", wwTab));
    m_shotTypeCombo = new QComboBox(wwTab);
    m_shotTypeCombo->addItems({"", "Cover Drive", "Straight Drive", "On Drive", "Square Cut", "Pull", "Hook",
                               "Flick", "Sweep", "Reverse Sweep", "Lofted", "Defensive", "Edge", "Leave"});
    metaRow->addWidget(m_shotTypeCombo, 1);
    metaRow->addWidget(new QLabel("Footwork:", wwTab));
    m_footworkCombo = new QComboBox(wwTab);
    m_footworkCombo->addItems({"", "Front Foot", "Back Foot", "Down Track", "Crease", "Slog"});
    metaRow->addWidget(m_footworkCombo, 1);
    auto* clearPlaceBtn = new QPushButton("Clear", wwTab);
    metaRow->addWidget(clearPlaceBtn);
    wwLay->addLayout(metaRow);

    m_shotHintLbl = new QLabel("Tap Pitch Map (bounce) and/or Wagon Wheel (shot) before scoring the next ball.", wwTab);
    m_shotHintLbl->setStyleSheet("font-size: 11px; color: #94a3b8;");
    wwLay->addWidget(m_shotHintLbl);

    auto* canvasRow = new QHBoxLayout();
    canvasRow->setSpacing(8);
    m_pitchCanvas = new PitchMapCanvas(wwTab);
    m_wagonCanvas = new WagonWheelCanvas(wwTab);
    canvasRow->addWidget(m_pitchCanvas, 2);
    canvasRow->addWidget(m_wagonCanvas, 3);
    wwLay->addLayout(canvasRow, 1);
    m_rightTabs->addTab(wwTab, "🎯 Pitch & Wagon");

    // Tab 4: Native Analytics (Manhattan, Worm, Phases, FOW)
    m_analysisWidget = new MatchAnalysisWidget(m_rightTabs);
    m_rightTabs->addTab(m_analysisWidget, "📈 Analytics");

    // Tab 5: Match Players & Roles (Captain, WK, Add Player)
    auto* playersTab = new QWidget(m_rightTabs);
    auto* plRoot = new QHBoxLayout(playersTab);
    plRoot->setContentsMargins(6, 6, 6, 6);
    plRoot->setSpacing(8);

    auto makeTeamCol = [&](bool isTeamA) {
        auto* col = new QVBoxLayout();
        auto* hdr = new QLabel(isTeamA ? "Team A" : "Team B", playersTab);
        hdr->setStyleSheet("font-weight: 800; font-size: 13px; color: #38bdf8;");
        auto* list = new QListWidget(playersTab);
        auto* btns = new QHBoxLayout();
        auto* capBtn = new QPushButton("Set Captain (C)", playersTab);
        auto* wkBtn = new QPushButton("Set WK", playersTab);
        btns->addWidget(capBtn);
        btns->addWidget(wkBtn);
        col->addWidget(hdr);
        col->addWidget(list, 1);
        col->addLayout(btns);

        connect(capBtn, &QPushButton::clicked, this, [this, list, isTeamA]() {
            auto* it = list->currentItem();
            if (!it) return;
            const std::string pid = it->data(Qt::UserRole).toString().toStdString();
            if (isTeamA) m_engine.mutableState().rules.teamACaptainId = pid;
            else m_engine.mutableState().rules.teamBCaptainId = pid;
            persistAndSync();
            refreshPlayersTab();
        });
        connect(wkBtn, &QPushButton::clicked, this, [this, list, isTeamA]() {
            auto* it = list->currentItem();
            if (!it) return;
            const std::string pid = it->data(Qt::UserRole).toString().toStdString();
            if (isTeamA) m_engine.mutableState().rules.teamAWicketKeeperId = pid;
            else m_engine.mutableState().rules.teamBWicketKeeperId = pid;
            persistAndSync();
            refreshPlayersTab();
        });

        if (isTeamA) { m_teamAPlayersHdr = hdr; m_teamAPlayersList = list; }
        else { m_teamBPlayersHdr = hdr; m_teamBPlayersList = list; }
        return col;
    };
    plRoot->addLayout(makeTeamCol(true), 1);
    plRoot->addLayout(makeTeamCol(false), 1);
    m_rightTabs->addTab(playersTab, "👥 Players");

    // Tab 6: Live Match Chat
    auto* chatTab = new QWidget(m_rightTabs);
    auto* chatLay = new QVBoxLayout(chatTab);
    chatLay->setContentsMargins(6, 6, 6, 6);
    chatLay->setSpacing(6);
    m_chatList = new QListWidget(chatTab);
    m_chatList->setWordWrap(true);
    auto* chatInputRow = new QHBoxLayout();
    m_chatInput = new QLineEdit(chatTab);
    m_chatInput->setPlaceholderText("Send a live match note or chat message...");
    auto* chatSendBtn = new QPushButton("Send", chatTab);
    auto* chatRefreshBtn = new QPushButton("↻", chatTab);
    chatRefreshBtn->setFixedWidth(32);
    chatInputRow->addWidget(m_chatInput, 1);
    chatInputRow->addWidget(chatSendBtn);
    chatInputRow->addWidget(chatRefreshBtn);
    chatLay->addWidget(m_chatList, 1);
    chatLay->addLayout(chatInputRow);
    m_rightTabs->addTab(chatTab, "💬 Chat");

    auto sendChat = [this]() {
        const QString msg = m_chatInput->text().trimmed();
        if (msg.isEmpty()) return;
        const QString mid = QString::fromStdString(m_engine.state().id);
        m_chatInput->clear();
        const QString me = (m_pb && !m_pb->userName().isEmpty()) ? m_pb->userName() : "Scorer";
        m_chatList->addItem(QString("[%1] %2: %3").arg(QDateTime::currentDateTime().toString("HH:mm"), me, msg));
        m_chatList->scrollToBottom();
        if (m_pb && m_pb->isAuthenticated() && !mid.isEmpty() && !mid.startsWith("local_")) {
            m_pb->postMatchChat(mid, msg, [this](bool ok, const QString&) {
                if (ok) refreshMatchChat();
            });
        }
    };
    connect(chatSendBtn, &QPushButton::clicked, this, sendChat);
    connect(m_chatInput, &QLineEdit::returnPressed, this, sendChat);
    connect(chatRefreshBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::refreshMatchChat);

    connect(clearPlaceBtn, &QPushButton::clicked, this, [this]() {
        m_pendingPitchPoint = {};
        m_pendingShotPoint = {};
        if (m_pitchCanvas) m_pitchCanvas->setPendingPoint({});
        if (m_wagonCanvas) m_wagonCanvas->setPendingPoint({});
        if (m_shotTypeCombo) m_shotTypeCombo->setCurrentIndex(0);
        if (m_footworkCombo) m_footworkCombo->setCurrentIndex(0);
        m_shotHintLbl->setText("Tap Pitch Map (bounce) and/or Wagon Wheel (shot) before scoring the next ball.");
    });
    connect(m_pitchCanvas, &PitchMapCanvas::pitchSelected, this, [this](double nx, double ny) {
        m_pendingPitchPoint = {nx, ny, true};
        m_shotHintLbl->setText(QString("Pitch tagged (%1, %2)%3")
                                   .arg(nx, 0, 'f', 0).arg(ny, 0, 'f', 0)
                                   .arg(m_pendingShotPoint.valid ? "  •  Shot tagged" : ""));
    });

    splitter->addWidget(leftPane);
    splitter->addWidget(m_rightTabs);
    splitter->setStretchFactor(0, 5);
    splitter->setStretchFactor(1, 6);
    root->addWidget(splitter, 1);

    // Wire signals
    connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
        if (m_pb) m_pb->fetchRecentMatches();
    });
    connect(m_newMatchBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openNewMatchDialog);
    connect(m_matchCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingCombos || idx < 0) return;
        const QString mid = m_matchCombo->itemData(idx).toString();
        if (mid.isEmpty()) return;
        m_isLocalOnly = false;
        m_hasPendingLocalWrite = false;
        tryLoadLocalBackup(mid);
        emit matchSelected(mid);
    });
    connect(swapBtn, &QPushButton::clicked, this, [this]() {
        m_engine.swapStrike();
        persistAndSync();
        refreshAllViews();
    });
    connect(m_strikerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingCombos || idx < 0) return;
        const QString pid = m_strikerCombo->itemData(idx).toString();
        if (!pid.isEmpty()) {
            m_engine.setStriker(pid.toStdString());
            persistAndSync();
            refreshAllViews();
        }
    });
    connect(m_nonStrikerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingCombos || idx < 0) return;
        const QString pid = m_nonStrikerCombo->itemData(idx).toString();
        if (!pid.isEmpty()) {
            m_engine.setNonStriker(pid.toStdString());
            persistAndSync();
            refreshAllViews();
        }
    });
    connect(m_bowlerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingCombos || idx < 0) return;
        const QString pid = m_bowlerCombo->itemData(idx).toString();
        if (!pid.isEmpty()) {
            m_engine.setBowler(pid.toStdString());
            persistAndSync();
            refreshAllViews();
        }
    });
    connect(wicketBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openWicketDialog);
    connect(undoBtn, &QPushButton::clicked, this, [this]() {
        if (m_engine.undoLastBall()) {
            persistAndSync();
            refreshAllViews();
            emit statusNotification("Undid last delivery.");
        }
    });
    connect(endInnBtn, &QPushButton::clicked, this, &ScoringConsoleWidget::openEndInningsDialog);
    connect(m_scorecardInningsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_updatingCombos || idx < 0) return;
        m_viewInningsIndex = idx;
        refreshScorecardTable();
    });
    connect(m_wagonCanvas, &WagonWheelCanvas::shotSelected, this, [this](double nx, double ny) {
        m_pendingShotPoint = {nx, ny, true};
        m_shotHintLbl->setText(QString("Shot tagged at (%1, %2) — will attach to next recorded ball.")
                                   .arg(nx, 0, 'f', 0).arg(ny, 0, 'f', 0));
    });

    // Keyboard shortcuts (scoped to widget when Scoring Console is visible)
    auto addKey = [&](const QString& seq, auto fn) {
        auto* sc = new QShortcut(QKeySequence(seq), this);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, fn);
    };
    addKey("0", [this]() { handleRunClick(0); });
    addKey("1", [this]() { handleRunClick(1); });
    addKey("2", [this]() { handleRunClick(2); });
    addKey("3", [this]() { handleRunClick(3); });
    addKey("4", [this]() { handleRunClick(4); });
    addKey("6", [this]() { handleRunClick(6); });
    addKey("W", [this]() { openWicketDialog(); });
    addKey("S", [this]() { m_engine.swapStrike(); persistAndSync(); refreshAllViews(); });
    addKey("Ctrl+Z", [this]() {
        if (m_engine.undoLastBall()) { persistAndSync(); refreshAllViews(); }
    });
}

void ScoringConsoleWidget::setMatchesList(const std::vector<cc::MatchSummary>& matches) {
    m_updatingCombos = true;
    const QString prevId = m_matchCombo->currentData().toString();
    m_matchCombo->clear();
    m_matchCombo->addItem("Select a live PocketBase match...", "");
    for (const auto& m : matches) {
        m_matchCombo->addItem(QString::fromStdString(m.title), QString::fromStdString(m.id));
    }
    if (!prevId.isEmpty()) {
        const int idx = m_matchCombo->findData(prevId);
        if (idx >= 0) m_matchCombo->setCurrentIndex(idx);
    }
    m_updatingCombos = false;
}

void ScoringConsoleWidget::selectMatchById(const QString& matchId) {
    if (matchId.isEmpty()) return;
    m_updatingCombos = true;
    const int idx = m_matchCombo->findData(matchId);
    if (idx >= 0) m_matchCombo->setCurrentIndex(idx);
    m_updatingCombos = false;
}

void ScoringConsoleWidget::loadPocketBaseMatchRecord(const QString& matchId, const QJsonObject& rec) {
    if (matchId.isEmpty() || rec.isEmpty()) return;
    const auto parsed = parseMatchFromJson(rec);
    const bool sameMatch = (QString::fromStdString(m_engine.state().id) == matchId);
    const qint64 sinceLocalWriteMs = QDateTime::currentMSecsSinceEpoch() - m_lastLocalWriteMs;
    // Never clobber an in-flight or just-committed local score with a stale poll snapshot
    if (sameMatch && (m_hasPendingLocalWrite || sinceLocalWriteMs < 4500)) {
        // Still merge newly hydrated team rosters if our local copy was missing them
        auto& cur = m_engine.mutableState();
        if (cur.teamA.players.empty() && !parsed.teamA.players.empty()) cur.teamA.players = parsed.teamA.players;
        if (cur.teamB.players.empty() && !parsed.teamB.players.empty()) cur.teamB.players = parsed.teamB.players;
        refreshAllViews();
        return;
    }
    m_isLocalOnly = false;
    m_engine.setState(parsed);
    m_viewInningsIndex = std::max(0, m_engine.state().currentInningsIndex);
    selectMatchById(matchId);
    m_syncStatusLbl->setText("● Live Synced (PocketBase)");
    m_syncStatusLbl->setStyleSheet("color: #10b981; font-weight: 700; padding: 3px 8px;");
    refreshAllViews();
    refreshMatchChat();
}

void ScoringConsoleWidget::handleRunClick(int runs) {
    cc::cricket::BallInput bi;
    bi.runs = runs;
    bi.type = m_activeExtra;
    bi.shotLocation = m_pendingShotPoint;
    bi.pitchLocation = m_pendingPitchPoint;
    if (m_shotTypeCombo) bi.shotType = m_shotTypeCombo->currentText().toStdString();
    if (m_footworkCombo) bi.footwork = m_footworkCombo->currentText().toStdString();
    if (m_pendingShotPoint.valid) {
        bi.shotAngle = std::atan2(m_pendingShotPoint.y - 50.0, m_pendingShotPoint.x - 50.0) * 180.0 / 3.14159265358979;
        if (bi.shotAngle < 0) bi.shotAngle += 360.0;
    }
    commitBall(bi);

    // Reset one-shot extra modifiers & pending placement
    m_activeExtra = cc::cricket::BallType::Normal;
    for (auto* btn : {m_wideBtn, m_noBallBtn, m_byeBtn, m_legByeBtn}) {
        if (btn) {
            btn->blockSignals(true);
            btn->setChecked(false);
            btn->blockSignals(false);
        }
    }
    m_pendingShotPoint = {};
    m_pendingPitchPoint = {};
    if (m_wagonCanvas) m_wagonCanvas->setPendingPoint({});
    if (m_pitchCanvas) m_pitchCanvas->setPendingPoint({});
    if (m_shotTypeCombo) m_shotTypeCombo->setCurrentIndex(0);
    if (m_footworkCombo) m_footworkCombo->setCurrentIndex(0);
    if (m_shotHintLbl) m_shotHintLbl->setText("Tap Pitch Map (bounce) and/or Wagon Wheel (shot) before scoring the next ball.");
}

void ScoringConsoleWidget::openWicketDialog() {
    if (m_engine.state().innings.empty()) {
        QMessageBox::information(this, "No Active Match", "Select or create a match first.");
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Record Wicket");
    dlg.setMinimumWidth(380);
    auto* form = new QFormLayout(&dlg);

    auto* typeCombo = new QComboBox(&dlg);
    const QStringList types = {
        "Bowled", "Caught", "LBW", "Run Out", "Stumped", "Caught & Bowled",
        "Hit Wicket", "Retired Hurt", "Retired Out", "Obstructing Field", "Timed Out", "Other"
    };
    typeCombo->addItems(types);

    auto* outCombo = new QComboBox(&dlg);
    const auto& st = m_engine.state();
    if (!st.strikerId.empty()) {
        outCombo->addItem(QString::fromStdString(m_engine.playerName(st.strikerId)) + " (Striker)",
                          QString::fromStdString(st.strikerId));
    }
    if (!st.nonStrikerId.empty()) {
        outCombo->addItem(QString::fromStdString(m_engine.playerName(st.nonStrikerId)) + " (Non-Striker)",
                          QString::fromStdString(st.nonStrikerId));
    }

    auto* fielderCombo = new QComboBox(&dlg);
    fielderCombo->setEditable(true);
    fielderCombo->addItem("", "");
    for (const auto& p : m_engine.bowlingTeam().players) {
        fielderCombo->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
    }

    auto* runsSpin = new QSpinBox(&dlg);
    runsSpin->setRange(0, 6);
    runsSpin->setValue(0);

    auto* nextBatterCombo = new QComboBox(&dlg);
    nextBatterCombo->addItem("(Select later / All out)", "");
    for (const auto& p : m_engine.availableBatters()) {
        nextBatterCombo->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
    }

    form->addRow("Dismissal Type:", typeCombo);
    form->addRow("Batter Out:", outCombo);
    form->addRow("Fielder / Assist:", fielderCombo);
    form->addRow("Runs Completed:", runsSpin);
    form->addRow("Next Batter:", nextBatterCombo);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;

    cc::cricket::BallInput bi;
    bi.runs = runsSpin->value();
    bi.type = m_activeExtra;
    bi.isWicket = true;
    bi.wicketType = cc::cricket::wicketTypeFromString(typeCombo->currentText().toStdString());
    bi.wicketPlayerId = outCombo->currentData().toString().toStdString();
    bi.wicketAssistId = fielderCombo->currentData().toString().toStdString();
    bi.wicketAssistName = fielderCombo->currentText().trimmed().toStdString();
    bi.nextBatterId = nextBatterCombo->currentData().toString().toStdString();
    bi.shotLocation = m_pendingShotPoint;
    bi.pitchLocation = m_pendingPitchPoint;
    if (m_shotTypeCombo) bi.shotType = m_shotTypeCombo->currentText().toStdString();
    if (m_footworkCombo) bi.footwork = m_footworkCombo->currentText().toStdString();

    commitBall(bi);
    m_activeExtra = cc::cricket::BallType::Normal;
    for (auto* btn : {m_wideBtn, m_noBallBtn, m_byeBtn, m_legByeBtn}) {
        if (btn) { btn->blockSignals(true); btn->setChecked(false); btn->blockSignals(false); }
    }
    m_pendingShotPoint = {};
    m_pendingPitchPoint = {};
    if (m_wagonCanvas) m_wagonCanvas->setPendingPoint({});
    if (m_pitchCanvas) m_pitchCanvas->setPendingPoint({});
}

void ScoringConsoleWidget::openNewMatchDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("New Match Setup");
    dlg.setMinimumWidth(480);
    auto* lay = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout();

    auto* teamAEdit = new QLineEdit("Home XI", &dlg);
    auto* teamBEdit = new QLineEdit("Visitors XI", &dlg);
    auto* formatCombo = new QComboBox(&dlg);
    formatCombo->addItems({"T20", "ODI", "Custom"});
    auto* oversSpin = new QSpinBox(&dlg);
    oversSpin->setRange(1, 90);
    oversSpin->setValue(20);
    connect(formatCombo, &QComboBox::currentTextChanged, &dlg, [oversSpin](const QString& fmt) {
        if (fmt == "T20") oversSpin->setValue(20);
        else if (fmt == "ODI") oversSpin->setValue(50);
    });
    auto* tossWinnerCombo = new QComboBox(&dlg);
    tossWinnerCombo->addItems({"Team A", "Team B"});
    auto* tossChoiceCombo = new QComboBox(&dlg);
    tossChoiceCombo->addItems({"Bat", "Bowl"});
    auto* venueEdit = new QLineEdit("Main Oval", &dlg);

    auto* rosterAEdit = new QPlainTextEdit(&dlg);
    rosterAEdit->setMaximumHeight(90);
    rosterAEdit->setPlainText("Player A1\nPlayer A2\nPlayer A3\nPlayer A4\nPlayer A5\nPlayer A6\nPlayer A7\nPlayer A8\nPlayer A9\nPlayer A10\nPlayer A11");
    auto* rosterBEdit = new QPlainTextEdit(&dlg);
    rosterBEdit->setMaximumHeight(90);
    rosterBEdit->setPlainText("Player B1\nPlayer B2\nPlayer B3\nPlayer B4\nPlayer B5\nPlayer B6\nPlayer B7\nPlayer B8\nPlayer B9\nPlayer B10\nPlayer B11");

    auto* saveOnlineCheck = new QCheckBox("Save Online to PocketBase (Live Sync to Web & Broadcast)", &dlg);
    const bool canOnline = (m_pb && m_pb->isAuthenticated());
    saveOnlineCheck->setChecked(canOnline);
    saveOnlineCheck->setEnabled(canOnline);
    if (!canOnline) {
        saveOnlineCheck->setToolTip("Sign in via top-right 'Sign In (Google)' to create online matches.");
    }

    form->addRow("Team A Name:", teamAEdit);
    form->addRow("Team B Name:", teamBEdit);
    form->addRow("Format:", formatCombo);
    form->addRow("Overs per Innings:", oversSpin);
    form->addRow("Toss Won By:", tossWinnerCombo);
    form->addRow("Toss Decision:", tossChoiceCombo);
    form->addRow("Venue:", venueEdit);
    form->addRow("Team A Squad (1/line):", rosterAEdit);
    form->addRow("Team B Squad (1/line):", rosterBEdit);
    form->addRow("", saveOnlineCheck);
    lay->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) return;

    auto parseSquad = [](const QString& text, const QString& prefix) {
        std::vector<cc::cricket::PlayerInfo> list;
        int idx = 1;
        for (const QString& raw : text.split('\n')) {
            const QString n = raw.trimmed();
            if (n.isEmpty()) continue;
            cc::cricket::PlayerInfo p;
            p.id = (prefix + "_" + QString::number(idx++)).toStdString();
            p.name = n.toStdString();
            list.push_back(std::move(p));
        }
        return list;
    };

    cc::cricket::MatchState ms;
    ms.id = ("local_" + QString::number(QDateTime::currentMSecsSinceEpoch())).toStdString();
    ms.type = formatCombo->currentText().toStdString();
    ms.maxOvers = oversSpin->value();
    ms.venue = venueEdit->text().trimmed().toStdString();
    ms.date = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    ms.teamA.id = "teamA_" + ms.id;
    ms.teamA.name = teamAEdit->text().trimmed().isEmpty() ? "Team A" : teamAEdit->text().trimmed().toStdString();
    ms.teamA.players = parseSquad(rosterAEdit->toPlainText(), "pA");
    ms.teamB.id = "teamB_" + ms.id;
    ms.teamB.name = teamBEdit->text().trimmed().isEmpty() ? "Team B" : teamBEdit->text().trimmed().toStdString();
    ms.teamB.players = parseSquad(rosterBEdit->toPlainText(), "pB");
    ms.tossWinnerId = (tossWinnerCombo->currentIndex() == 0) ? ms.teamA.id : ms.teamB.id;
    ms.tossChoice = tossChoiceCombo->currentText().toStdString();

    const bool aBats = (ms.tossWinnerId == ms.teamA.id && ms.tossChoice == "Bat") ||
                       (ms.tossWinnerId == ms.teamB.id && ms.tossChoice == "Bowl");
    const auto& batSquad = aBats ? ms.teamA.players : ms.teamB.players;
    const auto& bowlSquad = aBats ? ms.teamB.players : ms.teamA.players;
    const std::string striker = batSquad.size() >= 1 ? batSquad[0].id : "";
    const std::string nonStriker = batSquad.size() >= 2 ? batSquad[1].id : "";
    const std::string bowler = !bowlSquad.empty() ? bowlSquad[0].id : "";

    m_inningsElapsedSec = 0;
    m_isLocalOnly = !saveOnlineCheck->isChecked();
    m_engine.initNewMatch(ms, striker, nonStriker, bowler);
    m_viewInningsIndex = 0;

    if (saveOnlineCheck->isChecked() && m_pb && m_pb->isAuthenticated()) {
        auto toPlayersJson = [](const std::vector<cc::cricket::PlayerInfo>& players) {
            QJsonArray arr;
            for (const auto& p : players) {
                QJsonObject po;
                po["id"] = QString::fromStdString(p.id);
                po["name"] = QString::fromStdString(p.name);
                arr.append(po);
            }
            return arr;
        };
        QJsonObject teamAPayload;
        teamAPayload["name"] = QString::fromStdString(ms.teamA.name);
        teamAPayload["players"] = toPlayersJson(ms.teamA.players);
        teamAPayload["userId"] = m_pb->userId();

        m_syncStatusLbl->setText("⟳ Creating online match...");
        m_pb->createTeamRecord(teamAPayload, [this, ms, toPlayersJson, striker, nonStriker, bowler, aBats](
                                                 bool okA, const QString& errA, const QJsonObject& recA) mutable {
            if (!okA) {
                m_isLocalOnly = true;
                persistAndSync();
                refreshAllViews();
                emit statusNotification("Online team creation failed (" + errA + ") — running locally.");
                return;
            }
            const QString idA = recA.value("id").toString();
            QJsonObject teamBPayload;
            teamBPayload["name"] = QString::fromStdString(ms.teamB.name);
            teamBPayload["players"] = toPlayersJson(ms.teamB.players);
            teamBPayload["userId"] = m_pb->userId();
            m_pb->createTeamRecord(teamBPayload, [this, ms, idA, striker, nonStriker, bowler, aBats](
                                                     bool okB, const QString& errB, const QJsonObject& recB) mutable {
                if (!okB) {
                    m_isLocalOnly = true;
                    persistAndSync();
                    refreshAllViews();
                    emit statusNotification("Online team B creation failed (" + errB + ") — running locally.");
                    return;
                }
                const QString idB = recB.value("id").toString();
                ms.teamA.id = idA.toStdString();
                ms.teamB.id = idB.toStdString();
                ms.tossWinnerId = aBats ? (ms.tossChoice == "Bat" ? ms.teamA.id : ms.teamB.id)
                                        : (ms.tossChoice == "Bat" ? ms.teamB.id : ms.teamA.id);
                m_engine.initNewMatch(ms, striker, nonStriker, bowler);

                QJsonObject matchPayload = serializeMatchPatch(m_engine.state());
                matchPayload["teamA"] = idA;
                matchPayload["teamB"] = idB;
                matchPayload["type"] = QString::fromStdString(ms.type);
                matchPayload["maxOvers"] = ms.maxOvers;
                matchPayload["venue"] = QString::fromStdString(ms.venue);
                matchPayload["date"] = QString::fromStdString(ms.date);
                matchPayload["tossWinnerId"] = QString::fromStdString(ms.tossWinnerId);
                matchPayload["tossChoice"] = QString::fromStdString(ms.tossChoice);
                matchPayload["userId"] = m_pb->userId();

                m_pb->createMatchRecord(matchPayload, [this](bool okM, const QString& errM, const QJsonObject& recM) {
                    if (!okM) {
                        m_isLocalOnly = true;
                        persistAndSync();
                        refreshAllViews();
                        emit statusNotification("Online match creation failed (" + errM + ") — running locally.");
                        return;
                    }
                    const QString newMatchId = recM.value("id").toString();
                    m_engine.mutableState().id = newMatchId.toStdString();
                    m_isLocalOnly = false;
                    m_pb->fetchRecentMatches();
                    emit matchSelected(newMatchId);
                    persistAndSync();
                    refreshAllViews();
                    emit statusNotification("Created online PocketBase match: " + newMatchId);
                });
            });
        });
    }

    persistAndSync();
    refreshAllViews();
    emit statusNotification(QString("Started new match: %1 vs %2")
                                .arg(QString::fromStdString(ms.teamA.name), QString::fromStdString(ms.teamB.name)));
}

void ScoringConsoleWidget::openSecondInningsDialog(const QString& forcedBattingTeamId) {
    const auto& st = m_engine.state();
    if (st.innings.empty()) return;
    const std::string nextBatId = !forcedBattingTeamId.isEmpty()
        ? forcedBattingTeamId.toStdString()
        : st.innings[0].bowlingTeamId;
    const auto& batTeam = (nextBatId == st.teamA.id) ? st.teamA : st.teamB;
    const auto& bowlTeam = (nextBatId == st.teamA.id) ? st.teamB : st.teamA;

    QDialog dlg(this);
    dlg.setWindowTitle("Start 2nd Innings");
    auto* form = new QFormLayout(&dlg);
    auto* s1 = new QComboBox(&dlg);
    auto* s2 = new QComboBox(&dlg);
    auto* bw = new QComboBox(&dlg);
    for (const auto& p : batTeam.players) {
        s1->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
        s2->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
    }
    if (s2->count() > 1) s2->setCurrentIndex(1);
    for (const auto& p : bowlTeam.players) {
        bw->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
    }
    form->addRow("Batting Team:", new QLabel(QString::fromStdString(batTeam.name), &dlg));
    form->addRow("Target:", new QLabel(QString::number(st.innings[0].totalRuns + 1) + " runs", &dlg));
    form->addRow("Opening Striker:", s1);
    form->addRow("Opening Non-Striker:", s2);
    form->addRow("Opening Bowler:", bw);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    m_inningsElapsedSec = 0;
    m_engine.startSecondInnings(s1->currentData().toString().toStdString(),
                                s2->currentData().toString().toStdString(),
                                bw->currentData().toString().toStdString(),
                                nextBatId);
    m_viewInningsIndex = 1;
    persistAndSync();
    refreshAllViews();
}

void ScoringConsoleWidget::openEndInningsDialog() {
    const auto& st = m_engine.state();
    if (st.innings.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle("End Innings / Declare / Follow-On");
    dlg.setMinimumWidth(360);
    auto* form = new QFormLayout(&dlg);

    auto* modeCombo = new QComboBox(&dlg);
    modeCombo->addItems({"Normal End of Innings", "Declare Innings", "Enforce Follow-On"});

    auto* nextTeamCombo = new QComboBox(&dlg);
    nextTeamCombo->addItem(QString::fromStdString(st.teamA.name), QString::fromStdString(st.teamA.id));
    nextTeamCombo->addItem(QString::fromStdString(st.teamB.name), QString::fromStdString(st.teamB.id));
    if (st.innings[0].bowlingTeamId == st.teamB.id) nextTeamCombo->setCurrentIndex(1);

    form->addRow("Action:", modeCombo);
    if (st.currentInningsIndex == 0) {
        form->addRow("Next Batting Team:", nextTeamCombo);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    const bool declared = (modeCombo->currentIndex() == 1);
    m_engine.endCurrentInnings(declared);
    persistAndSync();
    refreshAllViews();
    if (st.currentInningsIndex == 0) {
        openSecondInningsDialog(nextTeamCombo->currentData().toString());
    }
}

void ScoringConsoleWidget::openRulesDialog() {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle("Match Rules & Revised Target");
    dlg.setMinimumWidth(380);
    auto* form = new QFormLayout(&dlg);

    auto* maxOversSpin = new QSpinBox(&dlg);
    maxOversSpin->setRange(1, 200);
    maxOversSpin->setValue(st.maxOvers);
    auto* bpoSpin = new QSpinBox(&dlg);
    bpoSpin->setRange(4, 8);
    bpoSpin->setValue(st.rules.ballsPerOver);
    auto* maxPlayersSpin = new QSpinBox(&dlg);
    maxPlayersSpin->setRange(2, 22);
    maxPlayersSpin->setValue(st.rules.maxPlayers);
    auto* maxBowlerSpin = new QSpinBox(&dlg);
    maxBowlerSpin->setRange(0, 50);
    maxBowlerSpin->setValue(st.rules.maxOversPerBowler);
    maxBowlerSpin->setSpecialValueText("Unlimited");
    auto* wideRunsSpin = new QSpinBox(&dlg);
    wideRunsSpin->setRange(1, 5);
    wideRunsSpin->setValue(st.rules.wideRuns);
    auto* nbRunsSpin = new QSpinBox(&dlg);
    nbRunsSpin->setRange(1, 5);
    nbRunsSpin->setValue(st.rules.noBallRuns);
    auto* allottedSpin = new QSpinBox(&dlg);
    allottedSpin->setRange(10, 400);
    allottedSpin->setSuffix(" min");
    allottedSpin->setValue(st.rules.allottedInningsMinutes);
    auto* revTargetSpin = new QSpinBox(&dlg);
    revTargetSpin->setRange(0, 999);
    revTargetSpin->setSpecialValueText("Auto");
    revTargetSpin->setValue(st.targetRuns);
    auto* freeHitChk = new QCheckBox("Enable Free Hits on No-Ball", &dlg);
    freeHitChk->setChecked(st.rules.hasFreeHits);
    auto* simpleExtrasChk = new QCheckBox("Simple Extras (Wide/NB = 2 runs, not rebowled)", &dlg);
    simpleExtrasChk->setChecked(st.rules.simpleExtras);

    form->addRow("Max Overs:", maxOversSpin);
    form->addRow("Balls per Over:", bpoSpin);
    form->addRow("Max Players / Side:", maxPlayersSpin);
    form->addRow("Max Overs / Bowler:", maxBowlerSpin);
    form->addRow("Wide Penalty Runs:", wideRunsSpin);
    form->addRow("No-Ball Penalty Runs:", nbRunsSpin);
    form->addRow("Allotted Innings Time:", allottedSpin);
    form->addRow("Revised Target (DLS):", revTargetSpin);
    form->addRow("", freeHitChk);
    form->addRow("", simpleExtrasChk);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    cc::cricket::MatchRules r = st.rules;
    r.ballsPerOver = bpoSpin->value();
    r.maxPlayers = maxPlayersSpin->value();
    r.maxOversPerBowler = maxBowlerSpin->value();
    r.wideRuns = wideRunsSpin->value();
    r.noBallRuns = nbRunsSpin->value();
    r.allottedInningsMinutes = allottedSpin->value();
    r.hasFreeHits = freeHitChk->isChecked();
    r.simpleExtras = simpleExtrasChk->isChecked();
    m_engine.updateRules(r, maxOversSpin->value());
    if (revTargetSpin->value() > 0) {
        m_engine.setRevisedTarget(revTargetSpin->value());
    }
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Updated match rules.");
}

void ScoringConsoleWidget::openDelayTrackerDialog() {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle("Delay / Interruption & Stumps Tracker");
    dlg.setMinimumWidth(380);
    auto* lay = new QVBoxLayout(&dlg);
    auto* curLbl = new QLabel(QString("Current Play Status: <b>%1</b>").arg(QString::fromStdString(st.playStatus)), &dlg);
    lay->addWidget(curLbl);

    auto* reasonCombo = new QComboBox(&dlg);
    reasonCombo->setEditable(true);
    reasonCombo->addItems({"Rain Delay", "Bad Light", "Wet Outfield", "Drinks Break", "Tea / Lunch Break", "Injury / Medical"});
    lay->addWidget(new QLabel("Reason (for Pause):", &dlg));
    lay->addWidget(reasonCombo);

    auto* btnRow = new QHBoxLayout();
    auto* pauseBtn = new QPushButton("⏸ Pause Play", &dlg);
    auto* resumeBtn = new QPushButton("▶ Resume Play", &dlg);
    auto* stumpsBtn = new QPushButton("🌙 Call Stumps", &dlg);
    btnRow->addWidget(pauseBtn);
    btnRow->addWidget(resumeBtn);
    btnRow->addWidget(stumpsBtn);
    lay->addLayout(btnRow);

    const std::string nowIso = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    connect(pauseBtn, &QPushButton::clicked, &dlg, [&]() {
        m_engine.pausePlay(reasonCombo->currentText().trimmed().toStdString(), nowIso);
        persistAndSync();
        refreshAllViews();
        dlg.accept();
    });
    connect(resumeBtn, &QPushButton::clicked, &dlg, [&]() {
        m_engine.resumePlay(nowIso);
        persistAndSync();
        refreshAllViews();
        dlg.accept();
    });
    connect(stumpsBtn, &QPushButton::clicked, &dlg, [&]() {
        m_engine.callStumps(nowIso);
        persistAndSync();
        refreshAllViews();
        dlg.accept();
    });

    if (!st.events.empty()) {
        lay->addWidget(new QLabel("Match Events Log:", &dlg));
        auto* list = new QListWidget(&dlg);
        list->setMaximumHeight(120);
        for (const auto& ev : st.events) {
            list->addItem(QString("[%1] %2 — %3")
                              .arg(QString::fromStdString(ev.type),
                                   QString::fromStdString(ev.reason),
                                   QString::fromStdString(ev.timestamp)));
        }
        lay->addWidget(list);
    }
    dlg.exec();
}

void ScoringConsoleWidget::openManualScoreDialog() {
    const auto& st = m_engine.state();
    if (st.innings.empty()) return;
    const auto sum = m_engine.computeInningsSummary();

    QDialog dlg(this);
    dlg.setWindowTitle("Manual Score Override");
    auto* form = new QFormLayout(&dlg);
    auto* runsSpin = new QSpinBox(&dlg);
    runsSpin->setRange(0, 1500);
    runsSpin->setValue(sum.totalRuns);
    auto* wktsSpin = new QSpinBox(&dlg);
    wktsSpin->setRange(0, std::max(1, st.rules.maxPlayers));
    wktsSpin->setValue(sum.wickets);
    form->addRow("Total Runs:", runsSpin);
    form->addRow("Wickets:", wktsSpin);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    m_engine.setManualInningsScore(st.currentInningsIndex, runsSpin->value(), wktsSpin->value());
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Applied manual score override.");
}

void ScoringConsoleWidget::openSuperOverDialog() {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle("Start Super Over");
    auto* form = new QFormLayout(&dlg);
    auto* teamCombo = new QComboBox(&dlg);
    teamCombo->addItem(QString::fromStdString(st.teamA.name), QString::fromStdString(st.teamA.id));
    teamCombo->addItem(QString::fromStdString(st.teamB.name), QString::fromStdString(st.teamB.id));
    auto* s1 = new QComboBox(&dlg);
    auto* s2 = new QComboBox(&dlg);
    auto* bw = new QComboBox(&dlg);

    auto populate = [&]() {
        s1->clear(); s2->clear(); bw->clear();
        const bool aBats = (teamCombo->currentIndex() == 0);
        const auto& bat = aBats ? st.teamA : st.teamB;
        const auto& bowl = aBats ? st.teamB : st.teamA;
        for (const auto& p : bat.players) {
            s1->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
            s2->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
        }
        if (s2->count() > 1) s2->setCurrentIndex(1);
        for (const auto& p : bowl.players) {
            bw->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
        }
    };
    populate();
    connect(teamCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [&](int) { populate(); });

    form->addRow("Batting Team:", teamCombo);
    form->addRow("Striker:", s1);
    form->addRow("Non-Striker:", s2);
    form->addRow("Bowler:", bw);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    m_engine.startSuperOver(teamCombo->currentData().toString().toStdString(),
                            s1->currentData().toString().toStdString(),
                            s2->currentData().toString().toStdString(),
                            bw->currentData().toString().toStdString());
    m_viewInningsIndex = m_engine.state().currentInningsIndex;
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Super Over started!");
}

void ScoringConsoleWidget::openAddPlayerDialog() {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle("Add Player Mid-Match");
    auto* form = new QFormLayout(&dlg);
    auto* teamCombo = new QComboBox(&dlg);
    teamCombo->addItem(QString::fromStdString(st.teamA.name), QString::fromStdString(st.teamA.id));
    teamCombo->addItem(QString::fromStdString(st.teamB.name), QString::fromStdString(st.teamB.id));
    auto* nameEdit = new QLineEdit(&dlg);
    nameEdit->setPlaceholderText("Enter player full name");
    form->addRow("Team:", teamCombo);
    form->addRow("Player Name:", nameEdit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    const QString name = nameEdit->text().trimmed();
    if (name.isEmpty()) return;
    const QString tid = teamCombo->currentData().toString();

    if (!m_isLocalOnly && m_pb && m_pb->isAuthenticated() && !tid.startsWith("teamA_") && !tid.startsWith("teamB_")) {
        m_pb->createPlayerRecord(tid, name, [this, tid, name](bool ok, const QString&, const QJsonObject& rec) {
            if (ok && !rec.value("id").toString().isEmpty()) {
                cc::cricket::PlayerInfo p;
                p.id = rec.value("id").toString().toStdString();
                p.name = rec.value("name").toString(name).toStdString();
                auto& st = m_engine.mutableState();
                if (tid.toStdString() == st.teamA.id) st.teamA.players.push_back(p);
                else if (tid.toStdString() == st.teamB.id) st.teamB.players.push_back(p);
            } else {
                m_engine.addPlayerToTeam(tid.toStdString(), name.toStdString());
            }
            persistAndSync();
            refreshAllViews();
            emit statusNotification("Added player: " + name);
        });
        return;
    }

    m_engine.addPlayerToTeam(tid.toStdString(), name.toStdString());
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Added player: " + name);
}

void ScoringConsoleWidget::openAbandonDialog() {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;
    bool ok = false;
    const QString reason = QInputDialog::getText(
        this, "Abandon Match", "Reason for abandoning match:", QLineEdit::Normal, "Rain / Unplayable Ground", &ok);
    if (!ok) return;
    m_engine.abandonMatch(reason.trimmed().toStdString(),
                          QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Match marked as Abandoned.");
}

void ScoringConsoleWidget::openDlsDialog() {
    const auto& st = m_engine.state();
    const int inn1Score = !st.innings.empty() ? st.innings[0].totalRuns : 150;
    const int maxOv = std::clamp(st.maxOvers > 0 ? st.maxOvers : 20, 1, 50);
    const auto curSum = m_engine.computeInningsSummary();

    QDialog dlg(this);
    dlg.setWindowTitle("Duckworth-Lewis-Stern (DLS) Calculator & Par Score Sheet");
    dlg.resize(780, 560);
    auto* root = new QVBoxLayout(&dlg);

    auto* inputsRow = new QGridLayout();
    auto* t1ScoreSpin = new QSpinBox(&dlg);
    t1ScoreSpin->setRange(0, 999);
    t1ScoreSpin->setValue(inn1Score);
    auto* t1OvSpin = new QSpinBox(&dlg);
    t1OvSpin->setRange(1, 50);
    t1OvSpin->setValue(maxOv);
    auto* t2OvSpin = new QSpinBox(&dlg);
    t2OvSpin->setRange(1, 50);
    t2OvSpin->setValue(maxOv);
    auto* remOvSpin = new QSpinBox(&dlg);
    remOvSpin->setRange(0, 50);
    remOvSpin->setValue(st.currentInningsIndex == 1 ? std::max(0, maxOv - curSum.completedOvers) : maxOv);
    auto* wktsSpin = new QSpinBox(&dlg);
    wktsSpin->setRange(0, 9);
    wktsSpin->setValue(st.currentInningsIndex == 1 ? std::clamp(curSum.wickets, 0, 9) : 0);
    auto* g50Spin = new QSpinBox(&dlg);
    g50Spin->setRange(100, 400);
    g50Spin->setValue(235);

    inputsRow->addWidget(new QLabel("Team 1 Score:", &dlg), 0, 0);
    inputsRow->addWidget(t1ScoreSpin, 0, 1);
    inputsRow->addWidget(new QLabel("Team 1 Overs:", &dlg), 0, 2);
    inputsRow->addWidget(t1OvSpin, 0, 3);
    inputsRow->addWidget(new QLabel("Team 2 Max Overs:", &dlg), 0, 4);
    inputsRow->addWidget(t2OvSpin, 0, 5);
    inputsRow->addWidget(new QLabel("Overs Remaining:", &dlg), 1, 0);
    inputsRow->addWidget(remOvSpin, 1, 1);
    inputsRow->addWidget(new QLabel("Wickets Lost:", &dlg), 1, 2);
    inputsRow->addWidget(wktsSpin, 1, 3);
    inputsRow->addWidget(new QLabel("G50 Par:", &dlg), 1, 4);
    inputsRow->addWidget(g50Spin, 1, 5);
    root->addLayout(inputsRow);

    auto* summaryLbl = new QLabel(&dlg);
    summaryLbl->setStyleSheet("background: #0f172a; color: #f8fafc; padding: 10px; border-radius: 6px; font-size: 13px; font-weight: 700;");
    root->addWidget(summaryLbl);

    auto* parTable = new QTableWidget(0, 11, &dlg);
    parTable->setHorizontalHeaderLabels({"Over", "0W", "1W", "2W", "3W", "4W", "5W", "6W", "7W", "8W", "9W"});
    parTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    parTable->verticalHeader()->setVisible(false);
    parTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    root->addWidget(parTable, 1);

    int computedTarget = inn1Score + 1;
    auto recompute = [&]() {
        const int s1 = t1ScoreSpin->value();
        const int ov1 = t1OvSpin->value();
        const int ov2 = t2OvSpin->value();
        const int rem = remOvSpin->value();
        const int wk = wktsSpin->value();
        const double g50 = static_cast<double>(g50Spin->value());

        const double r1 = cc::cricket::DlsCalculator::getResource(ov1, 0);
        const double r2 = cc::cricket::DlsCalculator::getResource(ov2, 0);
        computedTarget = cc::cricket::DlsCalculator::calculateRevisedTarget(s1, r1, r2, g50);
        const int curPar = cc::cricket::DlsCalculator::calculateParScore(s1, r1, r2, rem, wk, g50);

        QString statusExtra;
        if (st.currentInningsIndex == 1) {
            const int diff = curSum.totalRuns - curPar;
            statusExtra = diff > 0
                ? QString("   |   Team 2 is AHEAD by %1 runs").arg(diff)
                : (diff < 0 ? QString("   |   Team 2 is BEHIND by %1 runs").arg(-diff) : "   |   Scores LEVEL on DLS");
        }
        summaryLbl->setText(QString("R1: %1%   •   R2: %2%   •   Revised Target: %3   •   Current Par Score: %4%5")
                                .arg(r1, 0, 'f', 1).arg(r2, 0, 'f', 1)
                                .arg(computedTarget).arg(curPar).arg(statusExtra));

        const auto rows = cc::cricket::DlsCalculator::generateParTable(s1, maxOv, ov1, 0, ov2, g50);
        parTable->setRowCount(static_cast<int>(rows.size()));
        for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
            parTable->setItem(r, 0, new QTableWidgetItem(QString("Ov %1").arg(rows[r].oversBowled)));
            for (int w = 0; w <= 9; ++w) {
                auto* item = new QTableWidgetItem(QString::number(rows[r].wickets[w].parScore));
                item->setTextAlignment(Qt::AlignCenter);
                if (st.currentInningsIndex == 1 && rows[r].oversBowled == curSum.completedOvers && w == wk) {
                    item->setBackground(QColor("#059669"));
                    item->setForeground(QColor("#ffffff"));
                }
                parTable->setItem(r, w + 1, item);
            }
        }
    };
    recompute();
    for (auto* sp : {t1ScoreSpin, t1OvSpin, t2OvSpin, remOvSpin, wktsSpin, g50Spin}) {
        connect(sp, QOverload<int>::of(&QSpinBox::valueChanged), &dlg, [&](int) { recompute(); });
    }

    auto* btnRow = new QHBoxLayout();
    auto* applyBtn = new QPushButton("Apply Revised Target to Match", &dlg);
    applyBtn->setStyleSheet("background: #059669; color: #fff; font-weight: 700; padding: 6px 14px; border-radius: 5px;");
    auto* closeBtn = new QPushButton("Close", &dlg);
    btnRow->addStretch();
    btnRow->addWidget(applyBtn);
    btnRow->addWidget(closeBtn);
    root->addLayout(btnRow);

    connect(applyBtn, &QPushButton::clicked, &dlg, [&]() {
        m_engine.setRevisedTarget(computedTarget);
        if (t2OvSpin->value() != st.maxOvers) {
            m_engine.updateRules(st.rules, t2OvSpin->value());
        }
        persistAndSync();
        refreshAllViews();
        emit statusNotification(QString("Applied DLS Revised Target: %1 runs in %2 overs").arg(computedTarget).arg(t2OvSpin->value()));
        dlg.accept();
    });
    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    dlg.exec();
}

void ScoringConsoleWidget::openScorerHandoverDialog() {
    auto& st = m_engine.mutableState();
    if (st.id.empty()) {
        QMessageBox::information(this, "Scorer Session", "Select or create a match first.");
        return;
    }
    const QString curName = QString::fromStdString(st.activeScorerName);
    const QString curSess = QString::fromStdString(st.activeScorerSession);
    const bool heldByMe = (!curSess.isEmpty() && curSess == m_desktopSessionId);

    QDialog dlg(this);
    dlg.setWindowTitle("Multi-Scorer Session Lock & Handover");
    dlg.setMinimumWidth(380);
    auto* lay = new QVBoxLayout(&dlg);
    const QString statusTxt = curName.isEmpty()
        ? "No active scorer lock — any authorized scorer can edit."
        : (heldByMe
               ? QString("Active Scorer: <b>%1 (This Desktop Session)</b>").arg(curName)
               : QString("Currently locked by: <b>%1</b>").arg(curName));
    lay->addWidget(new QLabel(statusTxt, &dlg));

    auto* row = new QHBoxLayout();
    auto* claimBtn = new QPushButton(heldByMe ? "Refresh My Lock" : "🔒 Claim / Take Over Scoring", &dlg);
    claimBtn->setStyleSheet("background: #059669; color: #fff; font-weight: 700; padding: 6px 12px; border-radius: 5px;");
    auto* releaseBtn = new QPushButton("🔓 Release Lock", &dlg);
    row->addWidget(claimBtn);
    row->addWidget(releaseBtn);
    lay->addLayout(row);

    connect(claimBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString myName = (m_pb && !m_pb->userName().isEmpty()) ? m_pb->userName()
                             : (m_pb && !m_pb->userEmail().isEmpty() ? m_pb->userEmail() : "Desktop Scorer");
        const QString expectedSess = QString::fromStdString(st.activeScorerSession);
        st.activeScorerId = m_pb ? m_pb->userId().toStdString() : "desktop";
        st.activeScorerName = myName.toStdString();
        st.activeScorerSession = m_desktopSessionId.toStdString();
        if (m_pb && m_pb->isAuthenticated() && !m_isLocalOnly) {
            m_pb->claimScoringSession(QString::fromStdString(st.id), m_desktopSessionId, expectedSess,
                                      [this, myName](bool ok, const QString& err) {
                                          emit statusNotification(ok ? ("Claimed scoring lock as " + myName)
                                                                     : ("Claim failed: " + err));
                                          refreshAllViews();
                                      });
        } else {
            persistAndSync();
            refreshAllViews();
        }
        dlg.accept();
    });
    connect(releaseBtn, &QPushButton::clicked, &dlg, [&]() {
        st.activeScorerId.clear();
        st.activeScorerName.clear();
        st.activeScorerSession.clear();
        persistAndSync();
        refreshAllViews();
        emit statusNotification("Released scoring lock.");
        dlg.accept();
    });
    dlg.exec();
}

void ScoringConsoleWidget::refreshMatchChat() {
    if (!m_chatList || !m_pb) return;
    const QString mid = QString::fromStdString(m_engine.state().id);
    if (mid.isEmpty() || mid.startsWith("local_")) return;
    m_pb->fetchMatchChat(mid, [this](bool ok, const QJsonArray& items) {
        if (!ok || !m_chatList) return;
        m_chatList->clear();
        for (const auto& v : items) {
            const QJsonObject o = v.toObject();
            const QString who = o.value("userName").toString("User");
            const QString msg = o.value("message").toString(o.value("text").toString());
            QString ts = o.value("created").toString();
            if (ts.size() >= 16) ts = ts.mid(11, 5);
            if (!msg.isEmpty()) {
                m_chatList->addItem(QString("[%1] %2: %3").arg(ts.isEmpty() ? "--:--" : ts, who, msg));
            }
        }
        m_chatList->scrollToBottom();
    });
}

void ScoringConsoleWidget::openEditBallDialog(int inningsIdx, int overIdx, const QString& ballId) {
    const auto& st = m_engine.state();
    if (inningsIdx < 0 || inningsIdx >= static_cast<int>(st.innings.size())) return;
    const auto& inn = st.innings[inningsIdx];
    if (overIdx < 0 || overIdx >= static_cast<int>(inn.overs.size())) return;
    const auto& ov = inn.overs[overIdx];

    const cc::cricket::BallEvent* targetBall = nullptr;
    for (const auto& b : ov.balls) {
        if (QString::fromStdString(b.id) == ballId) { targetBall = &b; break; }
    }
    if (!targetBall) return;

    QDialog dlg(this);
    dlg.setWindowTitle(QString("Edit Delivery (Over %1)").arg(overIdx + 1));
    auto* form = new QFormLayout(&dlg);
    auto* runsSpin = new QSpinBox(&dlg);
    runsSpin->setRange(0, 12);
    runsSpin->setValue(targetBall->runs);
    auto* typeCombo = new QComboBox(&dlg);
    typeCombo->addItems({"Normal", "Wide", "No Ball", "Bye", "Leg Bye", "Penalty"});
    typeCombo->setCurrentText(QString::fromStdString(cc::cricket::ballTypeToString(targetBall->type)));
    auto* wktChk = new QCheckBox("Wicket fell on this ball", &dlg);
    wktChk->setChecked(targetBall->isWicket);
    auto* wktTypeCombo = new QComboBox(&dlg);
    wktTypeCombo->addItems({"Bowled", "Caught", "LBW", "Run Out", "Stumped", "Caught & Bowled", "Hit Wicket", "Retired Hurt", "Retired Out", "Other"});
    if (targetBall->isWicket) {
        wktTypeCombo->setCurrentText(QString::fromStdString(cc::cricket::wicketTypeToString(targetBall->wicketType)));
    }
    auto* assistEdit = new QLineEdit(QString::fromStdString(targetBall->wicketAssistName), &dlg);

    form->addRow("Batter:", new QLabel(QString::fromStdString(m_engine.playerName(targetBall->batsmanId)), &dlg));
    form->addRow("Runs:", runsSpin);
    form->addRow("Ball Type:", typeCombo);
    form->addRow("", wktChk);
    form->addRow("Dismissal Type:", wktTypeCombo);
    form->addRow("Fielder / Assist:", assistEdit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    m_engine.editBall(inningsIdx, overIdx, ballId.toStdString(),
                      runsSpin->value(),
                      cc::cricket::ballTypeFromString(typeCombo->currentText().toStdString()),
                      wktChk->isChecked(),
                      cc::cricket::wicketTypeFromString(wktTypeCombo->currentText().toStdString()),
                      assistEdit->text().trimmed().toStdString());
    persistAndSync();
    refreshAllViews();
    emit statusNotification("Updated delivery in Over " + QString::number(overIdx + 1));
}

void ScoringConsoleWidget::openEditOverDialog(int inningsIdx, int overIdx) {
    const auto& st = m_engine.state();
    if (inningsIdx < 0 || inningsIdx >= static_cast<int>(st.innings.size())) return;
    const auto& inn = st.innings[inningsIdx];
    if (overIdx < 0 || overIdx >= static_cast<int>(inn.overs.size())) return;
    const auto& ov = inn.overs[overIdx];

    QDialog dlg(this);
    dlg.setWindowTitle(QString("Edit Over %1").arg(overIdx + 1));
    dlg.setMinimumWidth(380);
    auto* lay = new QVBoxLayout(&dlg);

    auto* bwRow = new QHBoxLayout();
    bwRow->addWidget(new QLabel("Over Bowler:", &dlg));
    auto* bwCombo = new QComboBox(&dlg);
    int curIdx = 0;
    for (const auto& p : m_engine.bowlingTeam(inningsIdx).players) {
        bwCombo->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
        if (p.id == ov.bowlerId) curIdx = bwCombo->count() - 1;
    }
    bwCombo->setCurrentIndex(curIdx);
    auto* applyBwBtn = new QPushButton("Update Bowler", &dlg);
    bwRow->addWidget(bwCombo, 1);
    bwRow->addWidget(applyBwBtn);
    lay->addLayout(bwRow);

    connect(applyBwBtn, &QPushButton::clicked, &dlg, [&]() {
        m_engine.updateOverBowler(inningsIdx, overIdx, bwCombo->currentData().toString().toStdString());
        persistAndSync();
        refreshAllViews();
        emit statusNotification("Updated bowler for Over " + QString::number(overIdx + 1));
    });

    lay->addWidget(new QLabel("Double-click any delivery below to edit:", &dlg));
    auto* ballList = new QListWidget(&dlg);
    int num = 1;
    for (const auto& b : ov.balls) {
        auto* item = new QListWidgetItem(
            QString("#%1  [%2]  %3  (runs=%4, extras=%5)")
                .arg(num++)
                .arg(QString::fromStdString(b.shortBadge()))
                .arg(QString::fromStdString(m_engine.playerName(b.batsmanId)))
                .arg(b.runs).arg(b.extras),
            ballList);
        item->setData(Qt::UserRole, QString::fromStdString(b.id));
    }
    connect(ballList, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem* item) {
        if (!item) return;
        const QString bid = item->data(Qt::UserRole).toString();
        dlg.accept();
        openEditBallDialog(inningsIdx, overIdx, bid);
    });
    lay->addWidget(ballList);
    dlg.exec();
}

void ScoringConsoleWidget::commitBall(const cc::cricket::BallInput& input) {
    const auto res = m_engine.recordBall(input);
    if (!res.ok) {
        QMessageBox::warning(this, "Cannot Record Ball", QString::fromStdString(res.error));
        return;
    }
    persistAndSync(QString::fromStdString(res.autoEvent));
    refreshAllViews();

    if (res.matchCompleted) {
        QMessageBox::information(this, "Match Completed",
                                 QString::fromStdString(m_engine.state().resultString));
    } else if (res.inningsCompleted && m_engine.state().currentInningsIndex == 0) {
        openSecondInningsDialog();
    }
}

void ScoringConsoleWidget::persistAndSync(const QString& autoEvent) {
    saveLocalBackup();

    const auto& st = m_engine.state();
    const auto sum = m_engine.computeInningsSummary();
    const QString matchId = QString::fromStdString(st.id);
    const QString teamA = QString::fromStdString(st.teamA.name.empty() ? "TEAM A" : st.teamA.name);
    const QString teamB = QString::fromStdString(st.teamB.name.empty() ? "TEAM B" : st.teamB.name);
    const QString scoreText = QString("%1/%2 (%3 ov)").arg(sum.totalRuns).arg(sum.wickets).arg(QString::fromStdString(sum.oversText));
    const QString detailLine = (st.currentInningsIndex == 1 && sum.target > 0)
        ? QString("NEED %1 OFF %2  •  RRR %3").arg(sum.runsNeeded).arg(sum.ballsRemaining).arg(sum.rrr, 0, 'f', 2)
        : QString("CRR %1  •  INNINGS %2").arg(sum.crr, 0, 'f', 2).arg(st.currentInningsIndex + 1);

    QStringList allPlayers;
    for (const auto& p : st.teamA.players) allPlayers << QString::fromStdString(p.name);
    for (const auto& p : st.teamB.players) allPlayers << QString::fromStdString(p.name);
    allPlayers.removeDuplicates();
    allPlayers.sort(Qt::CaseInsensitive);

    // Zero-latency direct in-memory bridge to Broadcast Studio overlays & replay player tags
    emit localScoreUpdated(matchId, teamA, teamB, scoreText,
                           m_isLocalOnly ? "LOCAL SCORING CONSOLE" : "NATIVE SCORING • LIVE SYNC",
                           detailLine, autoEvent,
                           QString::fromStdString(m_engine.playerName(st.strikerId)),
                           QString::fromStdString(m_engine.playerName(st.nonStrikerId)),
                           QString::fromStdString(m_engine.playerName(st.bowlerId)),
                           allPlayers);

    if (!m_isLocalOnly && m_pb && m_pb->isAuthenticated() && !matchId.isEmpty() && !matchId.startsWith("local_")) {
        m_hasPendingLocalWrite = true;
        m_lastLocalWriteMs = QDateTime::currentMSecsSinceEpoch();
        m_syncStatusLbl->setText("⟳ Saving to PocketBase...");
        m_syncStatusLbl->setStyleSheet("color: #38bdf8; font-weight: 700; padding: 3px 8px;");
        const QString expectedSess = QString::fromStdString(st.activeScorerSession);
        const QString baseToken = QString::fromStdString(st.scoreToken);
        m_pb->saveMatchScore(matchId, m_desktopSessionId, expectedSess, baseToken, serializeMatchPatch(st),
                             [this](bool ok, const QString& err, const QJsonObject& resp) {
                                 m_hasPendingLocalWrite = false;
                                 m_lastLocalWriteMs = QDateTime::currentMSecsSinceEpoch();
                                 if (ok) {
                                     auto& cur = m_engine.mutableState();
                                     const QJsonObject matchObj = resp.value("match").toObject();
                                     if (matchObj.contains("scoreVersion")) {
                                         cur.scoreVersion = matchObj.value("scoreVersion").toInt(cur.scoreVersion);
                                     }
                                     if (!matchObj.value("scoreToken").toString().isEmpty()) {
                                         cur.scoreToken = matchObj.value("scoreToken").toString().toStdString();
                                     }
                                     cur.activeScorerSession = m_desktopSessionId.toStdString();
                                     if (m_pb && !m_pb->userName().isEmpty()) {
                                         cur.activeScorerName = m_pb->userName().toStdString();
                                     }
                                     m_syncStatusLbl->setText("● Saved & Synced (PocketBase)");
                                     m_syncStatusLbl->setStyleSheet("color: #10b981; font-weight: 700; padding: 3px 8px;");
                                 } else {
                                     m_syncStatusLbl->setText("⚠ Sync Error: " + err.left(38));
                                     m_syncStatusLbl->setToolTip(err);
                                     m_syncStatusLbl->setStyleSheet("color: #ef4444; font-weight: 700; padding: 3px 8px;");
                                     emit statusNotification("Score sync error: " + err);
                                 }
                             });
    } else {
        m_syncStatusLbl->setText("● Saved Locally");
        m_syncStatusLbl->setStyleSheet("color: #f59e0b; font-weight: 700; padding: 3px 8px;");
    }
}

void ScoringConsoleWidget::saveLocalBackup() const {
    const auto& st = m_engine.state();
    if (st.id.empty()) return;
    QFile f(offlineMatchesDir() + "/" + QString::fromStdString(st.id) + ".json");
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(serializeFullMatch(st)).toJson(QJsonDocument::Indented));
    }
}

bool ScoringConsoleWidget::tryLoadLocalBackup(const QString& matchId) {
    QFile f(offlineMatchesDir() + "/" + matchId + ".json");
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
    if (obj.isEmpty()) return false;
    m_engine.setState(parseMatchFromJson(obj));
    refreshAllViews();
    return true;
}

void ScoringConsoleWidget::refreshAllViews() {
    const auto& st = m_engine.state();
    const auto sum = m_engine.computeInningsSummary();

    if (st.id.empty()) {
        m_matchTitleLbl->setText("SELECT A LIVE MATCH OR CLICK '+ NEW MATCH'");
        m_scoreBigLbl->setText("0/0");
        m_oversBigLbl->setText("(0.0 ov)");
        m_ratesLbl->setText("Ready to score");
        m_freeHitBadge->hide();
        m_resultBadge->hide();
    } else {
        const auto& batTeam = m_engine.battingTeam();
        const auto& bowlTeam = m_engine.bowlingTeam();
        m_matchTitleLbl->setText(QString("%1  vs  %2  •  %3 (%4 ov)  •  INNINGS %5")
                                     .arg(QString::fromStdString(batTeam.name).toUpper(),
                                          QString::fromStdString(bowlTeam.name).toUpper(),
                                          QString::fromStdString(st.type))
                                     .arg(st.maxOvers)
                                     .arg(st.currentInningsIndex + 1));
        m_scoreBigLbl->setText(QString("%1/%2").arg(sum.totalRuns).arg(sum.wickets));
        m_oversBigLbl->setText(QString("(%1 / %2 ov)").arg(QString::fromStdString(sum.oversText)).arg(st.maxOvers));

        QString rateText = QString("CRR %1  •  P'ship %2 (%3)")
                               .arg(sum.crr, 0, 'f', 2)
                               .arg(sum.partnershipRuns)
                               .arg(sum.partnershipBalls);
        if (st.currentInningsIndex == 1 && sum.target > 0) {
            rateText = QString("Target %1  •  Need %2 off %3  •  RRR %4  •  %5")
                           .arg(sum.target).arg(sum.runsNeeded).arg(sum.ballsRemaining)
                           .arg(sum.rrr, 0, 'f', 2).arg(rateText);
        }
        m_ratesLbl->setText(rateText);
        m_freeHitBadge->setVisible(st.isFreeHit);
        if (m_freeHitToggleBtn) {
            m_freeHitToggleBtn->blockSignals(true);
            m_freeHitToggleBtn->setChecked(st.isFreeHit);
            m_freeHitToggleBtn->blockSignals(false);
        }
        if (m_playStatusBadge) {
            const bool showStatus = (!st.playStatus.empty() && st.playStatus != "Playing");
            m_playStatusBadge->setVisible(showStatus);
            if (showStatus) m_playStatusBadge->setText(QString::fromStdString(st.playStatus).toUpper());
        }
        if (!st.resultString.empty()) {
            m_resultBadge->setText(QString::fromStdString(st.resultString));
            m_resultBadge->show();
        } else {
            m_resultBadge->hide();
        }
    }

    if (m_scorerLockBtn) {
        if (st.activeScorerName.empty()) {
            m_scorerLockBtn->setText("🔓 Scorer Open");
            m_scorerLockBtn->setStyleSheet("font-weight: 700; padding: 4px 10px; border-radius: 5px; background: rgba(148,163,184,0.16); border: 1px solid rgba(148,163,184,0.3);");
        } else if (QString::fromStdString(st.activeScorerSession) == m_desktopSessionId) {
            m_scorerLockBtn->setText("🔒 Active: You");
            m_scorerLockBtn->setStyleSheet("font-weight: 700; padding: 4px 10px; border-radius: 5px; background: #059669; color: #fff; border: 1px solid #34d399;");
        } else {
            m_scorerLockBtn->setText("🔒 " + QString::fromStdString(st.activeScorerName));
            m_scorerLockBtn->setStyleSheet("font-weight: 700; padding: 4px 10px; border-radius: 5px; background: #b45309; color: #fff; border: 1px solid #fbbf24;");
        }
    }

    // Rebuild clickable This Over pills (click any ball to edit!)
    if (auto* lay = qobject_cast<QHBoxLayout*>(m_overBallsStrip->layout())) {
        while (lay->count() > 0) {
            auto* item = lay->takeAt(0);
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        const int curInn = st.currentInningsIndex;
        const int curOverIdx = (curInn >= 0 && curInn < static_cast<int>(st.innings.size()) && !st.innings[curInn].overs.empty())
            ? static_cast<int>(st.innings[curInn].overs.size()) - 1
            : -1;
        for (const auto& b : sum.currentOverBalls) {
            auto* pill = new QPushButton(QString::fromStdString(b.shortBadge()), m_overBallsStrip);
            pill->setCursor(Qt::PointingHandCursor);
            pill->setToolTip("Click to edit this delivery");
            QString bg = "#334155";
            if (b.isWicket) bg = "#dc2626";
            else if (b.runs == 6 && (b.type == cc::cricket::BallType::Normal || b.type == cc::cricket::BallType::NoBall)) bg = "#d97706";
            else if (b.runs == 4 && (b.type == cc::cricket::BallType::Normal || b.type == cc::cricket::BallType::NoBall)) bg = "#059669";
            else if (b.type == cc::cricket::BallType::Wide || b.type == cc::cricket::BallType::NoBall) bg = "#b45309";
            pill->setStyleSheet(QString("QPushButton { background: %1; color: #fff; font-weight: 800; font-size: 12px; "
                                        "padding: 3px 9px; border-radius: 10px; min-width: 22px; border: none; }"
                                        "QPushButton:hover { border: 1px solid #fff; }").arg(bg));
            const QString bid = QString::fromStdString(b.id);
            connect(pill, &QPushButton::clicked, this, [this, curInn, curOverIdx, bid]() {
                if (curOverIdx >= 0) openEditBallDialog(curInn, curOverIdx, bid);
            });
            lay->addWidget(pill);
        }
    }

    refreshCreaseControls();
    refreshScorecardTable();
    refreshBallByBallLog();
    refreshPlayersTab();

    // Update Wagon Wheel, Pitch Map, Analytics & any open detachable popout windows
    std::vector<cc::cricket::BallEvent> allInnBalls;
    if (st.currentInningsIndex >= 0 && st.currentInningsIndex < static_cast<int>(st.innings.size())) {
        for (const auto& ov : st.innings[st.currentInningsIndex].overs) {
            for (const auto& b : ov.balls) allInnBalls.push_back(b);
        }
    }
    if (m_wagonCanvas) m_wagonCanvas->setBalls(allInnBalls);
    if (m_pitchCanvas) m_pitchCanvas->setBalls(allInnBalls);
    if (m_analysisWidget) m_analysisWidget->updateFromEngine(m_engine);
    if (m_scoreboardPopout && m_scoreboardPopout->isVisible()) m_scoreboardPopout->updateFromEngine(m_engine);
    if (m_analysisPopout && m_analysisPopout->isVisible()) m_analysisPopout->updateFromEngine(m_engine);
    if (m_trackerPopout && m_trackerPopout->isVisible()) m_trackerPopout->updateFromEngine(m_engine);
}

void ScoringConsoleWidget::refreshCreaseControls() {
    m_updatingCombos = true;
    const auto& st = m_engine.state();
    const auto& batTeam = m_engine.battingTeam();
    const auto& bowlTeam = m_engine.bowlingTeam();

    auto fillPlayers = [](QComboBox* combo, const std::vector<cc::cricket::PlayerInfo>& list, const std::string& selectedId) {
        combo->clear();
        combo->addItem("-- Select --", "");
        int selIdx = 0;
        for (const auto& p : list) {
            combo->addItem(QString::fromStdString(p.name), QString::fromStdString(p.id));
            if (p.id == selectedId) selIdx = combo->count() - 1;
        }
        combo->setCurrentIndex(selIdx);
    };

    fillPlayers(m_strikerCombo, batTeam.players, st.strikerId);
    fillPlayers(m_nonStrikerCombo, batTeam.players, st.nonStrikerId);
    fillPlayers(m_bowlerCombo, bowlTeam.players, st.bowlerId);

    auto fmtBat = [&](const std::string& pid) {
        if (auto bs = m_engine.batterStatFor(pid)) {
            return QString("%1 (%2) • %3x4 %4x6 • SR %5")
                .arg(bs->runs).arg(bs->balls).arg(bs->fours).arg(bs->sixes).arg(bs->strikeRate(), 0, 'f', 1);
        }
        return QString("0 (0) • 0x4 0x6 • SR 0.0");
    };
    m_strikerStatLbl->setText(fmtBat(st.strikerId));
    m_nonStrikerStatLbl->setText(fmtBat(st.nonStrikerId));

    if (auto bws = m_engine.bowlerStatFor(st.bowlerId)) {
        m_bowlerStatLbl->setText(QString("%1-%2-%3-%4 • Econ %5")
                                     .arg(QString::fromStdString(bws->oversText(st.rules.ballsPerOver)))
                                     .arg(bws->maidens).arg(bws->runsConceded).arg(bws->wickets)
                                     .arg(bws->economy(st.rules.ballsPerOver), 0, 'f', 2));
    } else {
        m_bowlerStatLbl->setText("0.0-0-0-0 • Econ 0.00");
    }

    m_newBowlerHintLbl->setVisible(m_engine.needsNewBowler());

    m_scorecardInningsCombo->clear();
    for (int i = 0; i < static_cast<int>(st.innings.size()); ++i) {
        const auto& bt = m_engine.battingTeam(i);
        m_scorecardInningsCombo->addItem(QString("Innings %1 — %2").arg(i + 1).arg(QString::fromStdString(bt.name)), i);
    }
    if (m_viewInningsIndex >= 0 && m_viewInningsIndex < m_scorecardInningsCombo->count()) {
        m_scorecardInningsCombo->setCurrentIndex(m_viewInningsIndex);
    }
    m_updatingCombos = false;
}

void ScoringConsoleWidget::refreshScorecardTable() {
    const auto& st = m_engine.state();
    if (st.innings.empty()) {
        m_battingTable->setRowCount(0);
        m_bowlingTable->setRowCount(0);
        return;
    }
    const int idx = std::clamp(m_viewInningsIndex, 0, static_cast<int>(st.innings.size()) - 1);
    const auto batters = m_engine.computeBatterStats(idx);
    const auto bowlers = m_engine.computeBowlerStats(idx);
    const auto sum = m_engine.computeInningsSummary(idx);

    m_battingTable->setRowCount(static_cast<int>(batters.size()));
    for (int r = 0; r < static_cast<int>(batters.size()); ++r) {
        const auto& b = batters[r];
        QString name = QString::fromStdString(b.playerName);
        if (idx == st.currentInningsIndex && b.playerId == st.strikerId) name += " *";
        m_battingTable->setItem(r, 0, new QTableWidgetItem(name));
        m_battingTable->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(b.hasBatted ? b.dismissalText : "yet to bat")));
        m_battingTable->setItem(r, 2, new QTableWidgetItem(QString::number(b.runs)));
        m_battingTable->setItem(r, 3, new QTableWidgetItem(QString::number(b.balls)));
        m_battingTable->setItem(r, 4, new QTableWidgetItem(QString::number(b.fours)));
        m_battingTable->setItem(r, 5, new QTableWidgetItem(QString::number(b.sixes)));
        m_battingTable->setItem(r, 6, new QTableWidgetItem(QString::number(b.strikeRate(), 'f', 1)));
    }

    m_extrasSummaryLbl->setText(QString("Extras: %1  (Wd %2, Nb %3, B %4, Lb %5, Pen %6)   |   Total: %7/%8 (%9 ov)")
                                    .arg(sum.extrasTotal).arg(sum.wides).arg(sum.noBalls)
                                    .arg(sum.byes).arg(sum.legByes).arg(sum.penalties)
                                    .arg(sum.totalRuns).arg(sum.wickets).arg(QString::fromStdString(sum.oversText)));

    m_bowlingTable->setRowCount(static_cast<int>(bowlers.size()));
    for (int r = 0; r < static_cast<int>(bowlers.size()); ++r) {
        const auto& bw = bowlers[r];
        m_bowlingTable->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(bw.playerName)));
        m_bowlingTable->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(bw.oversText(st.rules.ballsPerOver))));
        m_bowlingTable->setItem(r, 2, new QTableWidgetItem(QString::number(bw.maidens)));
        m_bowlingTable->setItem(r, 3, new QTableWidgetItem(QString::number(bw.runsConceded)));
        m_bowlingTable->setItem(r, 4, new QTableWidgetItem(QString::number(bw.wickets)));
        m_bowlingTable->setItem(r, 5, new QTableWidgetItem(QString::number(bw.economy(st.rules.ballsPerOver), 'f', 2)));
    }
}

void ScoringConsoleWidget::refreshBallByBallLog() {
    m_ballLogList->clear();
    const auto& st = m_engine.state();
    if (st.currentInningsIndex < 0 || st.currentInningsIndex >= static_cast<int>(st.innings.size())) return;
    const auto& overs = st.innings[st.currentInningsIndex].overs;
    for (int oi = static_cast<int>(overs.size()) - 1; oi >= 0; --oi) {
        const auto& ov = overs[oi];
        QStringList badges;
        for (const auto& b : ov.balls) badges << QString::fromStdString(b.shortBadge());
        const QString line = QString("Over %1 (%2) — %3 runs, %4 wkts  |  %5")
                                 .arg(oi + 1)
                                 .arg(QString::fromStdString(m_engine.playerName(ov.bowlerId)))
                                 .arg(ov.totalRuns())
                                 .arg(ov.wicketsCount())
                                 .arg(badges.join("  "));
        auto* item = new QListWidgetItem(line, m_ballLogList);
        item->setData(Qt::UserRole, oi);
    }
}

void ScoringConsoleWidget::refreshPlayersTab() {
    if (!m_teamAPlayersList || !m_teamBPlayersList) return;
    const auto& st = m_engine.state();
    m_teamAPlayersHdr->setText(QString::fromStdString(st.teamA.name.empty() ? "Team A" : st.teamA.name)
                               + QString(" (%1)").arg(st.teamA.players.size()));
    m_teamBPlayersHdr->setText(QString::fromStdString(st.teamB.name.empty() ? "Team B" : st.teamB.name)
                               + QString(" (%1)").arg(st.teamB.players.size()));

    auto fill = [](QListWidget* list, const cc::cricket::TeamInfo& team,
                   const std::string& capId, const std::string& wkId) {
        list->clear();
        int idx = 1;
        for (const auto& p : team.players) {
            QString label = QString("%1. %2").arg(idx++).arg(QString::fromStdString(p.name));
            if (!capId.empty() && p.id == capId) label += "  [C]";
            if ((!wkId.empty() && p.id == wkId) || p.isWicketKeeper) label += "  [WK]";
            auto* item = new QListWidgetItem(label, list);
            item->setData(Qt::UserRole, QString::fromStdString(p.id));
        }
    };
    fill(m_teamAPlayersList, st.teamA, st.rules.teamACaptainId, st.rules.teamAWicketKeeperId);
    fill(m_teamBPlayersList, st.teamB, st.rules.teamBCaptainId, st.rules.teamBWicketKeeperId);
}

cc::cricket::MatchState ScoringConsoleWidget::parseMatchFromJson(const QJsonObject& rec) {
    cc::cricket::MatchState st;
    st.id = rec.value("id").toString().toStdString();
    st.type = rec.value("type").toString("T20").toStdString();
    st.maxOvers = rec.value("maxOvers").toInt(rec.value("totalOvers").toInt(20));
    st.status = rec.value("status").toString("Live").toStdString();
    st.playStatus = rec.value("playStatus").toString("Playing").toStdString();
    st.tossWinnerId = rec.value("tossWinnerId").toString().toStdString();
    st.tossChoice = rec.value("tossChoice").toString(rec.value("tossDecision").toString("Bat")).toStdString();
    st.strikerId = rec.value("strikerId").toString().toStdString();
    st.nonStrikerId = rec.value("nonStrikerId").toString().toStdString();
    st.bowlerId = rec.value("bowlerId").toString().toStdString();
    st.currentInningsIndex = rec.value("currentInningsIndex").toInt(0);
    st.isFreeHit = rec.value("isFreeHit").toBool(false);
    st.targetRuns = rec.value("targetRuns").toInt(0);
    st.winnerId = rec.value("winnerId").toString().toStdString();
    st.resultString = rec.value("resultString").toString().toStdString();
    st.venue = rec.value("venue").toString().toStdString();
    st.date = rec.value("date").toString().toStdString();
    st.scoreVersion = rec.value("scoreVersion").toInt(0);
    st.scoreToken = rec.value("scoreToken").toString().toStdString();
    st.activeScorerId = rec.value("activeScorerId").toString().toStdString();
    st.activeScorerName = rec.value("activeScorerName").toString().toStdString();
    st.activeScorerSession = rec.value("activeScorerSession").toString().toStdString();

    const QJsonObject rulesObj = rec.value("rules").toObject();
    if (!rulesObj.isEmpty()) {
        st.rules.ballsPerOver = std::max(1, rulesObj.value("ballsPerOver").toInt(6));
        st.rules.maxPlayers = std::max(2, rulesObj.value("maxPlayers").toInt(11));
        st.rules.unlimitedBatters = rulesObj.value("unlimitedBatters").toBool(false);
        st.rules.maxOversPerBowler = rulesObj.value("maxOversPerBowler").toInt(0);
        st.rules.hasFreeHits = rulesObj.value("hasFreeHits").toBool(true);
        st.rules.simpleExtras = rulesObj.value("simpleExtras").toBool(false);
        st.rules.allottedInningsMinutes = rulesObj.value("allottedInningsMinutes").toInt(85);
        st.rules.teamACaptainId = rulesObj.value("teamACaptainId").toString().toStdString();
        st.rules.teamBCaptainId = rulesObj.value("teamBCaptainId").toString().toStdString();
        st.rules.teamAWicketKeeperId = rulesObj.value("teamAWicketKeeperId").toString().toStdString();
        st.rules.teamBWicketKeeperId = rulesObj.value("teamBWicketKeeperId").toString().toStdString();
    }

    auto parseTeam = [](const QJsonObject& tObj, const QString& fallbackId, const QString& fallbackName) {
        cc::cricket::TeamInfo t;
        t.id = tObj.value("id").toString(fallbackId).toStdString();
        t.name = tObj.value("name").toString(fallbackName).toStdString();
        t.shortName = tObj.value("shortName").toString().toStdString();
        t.color = tObj.value("color").toString().toStdString();
        for (const auto& pv : tObj.value("players").toArray()) {
            const QJsonObject po = pv.toObject();
            cc::cricket::PlayerInfo p;
            p.id = po.value("id").toString().toStdString();
            p.name = po.value("name").toString().toStdString();
            p.role = po.value("role").toString().toStdString();
            p.isWicketKeeper = po.value("isWicketKeeper").toBool(false);
            if (!p.id.empty()) t.players.push_back(std::move(p));
        }
        return t;
    };

    const QJsonObject exp = rec.value("expand").toObject();
    const QJsonObject tAObj = !exp.value("teamA").toObject().isEmpty() ? exp.value("teamA").toObject() : rec.value("teamA").toObject();
    const QJsonObject tBObj = !exp.value("teamB").toObject().isEmpty() ? exp.value("teamB").toObject() : rec.value("teamB").toObject();
    st.teamA = parseTeam(tAObj, rec.value("teamA").toString("teamA"), "Team A");
    st.teamB = parseTeam(tBObj, rec.value("teamB").toString("teamB"), "Team B");

    for (const auto& iv : rec.value("innings").toArray()) {
        const QJsonObject io = iv.toObject();
        cc::cricket::InningsData inn;
        inn.id = io.value("id").toString().toStdString();
        inn.battingTeamId = io.value("battingTeamId").toString().toStdString();
        inn.bowlingTeamId = io.value("bowlingTeamId").toString().toStdString();
        inn.wickets = io.value("wickets").toInt(0);
        inn.totalRuns = io.value("totalRuns").toInt(0);
        inn.penaltyRuns = io.value("penaltyRuns").toInt(0);
        inn.isCompleted = io.value("isCompleted").toBool(false);
        inn.declared = io.value("declared").toBool(false);
        inn.revisedTarget = io.value("revisedTarget").toInt(0);
        for (const auto& bo : io.value("battingOrder").toArray()) {
            inn.battingOrder.push_back(bo.toString().toStdString());
        }
        for (const auto& ovVal : io.value("overs").toArray()) {
            const QJsonObject oo = ovVal.toObject();
            cc::cricket::OverData ov;
            ov.id = oo.value("id").toString().toStdString();
            ov.bowlerId = oo.value("bowlerId").toString().toStdString();
            for (const auto& bv : oo.value("balls").toArray()) {
                const QJsonObject bo = bv.toObject();
                cc::cricket::BallEvent b;
                b.id = bo.value("id").toString().toStdString();
                b.batsmanId = bo.value("batsmanId").toString().toStdString();
                b.nonStrikerId = bo.value("nonStrikerId").toString().toStdString();
                b.bowlerId = bo.value("bowlerId").toString().toStdString();
                b.runs = bo.value("runs").toInt(0);
                b.extras = bo.value("extras").toInt(0);
                b.type = cc::cricket::ballTypeFromString(bo.value("type").toString("Normal").toStdString());
                b.isWicket = bo.value("isWicket").toBool(false);
                b.wicketType = cc::cricket::wicketTypeFromString(bo.value("wicketType").toString().toStdString());
                b.wicketPlayerId = bo.value("wicketPlayerId").toString().toStdString();
                b.wicketAssistId = bo.value("wicketAssistId").toString().toStdString();
                b.wicketAssistName = bo.value("wicketAssistName").toString().toStdString();
                b.isExtraBall = bo.value("isExtraBall").toBool(false);
                b.prevStrikerId = bo.value("prevStrikerId").toString().toStdString();
                b.prevNonStrikerId = bo.value("prevNonStrikerId").toString().toStdString();
                b.prevBowlerId = bo.value("prevBowlerId").toString().toStdString();
                const QJsonObject sl = bo.value("shotLocation").toObject();
                if (!sl.isEmpty()) {
                    b.shotLocation = {sl.value("x").toDouble(), sl.value("y").toDouble(), true};
                }
                const QJsonObject pl = bo.value("pitchLocation").toObject();
                if (!pl.isEmpty()) {
                    b.pitchLocation = {pl.value("x").toDouble(), pl.value("y").toDouble(), true};
                }
                if (bo.contains("shotAngle")) b.shotAngle = bo.value("shotAngle").toDouble(-1.0);
                b.shotType = bo.value("shotType").toString().toStdString();
                b.footwork = bo.value("footwork").toString().toStdString();
                ov.balls.push_back(std::move(b));
            }
            inn.overs.push_back(std::move(ov));
        }
        st.innings.push_back(std::move(inn));
    }
    return st;
}

QJsonObject ScoringConsoleWidget::serializeMatchPatch(const cc::cricket::MatchState& st) {
    QJsonArray inningsArr;
    for (const auto& inn : st.innings) {
        QJsonObject io;
        io["id"] = QString::fromStdString(inn.id);
        io["battingTeamId"] = QString::fromStdString(inn.battingTeamId);
        io["bowlingTeamId"] = QString::fromStdString(inn.bowlingTeamId);
        io["wickets"] = inn.wickets;
        io["totalRuns"] = inn.totalRuns;
        io["penaltyRuns"] = inn.penaltyRuns;
        io["isCompleted"] = inn.isCompleted;
        io["declared"] = inn.declared;
        if (inn.revisedTarget > 0) io["revisedTarget"] = inn.revisedTarget;

        QJsonArray orderArr;
        for (const auto& pid : inn.battingOrder) orderArr.append(QString::fromStdString(pid));
        io["battingOrder"] = orderArr;

        QJsonArray oversArr;
        for (const auto& ov : inn.overs) {
            QJsonObject oo;
            oo["id"] = QString::fromStdString(ov.id);
            oo["bowlerId"] = QString::fromStdString(ov.bowlerId);
            QJsonArray ballsArr;
            for (const auto& b : ov.balls) {
                QJsonObject bo;
                bo["id"] = QString::fromStdString(b.id);
                bo["batsmanId"] = QString::fromStdString(b.batsmanId);
                bo["nonStrikerId"] = QString::fromStdString(b.nonStrikerId);
                bo["bowlerId"] = QString::fromStdString(b.bowlerId);
                bo["runs"] = b.runs;
                bo["extras"] = b.extras;
                bo["type"] = QString::fromStdString(cc::cricket::ballTypeToString(b.type));
                bo["isWicket"] = b.isWicket;
                if (b.isWicket) {
                    bo["wicketType"] = QString::fromStdString(cc::cricket::wicketTypeToString(b.wicketType));
                    bo["wicketPlayerId"] = QString::fromStdString(b.wicketPlayerId);
                    if (!b.wicketAssistId.empty()) bo["wicketAssistId"] = QString::fromStdString(b.wicketAssistId);
                    if (!b.wicketAssistName.empty()) bo["wicketAssistName"] = QString::fromStdString(b.wicketAssistName);
                }
                bo["isExtraBall"] = b.isExtraBall;
                if (!b.prevStrikerId.empty()) bo["prevStrikerId"] = QString::fromStdString(b.prevStrikerId);
                if (!b.prevNonStrikerId.empty()) bo["prevNonStrikerId"] = QString::fromStdString(b.prevNonStrikerId);
                if (!b.prevBowlerId.empty()) bo["prevBowlerId"] = QString::fromStdString(b.prevBowlerId);
                if (b.shotLocation.valid) {
                    QJsonObject sl;
                    sl["x"] = b.shotLocation.x;
                    sl["y"] = b.shotLocation.y;
                    bo["shotLocation"] = sl;
                }
                if (b.pitchLocation.valid) {
                    QJsonObject pl;
                    pl["x"] = b.pitchLocation.x;
                    pl["y"] = b.pitchLocation.y;
                    bo["pitchLocation"] = pl;
                }
                if (b.shotAngle >= 0.0) bo["shotAngle"] = b.shotAngle;
                if (!b.shotType.empty()) bo["shotType"] = QString::fromStdString(b.shotType);
                if (!b.footwork.empty()) bo["footwork"] = QString::fromStdString(b.footwork);
                ballsArr.append(bo);
            }
            oo["balls"] = ballsArr;
            oversArr.append(oo);
        }
        io["overs"] = oversArr;
        inningsArr.append(io);
    }

    QJsonObject patch;
    patch["innings"] = inningsArr;
    patch["currentInningsIndex"] = st.currentInningsIndex;
    patch["strikerId"] = QString::fromStdString(st.strikerId);
    patch["nonStrikerId"] = QString::fromStdString(st.nonStrikerId);
    patch["bowlerId"] = QString::fromStdString(st.bowlerId);
    patch["isFreeHit"] = st.isFreeHit;
    patch["status"] = QString::fromStdString(st.status);
    patch["playStatus"] = QString::fromStdString(st.playStatus);
    patch["scoreVersion"] = st.scoreVersion;
    patch["activeScorerId"] = QString::fromStdString(st.activeScorerId);
    patch["activeScorerName"] = QString::fromStdString(st.activeScorerName);
    patch["activeScorerSession"] = QString::fromStdString(st.activeScorerSession);
    patch["maxOvers"] = st.maxOvers;
    patch["isAbandoned"] = st.isAbandoned;
    if (!st.abandonedReason.empty()) patch["abandonedReason"] = QString::fromStdString(st.abandonedReason);
    if (st.targetRuns > 0) patch["targetRuns"] = st.targetRuns;
    if (!st.winnerId.empty()) patch["winnerId"] = QString::fromStdString(st.winnerId);
    if (!st.resultString.empty()) patch["resultString"] = QString::fromStdString(st.resultString);

    QJsonObject rulesObj;
    rulesObj["ballsPerOver"] = st.rules.ballsPerOver;
    rulesObj["maxPlayers"] = st.rules.maxPlayers;
    rulesObj["unlimitedBatters"] = st.rules.unlimitedBatters;
    rulesObj["maxOversPerBowler"] = st.rules.maxOversPerBowler;
    rulesObj["hasFreeHits"] = st.rules.hasFreeHits;
    rulesObj["simpleExtras"] = st.rules.simpleExtras;
    rulesObj["allottedInningsMinutes"] = st.rules.allottedInningsMinutes;
    if (!st.rules.teamACaptainId.empty()) rulesObj["teamACaptainId"] = QString::fromStdString(st.rules.teamACaptainId);
    if (!st.rules.teamBCaptainId.empty()) rulesObj["teamBCaptainId"] = QString::fromStdString(st.rules.teamBCaptainId);
    if (!st.rules.teamAWicketKeeperId.empty()) rulesObj["teamAWicketKeeperId"] = QString::fromStdString(st.rules.teamAWicketKeeperId);
    if (!st.rules.teamBWicketKeeperId.empty()) rulesObj["teamBWicketKeeperId"] = QString::fromStdString(st.rules.teamBWicketKeeperId);
    patch["rules"] = rulesObj;

    if (!st.events.empty()) {
        QJsonArray evArr;
        for (const auto& ev : st.events) {
            QJsonObject eo;
            eo["id"] = QString::fromStdString(ev.id);
            eo["type"] = QString::fromStdString(ev.type);
            eo["timestamp"] = QString::fromStdString(ev.timestamp);
            eo["reason"] = QString::fromStdString(ev.reason);
            evArr.append(eo);
        }
        patch["events"] = evArr;
    }
    return patch;
}

QJsonObject ScoringConsoleWidget::serializeFullMatch(const cc::cricket::MatchState& st) {
    QJsonObject obj = serializeMatchPatch(st);
    obj["id"] = QString::fromStdString(st.id);
    obj["type"] = QString::fromStdString(st.type);
    obj["maxOvers"] = st.maxOvers;
    obj["tossWinnerId"] = QString::fromStdString(st.tossWinnerId);
    obj["tossChoice"] = QString::fromStdString(st.tossChoice);
    obj["venue"] = QString::fromStdString(st.venue);
    obj["date"] = QString::fromStdString(st.date);

    auto serTeam = [](const cc::cricket::TeamInfo& t) {
        QJsonObject to;
        to["id"] = QString::fromStdString(t.id);
        to["name"] = QString::fromStdString(t.name);
        to["shortName"] = QString::fromStdString(t.shortName);
        QJsonArray pa;
        for (const auto& p : t.players) {
            QJsonObject po;
            po["id"] = QString::fromStdString(p.id);
            po["name"] = QString::fromStdString(p.name);
            po["role"] = QString::fromStdString(p.role);
            po["isWicketKeeper"] = p.isWicketKeeper;
            pa.append(po);
        }
        to["players"] = pa;
        return to;
    };
    obj["teamA"] = serTeam(st.teamA);
    obj["teamB"] = serTeam(st.teamB);
    return obj;
}
