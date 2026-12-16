#include "MainWindow.h"
#include "AuthDialog.h"
#include "YouTubeBroadcastDialog.h"
#include "D3D11ViewportWidget.h"
#include "StudioConfig.h"
#include "BroadcastSlateSource.h"
#include "MatchGraphicSource.h"
#include "ImageSlideshowSource.h"
#include "SocialWebDockWidget.h"
#include "VideoSwitcherWidget.h"
#include "WebBrowserVideoSource.h"

#include <QApplication>
#include <QBoxLayout>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_set>

namespace {

// Responsive wrapping layout so dock controls automatically reflow across rows
// whether docked wide on top/bottom or narrow on left/right sidebars.
class FlowLayout : public QLayout {
public:
    explicit FlowLayout(QWidget* parent = nullptr, int margin = 0, int hSpacing = 4, int vSpacing = 4)
        : QLayout(parent), m_hSpace(hSpacing), m_vSpace(vSpacing) {
        setContentsMargins(margin, margin, margin, margin);
    }
    ~FlowLayout() override {
        QLayoutItem* item = nullptr;
        while ((item = takeAt(0)) != nullptr) delete item;
    }

    void addItem(QLayoutItem* item) override { m_items.append(item); }
    int count() const override { return m_items.size(); }
    QLayoutItem* itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem* takeAt(int index) override {
        if (index >= 0 && index < m_items.size()) return m_items.takeAt(index);
        return nullptr;
    }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
    void setGeometry(const QRect& rect) override {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override {
        QSize size;
        for (const QLayoutItem* item : m_items) {
            if (item->widget() && item->widget()->isHidden()) continue;
            size = size.expandedTo(item->minimumSize());
        }
        const QMargins m = contentsMargins();
        size += QSize(m.left() + m.right(), m.top() + m.bottom());
        return size;
    }

private:
    int doLayout(const QRect& rect, bool testOnly) const {
        const QMargins m = contentsMargins();
        const QRect effective = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = effective.x();
        int y = effective.y();
        int lineHeight = 0;

        for (QLayoutItem* item : m_items) {
            if (item->widget() && item->widget()->isHidden()) continue;
            QSize hint = item->sizeHint();
            const int availW = std::max(40, effective.width());
            if (hint.width() > availW) hint.setWidth(availW);
            int nextX = x + hint.width() + m_hSpace;
            if (nextX - m_hSpace > effective.right() && lineHeight > 0) {
                x = effective.x();
                y = y + lineHeight + m_vSpace;
                nextX = x + hint.width() + m_hSpace;
                lineHeight = 0;
            }
            if (!testOnly) item->setGeometry(QRect(QPoint(x, y), hint));
            x = nextX;
            lineHeight = std::max(lineHeight, hint.height());
        }
        return y + lineHeight - rect.y() + m.bottom();
    }

    QList<QLayoutItem*> m_items;
    int m_hSpace = 4;
    int m_vSpace = 4;
};

QScrollArea* wrapDockScrollable(QWidget* content) {
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumSize(100, 60);
    scroll->setWidget(content);
    return scroll;
}

// Orientation-adaptive container for dockable toolbars/panels (Stingers, Transitions, etc.)
// Automatically switches between Horizontal (Top/Bottom dock or wide) and Vertical (Left/Right/Center column or tall).
class AdaptiveDockPanel : public QWidget {
public:
    explicit AdaptiveDockPanel(QWidget* parent = nullptr) : QWidget(parent) {
        m_layout = new QBoxLayout(QBoxLayout::TopToBottom, this);
        m_layout->setContentsMargins(6, 6, 6, 6);
        m_layout->setSpacing(6);
    }

    QBoxLayout* boxLayout() const { return m_layout; }

    void setOnOrientationChanged(std::function<void(Qt::Orientation)> cb) {
        m_onChanged = std::move(cb);
    }

    void setOrientationHint(Qt::Orientation o) {
        m_hasHint = true;
        applyOrientation(o);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        const int w = width();
        const int h = height();
        if (w < 30 || h < 30) return;
        if (w > h * 1.35) {
            applyOrientation(Qt::Horizontal);
        } else if (h > w * 1.20) {
            applyOrientation(Qt::Vertical);
        } else if (!m_hasHint) {
            applyOrientation((w >= h) ? Qt::Horizontal : Qt::Vertical);
        }
    }

private:
    void applyOrientation(Qt::Orientation o) {
        if (m_orientation == o && m_initialized) return;
        m_orientation = o;
        m_initialized = true;
        m_layout->setDirection(o == Qt::Horizontal ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        if (m_onChanged) m_onChanged(o);
    }

    QBoxLayout* m_layout = nullptr;
    Qt::Orientation m_orientation = Qt::Vertical;
    bool m_hasHint = false;
    bool m_initialized = false;
    std::function<void(Qt::Orientation)> m_onChanged;
};

} // namespace

#include <QClipboard>
#include <QGuiApplication>
#include <QPlainTextEdit>
#include <QMutex>
#include <QMutexLocker>

namespace {
QMutex g_errorLogMutex;
QStringList g_errorLogEntries;
QtMessageHandler g_prevMsgHandler = nullptr;

void desktopProMsgHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
        const char* tag = (type == QtWarningMsg) ? "WARN" : (type == QtCriticalMsg ? "ERROR" : "FATAL");
        const QString line = QString("[%1] [%2] %3")
            .arg(QDateTime::currentDateTime().toString("HH:mm:ss"), tag, msg);
        {
            QMutexLocker lk(&g_errorLogMutex);
            g_errorLogEntries.append(line);
            if (g_errorLogEntries.size() > 500) g_errorLogEntries.removeFirst();
        }
    }
    if (g_prevMsgHandler) g_prevMsgHandler(type, ctx, msg);
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), m_pb(this), m_webOverlay(this) {
    if (!g_prevMsgHandler) {
        g_prevMsgHandler = qInstallMessageHandler(desktopProMsgHandler);
    }
    setWindowTitle("CricketCoreDesktopPro Broadcast Studio");
    resize(1440, 860);

    m_engine.initialize();
    setupUi();
    setupDocks();
    setupConnections();

    m_profileSaveTimer.setSingleShot(true);
    m_profileSaveTimer.setInterval(500);
    connect(&m_profileSaveTimer, &QTimer::timeout, this, [this]() {
        saveStudioProfile();
    });

    m_pb.loadSavedSession();
    switchAccountContext(m_pb.accountKey());
    loadClipCompilations();
    refreshHighlightsList();
    refreshCompilationsMenu();
    pushOverlayToGpu();

    m_webOverlay.initialize(1280, 720);
    m_pb.fetchRecentMatches();

    m_telemetryTimer.setInterval(120);
    connect(&m_telemetryTimer, &QTimer::timeout, this, [this]() {
        const auto s = m_engine.stats();
        m_gpuLabel->setText(QString("GPU: %1  |  Encoder: %2")
                                .arg(QString::fromStdString(s.gpuAdapterName))
                                .arg(QString::fromStdString(s.activeVideoEncoder)));
        const QString rtmpText = s.streaming
            ? QString("RTMP %1/%2").arg(s.activeRtmpConnected).arg(s.activeRtmpTotal)
            : "RTMP Idle";
        m_fpsLabel->setText(QString("%1 FPS (%2 ms)  |  %3 kbps  |  %4  |  Replay: %5s")
                                .arg(s.fps, 0, 'f', 1)
                                .arg(s.renderTimeMs, 0, 'f', 2)
                                .arg(s.outputBitrateKbps, 0, 'f', 0)
                                .arg(rtmpText)
                                .arg(s.replayBufferedSeconds));

        m_fpsLabel->setToolTip(QString("Encoded frames %1\nRepeated program frames %2\nDropped frames %3")
                                   .arg(s.encodedVideoFrames).arg(s.repeatedProgramFrames).arg(s.framesDropped));
        if (m_dataUsageLabel) {
            const double mbSent = static_cast<double>(s.totalStreamBytesSent) / (1024.0 * 1024.0);
            const QString usedStr = (mbSent >= 1024.0)
                ? QString("%1 GB").arg(mbSent / 1024.0, 0, 'f', 2)
                : QString("%1 MB").arg(mbSent, 0, 'f', 1);
            const double activeKbps = (s.streaming && s.outputBitrateKbps > 50.0)
                ? s.outputBitrateKbps
                : static_cast<double>(m_videoBitrateKbps + 128);
            const double gbPerHour = (activeKbps * 1000.0 / 8.0) * 3600.0 / (1024.0 * 1024.0 * 1024.0);
            const int targetCount = std::max(1, s.activeRtmpTotal);
            const double totalGbHr = gbPerHour * static_cast<double>(targetCount);
            m_dataUsageLabel->setText(
                s.streaming
                    ? QString("Stream Data: %1 used  •  Est. ~%2 GB/hr").arg(usedStr).arg(totalGbHr, 0, 'f', 2)
                    : QString("Stream Data: %1 last  •  Est. ~%2 GB/hr @ %3 kbps")
                          .arg(usedStr).arg(gbPerHour, 0, 'f', 2).arg(m_videoBitrateKbps + 128));
        }
        const auto channels = m_engine.audio().channels();
        if (!channels.empty() && m_vuMeter) {
            const float db = channels.front().peakDb; // -60 .. 0
            const int pct = std::clamp(static_cast<int>(((db + 60.0f) / 60.0f) * 100.0f), 0, 100);
            m_vuMeter->setValue(pct);
            m_audioTitle->setText(QString("Mic (%1 dB)").arg(db, 0, 'f', 1));
            m_audioTitle->setToolTip(QString::fromStdString(channels.front().name));
        }
        if (m_deskVuMeter) {
            const float dDb = m_engine.audio().desktopAudioPeakDb();
            const int dPct = std::clamp(static_cast<int>(((dDb + 60.0f) / 60.0f) * 100.0f), 0, 100);
            m_deskVuMeter->setValue(dPct);
        }
        if (m_phoneVuMeter) {
            const float pDb = m_engine.audio().phoneAudioPeakDb();
            const int pPct = std::clamp(static_cast<int>(((pDb + 60.0f) / 60.0f) * 100.0f), 0, 100);
            m_phoneVuMeter->setValue(pPct);
        }
        refreshActiveSourceMixer();
        for (auto it = m_sourceMixerRows.begin(); it != m_sourceMixerRows.end(); ++it) {
            if (it->vuMeter) {
                const float sDb = m_engine.audio().sourceAudioPeakDb(it->sourceId);
                const int sPct = std::clamp(static_cast<int>(((sDb + 60.0f) / 60.0f) * 100.0f), 0, 100);
                it->vuMeter->setValue(sPct);
            }
        }
        const std::string curProgId = m_engine.sceneGraph().programSceneId();
        if (curProgId != m_lastObservedProgramSceneId) {
            m_lastObservedProgramSceneId = curProgId;
            onSceneActivated(curProgId);
            refreshScenesList();
            refreshSourcesList();
        }
        if (m_playReplayBtn && !m_engine.isReplayOnAir() && m_playReplayBtn->text() == "Stop Replay") {
            m_playReplayBtn->setText("Play Replay");
            m_overlayRenderer.clearEventBanner();
            m_overlayRenderer.setReplayBug(false);
            pushOverlayToGpu();
            // Play theme-matched Replay Out / Back-to-Live splash as replay ends
            playSplashTransition(SplashType::ReplayOut, "BACK TO LIVE", "LIVE BROADCAST");
            refreshScenesList();
            refreshSourcesList();
            statusBar()->showMessage("Replay finished — returned to Main Broadcast (Live)", 3500);
        }

        // Update Media / Replay Transport Slider & Timecode live for ANY active Replay OR Video/Audio media source
        if (m_replayScrubSlider && m_replayTimeLabel) {
            bool isReplayTransport = false;
            auto mediaSrc = activeTransportMediaSource(&isReplayTransport);
            if (mediaSrc) {
                const double posSec = mediaSrc->positionSeconds();
                const double durSec = std::max(mediaSrc->durationSeconds(), posSec);
                const bool paused = mediaSrc->isPaused();
                m_replayScrubSlider->setEnabled(true);
                m_replayScrubSlider->setToolTip("Scrub: " + QString::fromStdString(mediaSrc->name()));
                if (m_replayPauseBtn) {
                    m_replayPauseBtn->setEnabled(true);
                    m_replayPauseBtn->setText(paused ? "▶" : "⏸");
                }
                if (m_replayPrevFrameBtn) m_replayPrevFrameBtn->setEnabled(true);
                if (m_replayNextFrameBtn) m_replayNextFrameBtn->setEnabled(true);
                if (m_trimToggleBtn) m_trimToggleBtn->setEnabled(isReplayTransport);
                if (!m_replayScrubbing && durSec > 0.1) {
                    m_replayScrubSlider->blockSignals(true);
                    m_replayScrubSlider->setValue(std::clamp(static_cast<int>((posSec / durSec) * 1000.0), 0, 1000));
                    m_replayScrubSlider->blockSignals(false);
                }
                auto fmtTime = [](double s) {
                    const int total = std::max(0, static_cast<int>(s + 0.5));
                    return QString("%1:%2").arg(total / 60, 2, 10, QChar('0')).arg(total % 60, 2, 10, QChar('0'));
                };
                m_replayTimeLabel->setText(fmtTime(posSec) + " / " + fmtTime(durSec));
                m_replayTimeLabel->setToolTip(QString::fromStdString(mediaSrc->name()));
            } else {
                if (!m_replayScrubbing) {
                    m_replayScrubSlider->blockSignals(true);
                    m_replayScrubSlider->setValue(0);
                    m_replayScrubSlider->blockSignals(false);
                }
                m_replayScrubSlider->setEnabled(false);
                if (m_replayPauseBtn) {
                    m_replayPauseBtn->setEnabled(false);
                    m_replayPauseBtn->setText("⏸");
                }
                if (m_replayPrevFrameBtn) m_replayPrevFrameBtn->setEnabled(false);
                if (m_replayNextFrameBtn) m_replayNextFrameBtn->setEnabled(false);
                if (m_trimToggleBtn) m_trimToggleBtn->setEnabled(false);
                m_replayTimeLabel->setText("00:00 / 00:00");
            }
        }

        // Sync live Green (Preview) / Red (Program) Tally borders to connected CricketCore Cam phones
        {
            std::vector<std::string> prevSrcs, progSrcs;
            if (auto ps = m_engine.sceneGraph().getSceneCopy(m_engine.sceneGraph().previewSceneId())) {
                for (const auto& it : ps->items) if (it.visible) prevSrcs.push_back(it.sourceId);
            }
            if (auto gs = m_engine.sceneGraph().getSceneCopy(m_engine.sceneGraph().programSceneId())) {
                for (const auto& it : gs->items) if (it.visible) progSrcs.push_back(it.sourceId);
            }
            m_engine.phoneCameras().syncTallyStates(prevSrcs, progSrcs);
        }
    });
    m_telemetryTimer.start();

    m_stingerAnimTimer.setInterval(33); // ~30 FPS animated event & splash stinger driver (idle when inactive)
    connect(&m_stingerAnimTimer, &QTimer::timeout, this, &MainWindow::tickStingerAnimation);

    m_bannerClearTimer.setSingleShot(true);
    connect(&m_bannerClearTimer, &QTimer::timeout, this, [this]() {
        m_overlayRenderer.clearEventBanner();
        pushOverlayToGpu();
    });

    m_autoPlayReplayTimer.setSingleShot(true);
    connect(&m_autoPlayReplayTimer, &QTimer::timeout, this, [this]() {
        if (!m_autoPlayReplayCheck || !m_autoPlayReplayCheck->isChecked()) return;
        if (m_engine.isReplayOnAir()) return;
        const float speed = selectedReplaySpeed();
        startReplayWithSplash({}, speed, true);
    });
}

MainWindow::~MainWindow() {
    shutdownAll();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    shutdownAll();
    QMainWindow::closeEvent(event);
    QApplication::quit();
}

void MainWindow::shutdownAll() {
    if (m_shuttingDown) return;
    m_shuttingDown = true;
    m_stingerAnimTimer.stop();
    m_profileSaveTimer.stop();
    m_autoPlayReplayTimer.stop();
    saveStudioProfile();
    if (m_socialLeftWidget) m_socialLeftWidget->shutdown();
    if (m_socialRightWidget) m_socialRightWidget->shutdown();
    m_webOverlay.shutdown();
    m_telemetryTimer.stop();
    m_engine.shutdown();
}

void MainWindow::setupUi() {
    menuBar()->setStyleSheet(
        "QMenuBar { background: #0B1120; color: #CBD5E1; border-bottom: 1px solid #1E293B; padding: 4px 8px; min-height: 32px; }"
        "QMenuBar::item { background: transparent; padding: 6px 10px; border-radius: 4px; font-weight: 700; }"
        "QMenuBar::item:selected { background: #1E293B; color: #F8FAFC; }"
        "QMenu { background: #0F172A; color: #F8FAFC; border: 1px solid #334155; padding: 4px; }"
        "QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }"
        "QMenu::item:selected { background: #1E293B; }"
        "QMenu::item:disabled { color: #94A3B8; font-weight: 700; }");

    // Single unified top menu bar: Profiles & View on left, Broadcast Controls on right
    m_profilesMenu = menuBar()->addMenu("Profiles");
    m_viewMenu = menuBar()->addMenu("View");

    auto* rightCorner = new QWidget(menuBar());
    auto* rightL = new QHBoxLayout(rightCorner);
    rightL->setContentsMargins(6, 2, 6, 2);
    rightL->setSpacing(6);

    m_studioModeBtn = new QPushButton("Studio Mode");
    m_studioModeBtn->setCheckable(true);
    m_studioModeBtn->setChecked(m_studioMode);
    m_studioModeBtn->setToolTip("OBS-style Studio Mode: ON = stage scenes in Preview before sending to Live; OFF = single Live view where all edits apply live");
    m_studioModeBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 700; padding: 4px 12px; border-radius: 4px; border: 1px solid #475569; }"
        "QPushButton:hover { background: #334155; }"
        "QPushButton:checked { background: #0284C7; color: #FFFFFF; border: 1px solid #38BDF8; font-weight: 800; }");
    rightL->addWidget(m_studioModeBtn);
    connect(m_studioModeBtn, &QPushButton::toggled, this, [this](bool on) {
        setStudioMode(on, true);
    });

    m_destBtn = new QPushButton("Settings");
    m_destBtn->setStyleSheet("QPushButton { background: #1E293B; color: #F8FAFC; font-weight: 700; padding: 4px 12px; border-radius: 4px; border: 1px solid #475569; }"
                             "QPushButton:hover { background: #334155; }");
    rightL->addWidget(m_destBtn);

    m_recordBtn = new QPushButton("Record MKV");
    m_recordBtn->setCheckable(true);
    m_recordBtn->setStyleSheet("QPushButton { background: #1E293B; color: #F8FAFC; font-weight: 700; padding: 4px 12px; border-radius: 4px; }"
                               "QPushButton:checked { background: #D97706; color: #FFFFFF; }");
    rightL->addWidget(m_recordBtn);

    m_streamBtn = new QPushButton("GO LIVE (RTMP)");
    m_streamBtn->setCheckable(true);
    m_streamBtn->setStyleSheet("QPushButton { background: #059669; color: #FFFFFF; font-weight: 800; padding: 4px 14px; border-radius: 4px; }"
                               "QPushButton:checked { background: #DC2626; color: #FFFFFF; }");
    rightL->addWidget(m_streamBtn);

    m_authBtn = new QPushButton("Sign In (Google)");
    m_authBtn->setStyleSheet("QPushButton { background: #334155; color: #F8FAFC; font-weight: 600; padding: 4px 12px; border-radius: 4px; }");
    rightL->addWidget(m_authBtn);
    menuBar()->setCornerWidget(rightCorner, Qt::TopRightCorner);

    // Enable arbitrary dock nesting so Stingers, Transitions, Scenes, Switcher, etc.
    // can be snapped to any side, top/bottom, or even directly between Preview and Program!
    setDockNestingEnabled(true);

    // Central Permanent Live Program Output (16:9)
    auto* central = new QWidget(this);
    auto* programCol = new QVBoxLayout(central);
    programCol->setContentsMargins(10, 8, 10, 8);
    programCol->setSpacing(6);
    auto* programHdrRow = new QHBoxLayout();
    programHdrRow->setContentsMargins(0, 0, 0, 0);
    programHdrRow->setSpacing(4);
    m_programHdrLabel = new QLabel("PROGRAM (LIVE OUTPUT) — 16:9");
    m_programHdrLabel->setStyleSheet("color: #EF4444; font-weight: 800; font-size: 11px; letter-spacing: 1px;");
    m_programView = new D3D11ViewportWidget();
    m_programView->setAttachCallback([this](void* hwnd, uint32_t w, uint32_t h) {
        m_engine.compositor().attachProgramWindow(hwnd, w, h);
    });
    m_programView->setResizeCallback([this](uint32_t w, uint32_t h) {
        m_engine.compositor().resizeProgram(w, h);
    });
    auto* programBox = new AspectRatioViewportBox(m_programView, 1920.0 / 1080.0, central);
    auto makeZoomControls = [](AspectRatioViewportBox* box) {
        auto* row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(3);
        const QString btnCss =
            "QPushButton { background: #1E293B; color: #CBD5E1; font-size: 10px; font-weight: 700; "
            "border: 1px solid #334155; border-radius: 3px; padding: 1px 6px; min-height: 18px; }"
            "QPushButton:hover { background: #334155; color: #FFFFFF; }";
        auto* outBtn = new QPushButton("−");
        auto* fitBtn = new QPushButton("Fit");
        auto* inBtn = new QPushButton("+");
        outBtn->setStyleSheet(btnCss);
        fitBtn->setStyleSheet(btnCss);
        inBtn->setStyleSheet(btnCss);
        outBtn->setToolTip("Zoom Out (Ctrl + Mouse Wheel)");
        fitBtn->setToolTip("Reset Zoom to Fit (Middle-Drag to pan when zoomed)");
        inBtn->setToolTip("Zoom In (Ctrl + Mouse Wheel)");
        QObject::connect(outBtn, &QPushButton::clicked, box, [box]() { box->setZoomFactor(box->zoomFactor() - 0.25); });
        QObject::connect(fitBtn, &QPushButton::clicked, box, [box]() { box->resetZoom(); });
        QObject::connect(inBtn, &QPushButton::clicked, box, [box]() { box->setZoomFactor(box->zoomFactor() + 0.25); });
        QObject::connect(box, &AspectRatioViewportBox::zoomChanged, fitBtn, [fitBtn](double z) {
            if (std::abs(z - 1.0) < 0.01) fitBtn->setText("Fit");
            else fitBtn->setText(QString("%1%").arg(static_cast<int>(z * 100.0 + 0.5)));
        });
        row->addWidget(outBtn);
        row->addWidget(fitBtn);
        row->addWidget(inBtn);
        return row;
    };
    programHdrRow->addWidget(m_programHdrLabel, 1);
    programHdrRow->addLayout(makeZoomControls(programBox));
    programCol->addLayout(programHdrRow);
    programCol->addWidget(programBox, 1);
    setCentralWidget(central);

    // Dockable Preview Monitor (shown when Studio Mode is ON; hidden when OFF)
    m_previewDock = new QDockWidget("Preview (Staged)", this);
    m_previewDock->setObjectName("dock_preview");
    m_previewDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    m_previewDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    auto* previewContainer = new QWidget(m_previewDock);
    auto* previewCol = new QVBoxLayout(previewContainer);
    previewCol->setContentsMargins(8, 6, 8, 6);
    previewCol->setSpacing(6);
    auto* previewHdrRow = new QHBoxLayout();
    previewHdrRow->setContentsMargins(0, 0, 0, 0);
    previewHdrRow->setSpacing(4);
    m_previewHdrLabel = new QLabel("PREVIEW (STAGED) — 16:9");
    m_previewHdrLabel->setStyleSheet("color: #38BDF8; font-weight: 800; font-size: 11px; letter-spacing: 1px;");
    m_previewView = new D3D11ViewportWidget();
    m_previewView->setAttachCallback([this](void* hwnd, uint32_t w, uint32_t h) {
        m_engine.compositor().attachPreviewWindow(hwnd, w, h);
    });
    m_previewView->setResizeCallback([this](uint32_t w, uint32_t h) {
        m_engine.compositor().resizePreview(w, h);
    });
    auto* previewBox = new AspectRatioViewportBox(m_previewView, 1920.0 / 1080.0, previewContainer);
    previewHdrRow->addWidget(m_previewHdrLabel, 1);
    previewHdrRow->addLayout(makeZoomControls(previewBox));
    previewCol->addLayout(previewHdrRow);
    previewCol->addWidget(previewBox, 1);
    m_previewDock->setWidget(previewContainer);

    // Draggable, Detachable & Orientation-Adaptive Transitions Dock (CUT / TRANS / Fade / 400ms)
    m_transitionsDock = new QDockWidget("Transitions", this);
    m_transitionsDock->setObjectName("dock_transitions");
    m_transitionsDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    m_transitionsDock->setAllowedAreas(Qt::AllDockWidgetAreas);

    auto* transPanel = new AdaptiveDockPanel(m_transitionsDock);
    transPanel->setMinimumSize(94, 46);
    auto* transCol = transPanel->boxLayout();
    auto* cutBtn = new QPushButton("CUT →");
    cutBtn->setMinimumHeight(32);
    cutBtn->setStyleSheet("QPushButton { background: #1E293B; color: #F8FAFC; font-weight: 800; border: 1px solid #475569; border-radius: 6px; padding: 0 10px; }"
                          "QPushButton:hover { background: #334155; }");
    auto* fadeBtn = new QPushButton("TRANS →");
    fadeBtn->setMinimumHeight(32);
    fadeBtn->setStyleSheet("QPushButton { background: #0F766E; color: #FFFFFF; font-weight: 800; border-radius: 6px; padding: 0 10px; }"
                           "QPushButton:hover { background: #14B8A6; }");
    m_transitionCombo = new QComboBox();
    m_transitionCombo->setToolTip("Select transition style");
    m_transitionCombo->addItems({"Fade", "Slide Left", "Slide Right", "Zoom In", "Dip Black"});
    m_transitionCombo->setMaximumWidth(110);
    m_transitionMsSpin = new QSpinBox();
    m_transitionMsSpin->setRange(100, 1500);
    m_transitionMsSpin->setSingleStep(50);
    m_transitionMsSpin->setValue(400);
    m_transitionMsSpin->setSuffix("ms");
    m_transitionMsSpin->setMaximumWidth(110);
    m_transitionMsSpin->setToolTip("Transition duration in milliseconds");

    transCol->addStretch();
    transCol->addWidget(cutBtn);
    transCol->addWidget(fadeBtn);
    transCol->addWidget(m_transitionCombo);
    transCol->addWidget(m_transitionMsSpin);

    // Fade-to-Black (FTB) slider & quick toggle
    auto* ftbLbl = new QLabel("FTB: 0%");
    ftbLbl->setAlignment(Qt::AlignCenter);
    ftbLbl->setStyleSheet("color: #94A3B8; font-size: 9px; font-weight: 800; letter-spacing: 0.5px;");
    auto* ftbSlider = new QSlider(Qt::Horizontal);
    ftbSlider->setRange(0, 100);
    ftbSlider->setValue(0);
    ftbSlider->setMaximumWidth(110);
    ftbSlider->setToolTip("Fade Program output to Black (0% = live, 100% = full black)");
    auto* ftbBtn = new QPushButton("FTB");
    ftbBtn->setCheckable(true);
    ftbBtn->setMaximumWidth(110);
    ftbBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 800; font-size: 10px; border: 1px solid #475569; border-radius: 4px; padding: 2px 6px; }"
        "QPushButton:checked { background: #DC2626; color: #FFFFFF; border-color: #EF4444; }");
    ftbBtn->setToolTip("Toggle instant Fade to Black (100% / 0%)");
    connect(ftbSlider, &QSlider::valueChanged, this, [this, ftbLbl, ftbBtn](int val) {
        m_engine.compositor().setFadeToBlack(static_cast<float>(val) / 100.0f);
        ftbLbl->setText(QString("FTB: %1%").arg(val));
        ftbLbl->setStyleSheet(val > 0
            ? "color: #EF4444; font-size: 9px; font-weight: 800; letter-spacing: 0.5px;"
            : "color: #94A3B8; font-size: 9px; font-weight: 800; letter-spacing: 0.5px;");
        if (ftbBtn->isChecked() != (val >= 100)) {
            ftbBtn->blockSignals(true);
            ftbBtn->setChecked(val >= 100);
            ftbBtn->blockSignals(false);
        }
    });
    connect(ftbBtn, &QPushButton::toggled, this, [ftbSlider](bool black) {
        ftbSlider->setValue(black ? 100 : 0);
    });
    transCol->addWidget(ftbLbl);
    transCol->addWidget(ftbSlider);
    transCol->addWidget(ftbBtn);
    transCol->addStretch();

    m_transitionsDock->setWidget(transPanel);
    connect(m_transitionsDock, &QDockWidget::dockLocationChanged, this, [this, transPanel](Qt::DockWidgetArea area) {
        if (area == Qt::TopDockWidgetArea || area == Qt::BottomDockWidgetArea) {
            transPanel->setOrientationHint(Qt::Horizontal);
        } else if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
            transPanel->setOrientationHint(Qt::Vertical);
        }
        scheduleProfileSave();
    });
    connect(m_transitionsDock, &QDockWidget::topLevelChanged, this, [this](bool) { scheduleProfileSave(); });

    connect(m_transitionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { scheduleProfileSave(); });
    connect(m_transitionMsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { scheduleProfileSave(); });

    connect(cutBtn, &QPushButton::clicked, this, [this]() {
        m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
        refreshScenesList();
        refreshSourcesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        scheduleProfileSave();
        statusBar()->showMessage("CUT → Transitioned Preview to Program", 2000);
    });
    connect(fadeBtn, &QPushButton::clicked, this, [this]() {
        m_engine.sceneGraph().triggerTransition(selectedTransitionType(), selectedTransitionDurationMs());
        refreshScenesList();
        refreshSourcesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        scheduleProfileSave();
        statusBar()->showMessage(
            QString("%1 (%2ms) → Transitioned Preview to Program")
                .arg(m_transitionCombo ? m_transitionCombo->currentText() : "Fade")
                .arg(static_cast<int>(selectedTransitionDurationMs())),
            2000);
    });

    // Status bar (with live Stream Data estimate stacked directly underneath FPS/bitrate)
    m_gpuLabel = new QLabel("GPU: Initializing...");
    m_fpsLabel = new QLabel("0.0 FPS");
    m_dataUsageLabel = new QLabel("Stream Data: 0.0 MB  •  Est. ~2.0 GB/hr");
    m_dataUsageLabel->setStyleSheet("color: #94A3B8; font-size: 10px;");
    auto* telemetryBox = new QWidget(this);
    auto* telL = new QVBoxLayout(telemetryBox);
    telL->setContentsMargins(6, 0, 6, 0);
    telL->setSpacing(0);
    telL->addWidget(m_fpsLabel);
    telL->addWidget(m_dataUsageLabel);
    m_pbStatusLabel = new QLabel("PocketBase: Offline / Local Cache");
    statusBar()->addWidget(m_gpuLabel, 1);
    statusBar()->addPermanentWidget(telemetryBox);
    statusBar()->addPermanentWidget(m_pbStatusLabel);
}

void MainWindow::setupDocks() {
    setDockNestingEnabled(true);

    // 1. Scenes Dock (compact, stretches cleanly with space)
    auto* scenesDock = new QDockWidget("Scenes", this);
    scenesDock->setObjectName("dock_scenes");
    auto* scenesW = new QWidget();
    auto* scenesL = new QVBoxLayout(scenesW);
    scenesL->setContentsMargins(4, 4, 4, 4);
    scenesL->setSpacing(3);
    m_scenesList = new QListWidget();
    m_infoOverlayBar = new QWidget();
    auto* infoOverlayL = new QVBoxLayout(m_infoOverlayBar);
    infoOverlayL->setContentsMargins(0, 2, 0, 2);
    infoOverlayL->setSpacing(2);
    auto* infoOverlayLbl = new QLabel("Info Overlay:");
    infoOverlayLbl->setStyleSheet("font-size: 11px; font-weight: 700; color: #94A3B8;");
    m_infoOverlayCombo = new QComboBox();
    m_infoOverlayCombo->setToolTip("Select which Info Overlay to display in the Info Overlays scene");
    infoOverlayL->addWidget(infoOverlayLbl);
    infoOverlayL->addWidget(m_infoOverlayCombo);
    m_infoOverlayBar->setVisible(false);

    connect(m_infoOverlayCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx < 0 || !m_infoOverlayCombo) return;
        const std::string itemId = m_infoOverlayCombo->itemData(idx).toString().toStdString();
        if (itemId.empty()) return;
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        auto sc = m_engine.sceneGraph().getSceneCopy(sceneId);
        if (!sc) return;
        for (const auto& it : sc->items) {
            const bool isInfoItem = (it.sourceId.rfind("slate_", 0) == 0 || it.sourceId.rfind("mg_", 0) == 0);
            if (!isInfoItem) continue;
            const bool shouldShow = (it.id == itemId);
            if (it.visible != shouldShow) {
                m_engine.sceneGraph().setItemVisibility(sceneId, it.id, shouldShow);
            }
        }
        refreshSourcesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        scheduleProfileSave();
    });

    auto* sceneBtnRow = new FlowLayout(nullptr, 0, 3, 3);
    auto* addSceneBtn = new QPushButton("+ Add");
    auto* renameSceneBtn = new QPushButton("Rename");
    auto* delSceneBtn = new QPushButton("Del");
    sceneBtnRow->addWidget(addSceneBtn);
    sceneBtnRow->addWidget(renameSceneBtn);
    sceneBtnRow->addWidget(delSceneBtn);
    scenesL->addWidget(m_scenesList, 1);
    scenesL->addWidget(m_infoOverlayBar);
    scenesL->addLayout(sceneBtnRow);
    scenesDock->setWidget(scenesW);
    addDockWidget(Qt::BottomDockWidgetArea, scenesDock);

    connect(addSceneBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, "New Scene", "Scene name:", QLineEdit::Normal, "Camera Angle 2", &ok);
        if (ok && !name.trimmed().isEmpty()) {
            const std::string id = m_engine.sceneGraph().addScene(name.trimmed().toStdString());
            m_engine.sceneGraph().setPreviewScene(id);
            refreshScenesList();
            refreshSourcesList();
            m_engine.syncMultiSceneReplayBuffers();
            scheduleProfileSave();
        }
    });

    connect(renameSceneBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_scenesList->currentRow();
        const auto scenes = m_engine.sceneGraph().scenes();
        if (row < 0 || row >= static_cast<int>(scenes.size())) return;
        bool ok = false;
        const QString name = QInputDialog::getText(
            this, "Rename Scene", "Scene name:", QLineEdit::Normal,
            QString::fromStdString(scenes[row].name), &ok);
        if (ok && !name.trimmed().isEmpty()) {
            if (m_engine.sceneGraph().renameScene(scenes[row].id, name.trimmed().toStdString())) {
                refreshScenesList();
                scheduleProfileSave();
            }
        }
    });

    connect(delSceneBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_scenesList->currentRow();
        const auto scenes = m_engine.sceneGraph().scenes();
        if (row < 0 || row >= static_cast<int>(scenes.size())) return;
        if (scenes.size() <= 1) {
            QMessageBox::information(this, "Remove Scene", "At least one scene must remain in the studio.");
            return;
        }
        const auto res = QMessageBox::question(
            this, "Remove Scene",
            "Remove scene \"" + QString::fromStdString(scenes[row].name) + "\"?");
        if (res != QMessageBox::Yes) return;
        const auto removedItems = scenes[row].items;
        if (m_engine.sceneGraph().removeScene(scenes[row].id)) {
            // Stop any sources that are no longer referenced by any remaining scene
            const auto remainingScenes = m_engine.sceneGraph().scenes();
            for (const auto& item : removedItems) {
                bool stillUsed = false;
                for (const auto& sc : remainingScenes) {
                    for (const auto& si : sc.items) {
                        if (si.sourceId == item.sourceId) {
                            stillUsed = true;
                            break;
                        }
                    }
                    if (stillUsed) break;
                }
                if (!stillUsed) {
                    m_engine.removeSource(item.sourceId);
                }
            }
            refreshScenesList();
            refreshSourcesList();
            m_engine.syncMultiSceneReplayBuffers();
            scheduleProfileSave();
        }
    });

    // 2. Sources Dock (compact dropdown controls, stretches cleanly)
    auto* sourcesDock = new QDockWidget("Sources (Preview)", this);
    m_sourcesDock = sourcesDock;
    sourcesDock->setObjectName("dock_sources");
    auto* sourcesW = new QWidget();
    auto* sourcesL = new QVBoxLayout(sourcesW);
    sourcesL->setContentsMargins(4, 4, 4, 4);
    sourcesL->setSpacing(3);
    m_sourcesList = new QListWidget();

    const QString srcMenuStyle =
        "QMenu { background: #0F172A; color: #F8FAFC; border: 1px solid #334155; padding: 4px; }"
        "QMenu::item { padding: 5px 20px 5px 10px; border-radius: 4px; }"
        "QMenu::item:selected { background: #1E293B; }";
    const QString srcDdBtnStyle =
        "QPushButton { background: #1E293B; color: #F1F5F9; font-weight: 700; padding: 4px 10px; "
        "border-radius: 4px; border: 1px solid #334155; text-align: left; }"
        "QPushButton:hover { background: #334155; border-color: #10B981; }"
        "QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 5px; }";

    auto* addSrcBtn = new QPushButton("+ Add Source  ");
    addSrcBtn->setStyleSheet(
        "QPushButton { background: #059669; color: white; font-weight: 800; padding: 4px 10px; "
        "border-radius: 4px; text-align: left; }"
        "QPushButton:hover { background: #10B981; }"
        "QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 5px; }");
    auto* addSrcMenu = new QMenu(addSrcBtn);
    addSrcMenu->setStyleSheet(srcMenuStyle);
    auto* addCamAct = addSrcMenu->addAction("Camera / Capture Card...");
    auto* addPhoneCamAct = addSrcMenu->addAction("Phone Camera (Wi-Fi / USB)...");
    auto* addScreenAct = addSrcMenu->addAction("Desktop Screen Capture");
    auto* addMediaAct = addSrcMenu->addAction("Video / Logo Image...");
    auto* addSlideAct = addSrcMenu->addAction("Image Slideshow...");
    addSrcMenu->addSeparator();
    auto* addBrowserAct = addSrcMenu->addAction("Browser Source (URL)...");
    auto* addNetAct = addSrcMenu->addAction("RTSP / SRT Network Stream...");
    addSrcBtn->setMenu(addSrcMenu);

    auto* propsBtn = new QPushButton("Props");
    propsBtn->setToolTip("Source Properties (or double-click source)");
    propsBtn->setStyleSheet("QPushButton { background: #0F766E; color: white; font-weight: 700; padding: 4px 8px; border-radius: 4px; }");

    m_interactSrcBtn = new QPushButton("Interact");
    m_interactSrcBtn->setToolTip("Interact with selected Browser Source (click, type, sign in)");
    m_interactSrcBtn->setEnabled(false);
    m_interactSrcBtn->setStyleSheet(
        "QPushButton { background: #2563EB; color: white; font-weight: 700; padding: 4px 8px; border-radius: 4px; }"
        "QPushButton:hover { background: #3B82F6; }"
        "QPushButton:disabled { background: #1E293B; color: #64748B; }");

    auto* layoutBtn = new QPushButton("Layout  ");
    layoutBtn->setStyleSheet(srcDdBtnStyle);
    auto* layoutMenu = new QMenu(layoutBtn);
    layoutMenu->setStyleSheet(srcMenuStyle);
    auto* fullAct = layoutMenu->addAction("Fit to Screen (Ctrl+F)");
    auto* centerAct = layoutMenu->addAction("Center on Screen (Ctrl+D)");
    layoutMenu->addSeparator();
    auto* pipTrAct = layoutMenu->addAction("PiP Top-Right");
    auto* pipBlAct = layoutMenu->addAction("PiP Bottom-Left");
    layoutBtn->setMenu(layoutMenu);

    auto* upBtn = new QPushButton("▲");
    upBtn->setMaximumWidth(28);
    upBtn->setToolTip("Move source down/up in layer stack");
    auto* downBtn = new QPushButton("▼");
    downBtn->setMaximumWidth(28);
    auto* delSrcBtn = new QPushButton("Del");
    delSrcBtn->setToolTip("Remove selected source from scene");
    delSrcBtn->setMaximumWidth(40);

    auto* srcCtrlRow = new FlowLayout(nullptr, 0, 3, 3);
    srcCtrlRow->addWidget(addSrcBtn);
    srcCtrlRow->addWidget(propsBtn);
    srcCtrlRow->addWidget(m_interactSrcBtn);
    srcCtrlRow->addWidget(layoutBtn);
    srcCtrlRow->addWidget(upBtn);
    srcCtrlRow->addWidget(downBtn);
    srcCtrlRow->addWidget(delSrcBtn);

    connect(propsBtn, &QPushButton::clicked, this, [this]() { openSelectedSourceProperties(); });
    connect(m_interactSrcBtn, &QPushButton::clicked, this, [this]() { interactWithSelectedSource(); });
    connect(m_sourcesList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { openSelectedSourceProperties(); });
    connect(m_sourcesList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem*) {
        const std::string itemId = cur ? cur->data(Qt::UserRole).toString().toStdString() : std::string();
        m_engine.compositor().setSelectedPreviewItem(itemId);
        bool isBrowser = false;
        if (!itemId.empty()) {
            if (auto item = m_engine.sceneGraph().getItemCopy(m_engine.sceneGraph().previewSceneId(), itemId)) {
                isBrowser = (std::dynamic_pointer_cast<WebBrowserVideoSource>(m_engine.getSource(item->sourceId)) != nullptr);
            }
        }
        if (m_interactSrcBtn) m_interactSrcBtn->setEnabled(isBrowser);
    });

    sourcesL->addWidget(m_sourcesList, 1);
    sourcesL->addLayout(srcCtrlRow);
    sourcesDock->setWidget(sourcesW);
    addDockWidget(Qt::BottomDockWidgetArea, sourcesDock);

    connect(addCamAct, &QAction::triggered, this, [this]() {
        const auto cams = cc::MediaFoundationCameraSource::enumerateCameras();
        if (cams.empty()) {
            QMessageBox::information(this, "No Cameras Detected",
                                     "No Windows Media Foundation USB/HDMI cameras were detected on this machine.");
            return;
        }
        QStringList names;
        for (const auto& c : cams) names << QString::fromStdString(c.friendlyName);
        bool ok = false;
        const QString picked = QInputDialog::getItem(this, "Add Camera Source", "Select camera / capture card:", names, 0, false, &ok);
        if (!ok) return;
        const int idx = names.indexOf(picked);
        if (idx >= 0 && idx < static_cast<int>(cams.size())) {
            const std::string srcId = "cam_" + std::to_string(m_cameraCounter++);
            auto camSrc = std::make_shared<cc::MediaFoundationCameraSource>(srcId, cams[idx].friendlyName, cams[idx].id);
            camSrc->start();
            m_engine.registerSource(camSrc);
            cc::SceneItem item;
            item.sourceId = srcId;
            item.name = cams[idx].friendlyName;
            m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
            refreshSourcesList();
            scheduleProfileSave();
        }
    });

    connect(addScreenAct, &QAction::triggered, this, [this]() {
        const std::string srcId = "scr_" + std::to_string(m_cameraCounter++);
        auto scrSrc = std::make_shared<cc::ScreenCaptureSource>(srcId, "Desktop Screen Capture (30fps)", 30);
        scrSrc->start();
        m_engine.registerSource(scrSrc);
        cc::SceneItem item;
        item.sourceId = srcId;
        item.name = scrSrc->name();
        m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
        refreshSourcesList();
        scheduleProfileSave();
    });

    connect(addMediaAct, &QAction::triggered, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(
            this, "Select Video, Stinger, or Logo Image", QString(),
            "Media & Images (*.mp4 *.mkv *.mov *.webm *.png *.jpg *.jpeg);;All Files (*.*)");
        if (file.isEmpty()) return;
        const std::string srcId = "med_" + std::to_string(m_cameraCounter++);
        const std::string label = QFileInfo(file).fileName().toStdString();
        auto medSrc = std::make_shared<cc::FFmpegMediaSource>(
            srcId, label, file.toStdString(), cc::SourceKind::ImageFile, true, 1.0f);
        medSrc->start();
        m_engine.registerSource(medSrc);
        cc::SceneItem item;
        item.sourceId = srcId;
        item.name = label;
        m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
        refreshSourcesList();
        scheduleProfileSave();
    });

    connect(addSlideAct, &QAction::triggered, this, [this]() {
        const QStringList files = QFileDialog::getOpenFileNames(
            this, "Select Slideshow Images (Sponsors / Logos)", QString(),
            "Images (*.png *.jpg *.jpeg *.webp *.bmp);;All Files (*.*)");
        if (files.isEmpty()) return;
        bool ok = false;
        const int sec = QInputDialog::getInt(this, "Slideshow Interval", "Seconds per image:", 5, 1, 120, 1, &ok);
        if (!ok) return;
        const std::string srcId = "slide_" + std::to_string(m_cameraCounter++);
        const std::string label = "Slideshow (" + std::to_string(files.size()) + " imgs, " + std::to_string(sec) + "s)";
        auto slideSrc = std::make_shared<ImageSlideshowSource>(srcId, label, files, sec);
        slideSrc->start();
        m_engine.registerSource(slideSrc);
        cc::SceneItem item;
        item.sourceId = srcId;
        item.name = label;
        item.x = 0.04f;
        item.y = 0.04f;
        item.width = 0.28f;
        item.height = 0.22f;
        m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
        refreshSourcesList();
        scheduleProfileSave();
        statusBar()->showMessage("Added Image Slideshow (" + QString::number(files.size()) + " slides, " + QString::number(sec) + "s cycle)", 4000);
    });

    connect(addBrowserAct, &QAction::triggered, this, [this]() {
        bool ok = false;
        const QString defaultUrl = m_activeMatchId.isEmpty()
            ? "https://cricketcore.pro"
            : ("https://cricketcore.pro/#/match/" + m_activeMatchId + "/broadcast");
        const QString url = QInputDialog::getText(
            this, "Add Browser Source",
            "Enter Browser Source URL (CricketCore overlay, VDO.Ninja, widget, etc.):",
            QLineEdit::Normal, defaultUrl, &ok);
        if (!ok || url.trimmed().isEmpty()) return;
        addBrowserSourceToPreview("Browser: " + url.trimmed().left(32), url.trimmed());
    });

    connect(addPhoneCamAct, &QAction::triggered, this, [this]() {
        openAddPhoneCameraDialog();
    });

    connect(addNetAct, &QAction::triggered, this, [this]() {
        bool ok = false;
        const QString url = QInputDialog::getText(
            this, "Add Network / IP / Mobile Camera",
            "Enter RTSP, SRT, or RTMP stream URL:",
            QLineEdit::Normal, "rtsp://", &ok);
        if (!ok || url.trimmed().isEmpty()) return;
        const std::string srcId = "net_" + std::to_string(m_cameraCounter++);
        const std::string label = "Net: " + url.trimmed().toStdString();
        auto netSrc = std::make_shared<cc::FFmpegMediaSource>(
            srcId, label, url.trimmed().toStdString(), cc::SourceKind::NetworkStream, true, 1.0f);
        netSrc->start();
        m_engine.registerSource(netSrc);
        cc::SceneItem item;
        item.sourceId = srcId;
        item.name = label;
        m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
        refreshSourcesList();
        scheduleProfileSave();
    });

    auto applyPreset = [this](float x, float y, float w, float h) {
        auto* cur = m_sourcesList->currentItem();
        if (!cur) return;
        const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
        m_engine.sceneGraph().updateItemTransform(m_engine.sceneGraph().previewSceneId(), itemId, x, y, w, h, 1.0f);
        scheduleProfileSave();
    };
    connect(fullAct, &QAction::triggered, this, [this]() { fitSelectedToScreen(); });
    connect(centerAct, &QAction::triggered, this, [this]() { centerSelectedOnScreen(); });
    connect(pipTrAct, &QAction::triggered, this, [=]() { applyPreset(0.66f, 0.04f, 0.30f, 0.30f); });
    connect(pipBlAct, &QAction::triggered, this, [=]() { applyPreset(0.04f, 0.62f, 0.30f, 0.30f); });
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        auto* cur = m_sourcesList->currentItem();
        if (!cur) return;
        const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
        if (m_engine.sceneGraph().moveItemOrder(m_engine.sceneGraph().previewSceneId(), itemId, -1)) {
            refreshSourcesList();
            scheduleProfileSave();
        }
    });
    connect(downBtn, &QPushButton::clicked, this, [this]() {
        auto* cur = m_sourcesList->currentItem();
        if (!cur) return;
        const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
        if (m_engine.sceneGraph().moveItemOrder(m_engine.sceneGraph().previewSceneId(), itemId, +1)) {
            refreshSourcesList();
            scheduleProfileSave();
        }
    });
    connect(delSrcBtn, &QPushButton::clicked, this, [this]() {
        auto* cur = m_sourcesList->currentItem();
        if (!cur) return;
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
        std::string removedSourceId;
        if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, itemId)) {
            removedSourceId = item->sourceId;
        }
        if (m_engine.sceneGraph().removeItemFromScene(sceneId, itemId)) {
            if (!removedSourceId.empty()) {
                bool stillUsed = false;
                for (const auto& sc : m_engine.sceneGraph().scenes()) {
                    for (const auto& si : sc.items) {
                        if (si.sourceId == removedSourceId) {
                            stillUsed = true;
                            break;
                        }
                    }
                    if (stillUsed) break;
                }
                if (!stillUsed) {
                    m_engine.removeSource(removedSourceId);
                }
            }
            refreshSourcesList();
            scheduleProfileSave();
        }
    });

    // 3. Match Sync & Broadcast Overlays Dock
    auto* matchDock = new QDockWidget("Match Sync & Broadcast Overlays", this);
    matchDock->setObjectName("dock_overlays");
    auto* matchW = new QWidget();
    auto* matchL = new QVBoxLayout(matchW);
    matchL->setContentsMargins(4, 4, 4, 4);
    matchL->setSpacing(3);

    auto* matchRow = new QHBoxLayout();
    matchRow->setSpacing(3);
    m_matchCombo = new QComboBox();
    m_matchCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_matchCombo->setMinimumContentsLength(8);
    m_matchCombo->setMinimumWidth(80);
    m_matchCombo->addItem("Loading live matches...");
    auto* refreshBtn = new QPushButton("↻");
    refreshBtn->setToolTip("Refresh live matches list");
    refreshBtn->setMaximumWidth(26);
    auto* syncBtn = new QPushButton("Sync");
    auto* consoleBtn = new QPushButton("Scoring");
    consoleBtn->setToolTip("Open Scoring Console on cricketcore.pro");
    matchRow->addWidget(m_matchCombo, 1);
    matchRow->addWidget(refreshBtn);
    matchRow->addWidget(syncBtn);
    matchRow->addWidget(consoleBtn);

    auto* idRow = new QHBoxLayout();
    idRow->setSpacing(3);
    auto* matchIdEdit = new QLineEdit();
    matchIdEdit->setMinimumWidth(65);
    matchIdEdit->setPlaceholderText("Match ID or URL...");
    auto* loadIdBtn = new QPushButton("Sync ID");
    loadIdBtn->setStyleSheet("QPushButton { background: #0F766E; color: white; font-weight: 700; padding: 3px 8px; border-radius: 4px; }");
    m_themeCombo = new QComboBox();
    m_themeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_themeCombo->setMinimumContentsLength(6);
    m_themeCombo->setMinimumWidth(70);
    m_themeCombo->addItems({"Cricket Core", "World Cup T20", "Sleek", "Glass", "Compact", "Prism Pro", "HD 720p", "Floating"});
    auto* addPresetBtn = new QPushButton("+ Src");
    addPresetBtn->setToolTip("Add current Score Bar as a Browser Source in Preview");
    addPresetBtn->setStyleSheet("QPushButton { background: #1E293B; color: #E2E8F0; font-weight: 700; padding: 3px 8px; border-radius: 4px; border: 1px solid #475569; }");
    idRow->addWidget(matchIdEdit, 1);
    idRow->addWidget(loadIdBtn);
    idRow->addWidget(m_themeCombo);
    idRow->addWidget(addPresetBtn);

    // Quick Live State, Automation (Auto / Auto + Cards) & Boundary Strip (auto-wraps for any dock size)
    auto* quickRow = new FlowLayout(nullptr, 0, 3, 3);
    auto* scoreBarBtn = new QPushButton("Score Bar");
    scoreBarBtn->setStyleSheet("QPushButton { background: #059669; color: white; font-weight: 800; padding: 3px 8px; border-radius: 4px; }");
    auto* hideOverlayBtn = new QPushButton("Hide");
    hideOverlayBtn->setToolTip("Hide all overlays");
    hideOverlayBtn->setStyleSheet("QPushButton { background: #334155; color: #F8FAFC; font-weight: 700; padding: 3px 8px; border-radius: 4px; }");

    const QString autoBtnStyle =
        "QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 700; padding: 3px 8px; border-radius: 4px; border: 1px solid #334155; }"
        "QPushButton:checked { background: #0F766E; color: #FFFFFF; border-color: #14B8A6; }"
        "QPushButton:hover { background: #334155; }";
    m_autoModeBtn = new QPushButton("Auto");
    m_autoModeBtn->setCheckable(true);
    m_autoModeBtn->setToolTip("Automatic scorebar and event graphics");
    m_autoModeBtn->setStyleSheet(autoBtnStyle);
    m_autoCardsModeBtn = new QPushButton("Auto + Cards");
    m_autoCardsModeBtn->setCheckable(true);
    m_autoCardsModeBtn->setToolTip("Automatic graphics plus 10-second stat cards during breaks");
    m_autoCardsModeBtn->setStyleSheet(autoBtnStyle);

    auto* fourBtn = new QPushButton("4!");
    auto* sixBtn = new QPushButton("6!");
    auto* wicketBtn = new QPushButton("W!");
    fourBtn->setStyleSheet("QPushButton { background: #2563EB; color: white; font-weight: 800; padding: 3px 8px; border-radius: 4px; }");
    sixBtn->setStyleSheet("QPushButton { background: #7C3AED; color: white; font-weight: 800; padding: 3px 8px; border-radius: 4px; }");
    wicketBtn->setStyleSheet("QPushButton { background: #DC2626; color: white; font-weight: 800; padding: 3px 8px; border-radius: 4px; }");
    m_activeOverlayLabel = new QLabel("Overlay: Hidden");
    m_activeOverlayLabel->setStyleSheet("color: #38BDF8; font-weight: 700; font-size: 11px; padding-left: 4px;");
    quickRow->addWidget(scoreBarBtn);
    quickRow->addWidget(hideOverlayBtn);
    quickRow->addWidget(m_autoModeBtn);
    quickRow->addWidget(m_autoCardsModeBtn);
    quickRow->addWidget(fourBtn);
    quickRow->addWidget(sixBtn);
    quickRow->addWidget(wicketBtn);
    quickRow->addWidget(m_activeOverlayLabel);

    connect(m_autoModeBtn, &QPushButton::clicked, this, [this]() {
        setAutomationMode(m_automationMode == "auto" ? "manual" : "auto", true);
    });
    connect(m_autoCardsModeBtn, &QPushButton::clicked, this, [this]() {
        setAutomationMode(m_automationMode == "auto_cards" ? "manual" : "auto_cards", true);
    });

    // Categorized Overlay Dropdown Menus (auto-wrapping for any dock area)
    auto* overlayGrid = new FlowLayout(nullptr, 0, 3, 3);
    const QString ddBtnStyle =
        "QPushButton { background: #1E293B; color: #F1F5F9; font-weight: 700; padding: 4px 10px; "
        "border-radius: 4px; border: 1px solid #334155; text-align: left; }"
        "QPushButton:hover { background: #334155; border-color: #10B981; }"
        "QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 6px; }";

    auto makeOverlayDropdown = [this, &ddBtnStyle](const QString& title,
                                                   const std::vector<std::pair<QString, std::function<void()>>>& items) {
        auto* btn = new QPushButton(title + "  ");
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setStyleSheet(ddBtnStyle);
        auto* menu = new QMenu(btn);
        menu->setStyleSheet(
            "QMenu { background: #0F172A; color: #F8FAFC; border: 1px solid #334155; padding: 4px; }"
            "QMenu::item { padding: 5px 20px 5px 10px; border-radius: 4px; }"
            "QMenu::item:selected { background: #1E293B; }");
        for (const auto& [label, cb] : items) {
            if (label == "---") {
                menu->addSeparator();
                continue;
            }
            auto* act = menu->addAction(label);
            connect(act, &QAction::triggered, this, cb);
        }
        btn->setMenu(menu);
        return btn;
    };

    auto* matchCatBtn = makeOverlayDropdown("Match & Pre-Game", {
        {"Pregame Slate", [this]() { triggerBroadcastView("Pregame"); }},
        {"Pre-Match Bumper", [this]() { triggerBroadcastGraphic("prematch", "Pre-Match Bumper"); }},
        {"Match Promo", [this]() { triggerBroadcastView("Match Promo"); }},
        {"Toss Hero", [this]() { triggerBroadcastView("Toss Hero"); }},
        {"Team List / Playing XI", [this]() { triggerBroadcastView("Team List"); }},
        {"Game Info", [this]() { triggerBroadcastView("Game Info"); }},
        {"---", {}},
        {"Innings Break", [this]() { triggerBroadcastView("Innings Break"); }},
        {"Match Summary", [this]() { triggerBroadcastView("Match Summary"); }},
    });

    auto* scoreCatBtn = makeOverlayDropdown("Scorecards", {
        {"Score Bar (Lower Third)", [this]() { triggerBroadcastView("Lower Third", "Score Bar"); }},
        {"Full Scorecard", [this]() { triggerBroadcastView("Full Scorecard"); }},
        {"Batting Card", [this]() { triggerBroadcastView("Batting Card"); }},
        {"Bowling Card", [this]() { triggerBroadcastView("Bowling Card"); }},
        {"---", {}},
        {"Partnership", [this]() { triggerBroadcastView("Partnership"); }},
        {"Match Situation", [this]() { triggerBroadcastView("Situation", "Match Situation"); }},
    });

    auto* analyticsCatBtn = makeOverlayDropdown("Analytics & Charts", {
        {"Manhattan", [this]() { triggerBroadcastView("Manhattan"); }},
        {"Worm Graph", [this]() { triggerBroadcastView("Worm", "Worm Graph"); }},
        {"Wagon Wheel", [this]() { triggerBroadcastView("Wagon Wheel"); }},
        {"Pitch Map", [this]() { triggerBroadcastView("Pitch Map"); }},
        {"Over Tracker", [this]() { triggerBroadcastView("Over Tracker"); }},
        {"---", {}},
        {"Run Comparison", [this]() { triggerBroadcastView("Run Comparison"); }},
        {"Powerplay Comparison", [this]() { triggerBroadcastView("Powerplay Comparison"); }},
        {"Wickets (FOW) Comparison", [this]() { triggerBroadcastView("FOW Comparison", "Wickets Comp"); }},
    });

    auto* eventsCatBtn = makeOverlayDropdown("Events & Milestones", {
        {"FOUR!", [this]() { triggerMatchEvent("FOUR", "FOUR!", "#2563EB"); }},
        {"MAXIMUM SIX!", [this]() { triggerMatchEvent("SIX", "MAXIMUM SIX!", "#7C3AED"); }},
        {"WICKET!", [this]() { triggerMatchEvent("WICKET", "WICKET!", "#DC2626"); }},
        {"---", {}},
        {"Dismissal Card", [this]() { triggerBroadcastView("Dismissal"); }},
        {"Milestone Card", [this]() { triggerBroadcastView("Milestone"); }},
        {"Maiden Over", [this]() { triggerBroadcastView("Maiden"); }},
        {"Hat-Trick", [this]() { triggerBroadcastView("Hattrick", "Hat-Trick"); }},
    });

    auto* playersCatBtn = makeOverlayDropdown("Players & Graphics", {
        {"Commentator / Custom Hero Card...", [this]() { openCustomHeroDialog(); }},
        {"Show Saved Commentator Card", [this]() {
            if (m_commName.isEmpty()) {
                openCustomHeroDialog();
            } else {
                if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
                    QJsonObject patch;
                    patch["commName"] = m_commName;
                    patch["commRole"] = m_commRole;
                    patch["commImage"] = m_commImage;
                    patch["currentView"] = "Commentator Hero";
                    patch["activeGraphic"] = QJsonValue::Null;
                    m_pb.patchMatchBroadcast(m_activeMatchId, patch);
                }
                if (m_activeOverlayLabel) m_activeOverlayLabel->setText("Overlay: " + m_commName);
                m_overlayRenderer.setLowerThird(m_commName, m_commRole);
                pushOverlayToGpu();
            }
        }},
        {"---", {}},
        {"Player Hero", [this]() { triggerBroadcastView("Player Hero"); }},
        {"VS Screen (Cutout)", [this]() { triggerBroadcastGraphic("versus", "VS Screen"); }},
        {"Player Intro (Cutout)", [this]() { triggerBroadcastGraphic("player_intro", "Player Intro"); }},
        {"Clear Active Graphic", [this]() { triggerBroadcastGraphic("", "Graphic Cleared"); }},
    });

    auto* sponsorsCatBtn = makeOverlayDropdown("Sponsors & Media", {
        {"Sponsor Overlay", [this]() { triggerBroadcastView("Sponsor Overlay"); }},
        {"Sponsor Fullscreen", [this]() { triggerBroadcastView("Sponsor Fullscreen"); }},
        {"Sponsors Wall", [this]() { triggerBroadcastView("Sponsors Wall"); }},
        {"---", {}},
        {"Custom Image...", [this]() { openCustomImageDialog(); }},
        {"Custom Ticker Banner...", [this]() { openCustomTickerDialog(); }},
    });

    overlayGrid->addWidget(matchCatBtn);
    overlayGrid->addWidget(scoreCatBtn);
    overlayGrid->addWidget(analyticsCatBtn);
    overlayGrid->addWidget(eventsCatBtn);
    overlayGrid->addWidget(playersCatBtn);
    overlayGrid->addWidget(sponsorsCatBtn);

    matchL->addLayout(matchRow);
    matchL->addLayout(idRow);
    matchL->addLayout(quickRow);
    matchL->addLayout(overlayGrid);
    matchL->addStretch(1);
    matchDock->setWidget(wrapDockScrollable(matchW));
    addDockWidget(Qt::BottomDockWidgetArea, matchDock);

    // 3b. Ad Switcher Dock (standalone movable/floatable panel below Match Sync & Broadcast Overlays)
    auto* adSwitcherDock = new QDockWidget("Ad Switcher", this);
    adSwitcherDock->setObjectName("dock_ad_switcher");
    auto* autoAdBox = new QWidget();
    auto* autoAdL = new QVBoxLayout(autoAdBox);
    autoAdL->setContentsMargins(6, 4, 6, 4);
    autoAdL->setSpacing(4);
    auto* autoAdTop = new QHBoxLayout();
    autoAdTop->setContentsMargins(0, 0, 0, 0);
    autoAdTop->setSpacing(6);
    m_autoAdCheck = new QCheckBox("Auto Ad After Over");
    m_autoAdCheck->setToolTip("Automatically switch to the selected Ad Scene after every completed over, then return to live");
    m_autoAdCheck->setStyleSheet("font-size: 11px; font-weight: 700; color: #F59E0B;");
    m_autoAdSecSpin = new QSpinBox();
    m_autoAdSecSpin->setRange(5, 300);
    m_autoAdSecSpin->setValue(30);
    m_autoAdSecSpin->setSuffix("s");
    m_autoAdSecSpin->setMaximumWidth(64);
    m_autoAdSecSpin->setToolTip("Duration to play the Ad Scene before returning to the live scene");
    autoAdTop->addWidget(m_autoAdCheck, 1);
    autoAdTop->addWidget(m_autoAdSecSpin);
    auto* autoAdRow2 = new QHBoxLayout();
    autoAdRow2->setContentsMargins(0, 0, 0, 0);
    autoAdRow2->setSpacing(6);
    m_autoAdSceneCombo = new QComboBox();
    m_autoAdSceneCombo->setToolTip("Select which scene plays automatically after each completed over (or when triggered manually)");
    m_autoAdTriggerBtn = new QPushButton("Play Ad");
    m_autoAdTriggerBtn->setMaximumWidth(72);
    m_autoAdTriggerBtn->setToolTip("Manually trigger the selected Ad Scene now (auto-returns after the set duration)");
    m_autoAdTriggerBtn->setStyleSheet("QPushButton { background: #B45309; color: white; border: none; border-radius: 3px; padding: 3px 8px; font-size: 11px; font-weight: 700; } QPushButton:hover { background: #D97706; }");
    autoAdRow2->addWidget(m_autoAdSceneCombo, 1);
    autoAdRow2->addWidget(m_autoAdTriggerBtn);
    m_autoAdStatusLabel = new QLabel();
    m_autoAdStatusLabel->setStyleSheet("font-size: 10px; font-weight: 700; color: #F59E0B;");
    m_autoAdStatusLabel->setVisible(false);
    autoAdL->addLayout(autoAdTop);
    autoAdL->addLayout(autoAdRow2);
    autoAdL->addWidget(m_autoAdStatusLabel);
    autoAdL->addStretch(1);
    adSwitcherDock->setWidget(wrapDockScrollable(autoAdBox));
    addDockWidget(Qt::BottomDockWidgetArea, adSwitcherDock);
    splitDockWidget(matchDock, adSwitcherDock, Qt::Vertical);

    connect(m_autoAdTriggerBtn, &QPushButton::clicked, this, [this]() {
        if (m_autoAdPlaying) {
            stopOverBreakAd(true);
        } else {
            triggerOverBreakAd(true);
        }
    });

    m_autoAdTimer = new QTimer(this);
    m_autoAdTimer->setInterval(1000);
    connect(m_autoAdTimer, &QTimer::timeout, this, [this]() {
        if (!m_autoAdPlaying) { m_autoAdTimer->stop(); return; }
        --m_autoAdRemainingSec;
        if (m_autoAdRemainingSec <= 0) {
            stopOverBreakAd(true);
        } else if (m_autoAdStatusLabel) {
            m_autoAdStatusLabel->setText(QString("Ad playing — returning in %1s").arg(m_autoAdRemainingSec));
        }
    });
    connect(m_autoAdCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!checked && m_autoAdPlaying) stopOverBreakAd(true);
        refreshScenesList();
    });
    connect(m_autoAdSceneCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0 && m_autoAdSceneCombo) {
            m_autoAdSceneId = m_autoAdSceneCombo->itemData(idx).toString().toStdString();
            refreshScenesList();
        }
    });

    // 4. Audio Mixer Dock (Side-by-side with Match Sync, responsive for any dock area)
    auto* audioDock = new QDockWidget("Audio Mixer", this);
    audioDock->setObjectName("dock_audio");
    auto* audioW = new QWidget();
    auto* audioL = new QVBoxLayout(audioW);
    audioL->setContentsMargins(6, 4, 6, 4);
    audioL->setSpacing(4);

    auto* audioTopRow = new QHBoxLayout();
    audioTopRow->setSpacing(5);
    m_micDeviceCombo = new QComboBox();
    m_micDeviceCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_micDeviceCombo->setMinimumContentsLength(8);
    m_micDeviceCombo->setMinimumWidth(85);
    m_micDeviceCombo->setMaximumWidth(185);
    m_micDeviceCombo->setToolTip("Select microphone / USB audio interface");
    const auto micDevices = cc::AudioEngine::enumerateInputDevices();
    for (const auto& d : micDevices) {
        m_micDeviceCombo->addItem(QString::fromStdString(d.friendlyName), QString::fromStdString(d.id));
    }
    if (micDevices.empty()) {
        m_micDeviceCombo->addItem("Default Microphone", "");
    }
    m_audioTitle = new QLabel("Mic (-60 dB)");
    m_audioTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_audioTitle->setMinimumWidth(68);
    m_audioTitle->setStyleSheet("font-size: 10px; color: #CBD5E1; font-weight: 600;");
    m_vuMeter = new QProgressBar();
    m_vuMeter->setRange(0, 100);
    m_vuMeter->setTextVisible(false);
    m_vuMeter->setMaximumHeight(8);
    m_vuMeter->setMinimumWidth(30);
    m_vuMeter->setStyleSheet("QProgressBar { background: #1E293B; border-radius: 3px; } QProgressBar::chunk { background: #10B981; border-radius: 3px; }");
    audioTopRow->addWidget(m_micDeviceCombo);
    audioTopRow->addWidget(m_audioTitle);
    audioTopRow->addWidget(m_vuMeter, 1);

    connect(m_micDeviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx < 0 || !m_micDeviceCombo) return;
        const QString devId = m_micDeviceCombo->itemData(idx).toString();
        const QString devName = m_micDeviceCombo->itemText(idx);
        m_engine.audio().setPrimaryInputDevice(devId.toStdString(), devName.toStdString());
        scheduleProfileSave();
    });

    const QString muteBtnStyle =
        "QPushButton { background: #1E293B; color: #E2E8F0; font-weight: 700; padding: 2px 6px; border-radius: 4px; border: 1px solid #334155; font-size: 10px; }"
        "QPushButton:hover { background: #334155; }"
        "QPushButton:checked { background: #DC2626; color: #FFFFFF; font-weight: 800; border: 1px solid #F87171; }";
    const QString monBtnStyle =
        "QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 700; padding: 2px 6px; border-radius: 4px; border: 1px solid #334155; font-size: 10px; }"
        "QPushButton:hover { background: #334155; }"
        "QPushButton:checked { background: #0284C7; color: #FFFFFF; font-weight: 800; border: 1px solid #38BDF8; }";

    auto* audioCtrlRow = new QHBoxLayout();
    audioCtrlRow->setSpacing(4);
    m_gainSlider = new QSlider(Qt::Horizontal);
    m_gainSlider->setRange(0, 200);
    m_gainSlider->setValue(100);
    m_gainSlider->setMinimumWidth(45);
    m_muteBtn = new QPushButton("Mute");
    m_muteBtn->setCheckable(true);
    m_muteBtn->setMinimumWidth(54);
    m_muteBtn->setStyleSheet(muteBtnStyle);
    m_monitorBtn = new QPushButton("🎧 Mon");
    m_monitorBtn->setCheckable(true);
    m_monitorBtn->setMinimumWidth(52);
    m_monitorBtn->setToolTip("Hear your microphone live in headphones/speakers");
    m_monitorBtn->setStyleSheet(monBtnStyle);
    audioCtrlRow->addWidget(m_gainSlider, 1);
    audioCtrlRow->addWidget(m_muteBtn);
    audioCtrlRow->addWidget(m_monitorBtn);

    auto* audioDspRow = new FlowLayout(nullptr, 0, 6, 2);
    m_delaySpin = new QSpinBox();
    m_delaySpin->setRange(0, 500);
    m_delaySpin->setSuffix("ms");
    m_delaySpin->setMaximumWidth(62);
    m_hpfCheck = new QCheckBox("HPF");
    m_hpfCheck->setToolTip("Wind High-Pass Filter (80 Hz)");
    m_hpfCheck->setChecked(true);
    m_gateCheck = new QCheckBox("Gate");
    m_gateCheck->setToolTip("Noise Gate");
    m_limiterCheck = new QCheckBox("Lim");
    m_limiterCheck->setToolTip("Compressor / Limiter");
    m_limiterCheck->setChecked(true);
    audioDspRow->addWidget(m_delaySpin);
    audioDspRow->addWidget(m_hpfCheck);
    audioDspRow->addWidget(m_gateCheck);
    audioDspRow->addWidget(m_limiterCheck);

    connect(m_muteBtn, &QPushButton::toggled, this, [this](bool muted) {
        if (m_muteBtn) m_muteBtn->setText(muted ? "✕ Muted" : "Mute");
        scheduleProfileSave();
    });
    connect(m_monitorBtn, &QPushButton::toggled, this, [this](bool on) {
        m_engine.audio().setMonitorEnabled(on);
        if (m_monitorBtn) m_monitorBtn->setText(on ? "🎧 ON" : "🎧 Mon");
        scheduleProfileSave();
        statusBar()->showMessage(on ? "Mic Headphone Monitoring ON" : "Mic Headphone Monitoring OFF", 2500);
    });

    // Desktop / Browser / Media Loopback Audio row
    auto* deskRow = new QHBoxLayout();
    deskRow->setSpacing(4);
    auto* deskLbl = new QLabel("Desktop");
    deskLbl->setStyleSheet("font-size: 10px; color: #38BDF8; font-weight: 700; min-width: 46px;");
    m_deskVuMeter = new QProgressBar();
    m_deskVuMeter->setRange(0, 100);
    m_deskVuMeter->setTextVisible(false);
    m_deskVuMeter->setMaximumHeight(7);
    m_deskVuMeter->setMinimumWidth(28);
    m_deskVuMeter->setMaximumWidth(75);
    m_deskVuMeter->setStyleSheet("QProgressBar { background: #1E293B; border-radius: 3px; } QProgressBar::chunk { background: #38BDF8; border-radius: 3px; }");
    m_deskGainSlider = new QSlider(Qt::Horizontal);
    m_deskGainSlider->setRange(0, 200);
    m_deskGainSlider->setValue(80);
    m_deskGainSlider->setMinimumWidth(45);
    m_deskMuteBtn = new QPushButton("Mute");
    m_deskMuteBtn->setCheckable(true);
    m_deskMuteBtn->setMinimumWidth(54);
    m_deskMuteBtn->setStyleSheet(muteBtnStyle);
    deskRow->addWidget(deskLbl);
    deskRow->addWidget(m_deskVuMeter);
    deskRow->addWidget(m_deskGainSlider, 1);
    deskRow->addWidget(m_deskMuteBtn);

    auto updateDesktopAudio = [this]() {
        const bool dMuted = m_deskMuteBtn->isChecked();
        m_deskMuteBtn->setText(dMuted ? "✕ Muted" : "Mute");
        m_engine.audio().setDesktopAudioGain(static_cast<float>(m_deskGainSlider->value()) / 100.0f);
        m_engine.audio().setDesktopAudioMuted(dMuted);
        scheduleProfileSave();
    };
    connect(m_deskGainSlider, &QSlider::valueChanged, this, updateDesktopAudio);
    connect(m_deskMuteBtn, &QPushButton::toggled, this, updateDesktopAudio);
    connect(m_deskMuteBtn, &QPushButton::toggled, this, [this](bool) { scheduleProfileSave(); });

    // Wireless / USB Phone Camera Microphone row (CricketCore Cam)
    auto* phoneRow = new QHBoxLayout();
    phoneRow->setSpacing(4);
    auto* phoneLbl = new QLabel("Phone");
    phoneLbl->setToolTip("Wireless / USB Phone Microphone (from CricketCore Cam)");
    phoneLbl->setStyleSheet("font-size: 10px; color: #34D399; font-weight: 700; min-width: 46px;");
    m_phoneVuMeter = new QProgressBar();
    m_phoneVuMeter->setRange(0, 100);
    m_phoneVuMeter->setTextVisible(false);
    m_phoneVuMeter->setMaximumHeight(7);
    m_phoneVuMeter->setMinimumWidth(28);
    m_phoneVuMeter->setMaximumWidth(75);
    m_phoneVuMeter->setStyleSheet("QProgressBar { background: #1E293B; border-radius: 3px; } QProgressBar::chunk { background: #10B981; border-radius: 3px; }");
    m_phoneGainSlider = new QSlider(Qt::Horizontal);
    m_phoneGainSlider->setRange(0, 200);
    m_phoneGainSlider->setValue(100);
    m_phoneGainSlider->setMinimumWidth(45);
    m_phoneMuteBtn = new QPushButton("Mute");
    m_phoneMuteBtn->setCheckable(true);
    m_phoneMuteBtn->setMinimumWidth(54);
    m_phoneMuteBtn->setStyleSheet(muteBtnStyle);
    phoneRow->addWidget(phoneLbl);
    phoneRow->addWidget(m_phoneVuMeter);
    phoneRow->addWidget(m_phoneGainSlider, 1);
    phoneRow->addWidget(m_phoneMuteBtn);

    auto updatePhoneAudio = [this]() {
        const bool pMuted = m_phoneMuteBtn->isChecked();
        m_phoneMuteBtn->setText(pMuted ? "✕ Muted" : "Mute");
        m_engine.audio().setPhoneAudioGain(static_cast<float>(m_phoneGainSlider->value()) / 100.0f);
        m_engine.audio().setPhoneAudioMuted(pMuted);
    };
    connect(m_phoneGainSlider, &QSlider::valueChanged, this, updatePhoneAudio);
    connect(m_phoneMuteBtn, &QPushButton::toggled, this, updatePhoneAudio);
    connect(m_phoneMuteBtn, &QPushButton::toggled, this, [this](bool) { scheduleProfileSave(); });

    m_sourceMixerLayout = new QVBoxLayout();
    m_sourceMixerLayout->setContentsMargins(0, 2, 0, 0);
    m_sourceMixerLayout->setSpacing(3);

    audioL->addLayout(audioTopRow);
    audioL->addLayout(audioCtrlRow);
    audioL->addLayout(audioDspRow);
    audioL->addLayout(deskRow);
    audioL->addLayout(phoneRow);
    audioL->addLayout(m_sourceMixerLayout);
    audioL->addStretch(1);

    audioDock->setWidget(wrapDockScrollable(audioW));
    splitDockWidget(matchDock, audioDock, Qt::Horizontal);

    // 5. Dedicated Instant Replay Dock:
    //    Top Title Bar: Save 20s | Play Replay | Speed | Auto-Save | Auto-Play | Clips
    //    Body Row 1: Active Players (Striker, Non-Striker, Bowler) for 1-click clip tagging + Compilations dropdown
    //    Body Row 2: Replay Scrub Slider (Pause/Resume + Seek bar + Timecode)
    //    Body Row 3: Saved Clips list (showing player compilation tags)
    auto* replayDock = new QDockWidget("Instant Replay", this);
    replayDock->setObjectName("dock_replays");

    auto* replayW = new QWidget();
    auto* replayL = new QVBoxLayout(replayW);
    replayL->setContentsMargins(4, 4, 4, 4);
    replayL->setSpacing(3);

    // Responsive Replay Controls strip (wraps cleanly for any dock width/area)
    auto* replayCtrlFlow = new FlowLayout(nullptr, 0, 4, 3);
    m_replayBtn = new QPushButton("Save 20s");
    m_replayBtn->setToolTip("Save instant replay clip(s) from enabled buffers");
    m_replayBtn->setStyleSheet("QPushButton { background: #1E293B; color: #38BDF8; font-weight: 700; padding: 2px 7px; border-radius: 3px; border: 1px solid #38BDF8; font-size: 10px; }"
                               "QPushButton:hover { background: #0F172A; }");
    m_playReplayBtn = new QPushButton("Play Replay");
    m_playReplayBtn->setStyleSheet("QPushButton { background: #1E1B4B; color: #C4B5FD; font-weight: 700; padding: 2px 7px; border-radius: 3px; border: 1px solid #8B5CF6; font-size: 10px; }"
                                   "QPushButton:hover { background: #312E81; }");
    auto* speedWrap = new QWidget();
    auto* speedRow = new QHBoxLayout(speedWrap);
    speedRow->setContentsMargins(2, 0, 2, 0);
    speedRow->setSpacing(4);
    m_replaySpeedSlider = new QSlider(Qt::Horizontal);
    m_replaySpeedSlider->setRange(25, 200);
    m_replaySpeedSlider->setSingleStep(5);
    m_replaySpeedSlider->setPageStep(25);
    m_replaySpeedSlider->setValue(50);
    m_replaySpeedSlider->setFixedWidth(92);
    m_replaySpeedSlider->setToolTip("Replay & Video Source playback speed (0.25x – 2.00x) — applies immediately");
    m_replaySpeedLabel = new QLabel("0.50x");
    m_replaySpeedLabel->setFixedWidth(36);
    m_replaySpeedLabel->setStyleSheet("color: #38BDF8; font-weight: 800; font-size: 10px;");
    speedRow->addWidget(m_replaySpeedSlider);
    speedRow->addWidget(m_replaySpeedLabel);
    m_autoReplayCheck = new QCheckBox("Auto-Save");
    m_autoReplayCheck->setToolTip("Auto-save instant replay clips (including checked scenes) on FOUR, SIX, or WICKET");
    m_autoReplayCheck->setChecked(true);
    m_autoReplayCheck->setStyleSheet("QCheckBox { font-size: 10px; color: #CBD5E1; }");
    m_autoPlayReplayCheck = new QCheckBox("Auto-Play");
    m_autoPlayReplayCheck->setToolTip("Automatically play saved replay on-air after FOUR, SIX, or WICKET");
    m_autoPlayReplayCheck->setChecked(false);
    m_autoPlayReplayCheck->setStyleSheet("QCheckBox { font-size: 10px; color: #C4B5FD; }");
    m_folderBtn = new QPushButton("Clips");
    m_folderBtn->setToolTip("Open saved replay clips folder");
    m_folderBtn->setStyleSheet("QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 600; padding: 2px 6px; border-radius: 3px; font-size: 10px; }");

    replayCtrlFlow->addWidget(m_replayBtn);
    replayCtrlFlow->addWidget(m_playReplayBtn);
    replayCtrlFlow->addWidget(speedWrap);
    replayCtrlFlow->addWidget(m_autoReplayCheck);
    replayCtrlFlow->addWidget(m_autoPlayReplayCheck);
    replayCtrlFlow->addWidget(m_folderBtn);
    replayL->addLayout(replayCtrlFlow);

    // Row 1: Live Active Players (Batter 1, Batter 2, Bowler) + Compilations Dropdown (auto-wraps)
    auto* playersRow = new FlowLayout(nullptr, 0, 3, 3);
    const QString playerBtnStyle =
        "QPushButton { background: #1E293B; color: #E2E8F0; font-weight: 700; padding: 3px 7px; border-radius: 4px; border: 1px solid #334155; font-size: 10px; }"
        "QPushButton:checked { background: #059669; color: #FFFFFF; border-color: #34D399; }"
        "QPushButton:hover { background: #334155; }";

    m_strikerTagBtn = new QPushButton("🏏 Batter 1");
    m_nonStrikerTagBtn = new QPushButton("🏏 Batter 2");
    m_bowlerTagBtn = new QPushButton("⚾ Bowler");
    for (auto* pb : {m_strikerTagBtn, m_nonStrikerTagBtn, m_bowlerTagBtn}) {
        pb->setCheckable(true);
        pb->setStyleSheet(playerBtnStyle);
        pb->setToolTip("Click player name, then click any replay clip below to tag it for their compilation");
    }

    m_compilationsBtn = new QPushButton("Compilations  ");
    m_compilationsBtn->setStyleSheet(
        "QPushButton { background: #312E81; color: #E0E7FF; font-weight: 800; padding: 3px 9px; border-radius: 4px; border: 1px solid #6366F1; font-size: 10px; text-align: left; }"
        "QPushButton:hover { background: #4338CA; }"
        "QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 5px; }");
    m_compilationsMenu = new QMenu(m_compilationsBtn);
    m_compilationsMenu->setStyleSheet(
        "QMenu { background: #0F172A; color: #F8FAFC; border: 1px solid #334155; padding: 4px; }"
        "QMenu::item { padding: 5px 20px 5px 10px; border-radius: 4px; }"
        "QMenu::item:selected { background: #1E293B; }");
    m_compilationsBtn->setMenu(m_compilationsMenu);

    playersRow->addWidget(m_strikerTagBtn);
    playersRow->addWidget(m_nonStrikerTagBtn);
    playersRow->addWidget(m_bowlerTagBtn);
    playersRow->addWidget(m_compilationsBtn);

    connect(m_strikerTagBtn, &QPushButton::clicked, this, [this]() {
        const QString name = m_liveStrikerName.isEmpty() ? QString("Batter 1") : m_liveStrikerName;
        selectActiveTagPlayer(m_selectedTagPlayer == name ? QString() : name);
    });
    connect(m_nonStrikerTagBtn, &QPushButton::clicked, this, [this]() {
        const QString name = m_liveNonStrikerName.isEmpty() ? QString("Batter 2") : m_liveNonStrikerName;
        selectActiveTagPlayer(m_selectedTagPlayer == name ? QString() : name);
    });
    connect(m_bowlerTagBtn, &QPushButton::clicked, this, [this]() {
        const QString name = m_liveBowlerName.isEmpty() ? QString("Bowler") : m_liveBowlerName;
        selectActiveTagPlayer(m_selectedTagPlayer == name ? QString() : name);
    });

    // Row 2: Replay Scrub Slider + Pause/Resume + 1-Button Mark In / Mark Out & Save Trimmer + Timecode
    auto* scrubRow = new QHBoxLayout();
    scrubRow->setSpacing(3);
    m_replayPrevFrameBtn = new QPushButton("◀|");
    m_replayPrevFrameBtn->setMaximumWidth(26);
    m_replayPrevFrameBtn->setEnabled(false);
    m_replayPrevFrameBtn->setToolTip("Step backward 1 frame (pauses playback)");
    m_replayPauseBtn = new QPushButton("⏸");
    m_replayPauseBtn->setMaximumWidth(26);
    m_replayPauseBtn->setEnabled(false);
    m_replayPauseBtn->setToolTip("Pause / Resume replay in Preview or Program");
    m_replayNextFrameBtn = new QPushButton("|▶");
    m_replayNextFrameBtn->setMaximumWidth(26);
    m_replayNextFrameBtn->setEnabled(false);
    m_replayNextFrameBtn->setToolTip("Step forward 1 frame (pauses playback)");
    m_trimToggleBtn = new QPushButton("Mark In");
    m_trimToggleBtn->setEnabled(false);
    m_trimToggleBtn->setToolTip("Click once before bowler delivers (Mark In), click again after shot (Mark Out & Save trimmed clip)");
    m_trimToggleBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #38BDF8; font-weight: 800; padding: 2px 7px; border-radius: 3px; border: 1px solid #38BDF8; font-size: 10px; }"
        "QPushButton:disabled { border-color: #334155; color: #64748B; }");
    m_trimCancelBtn = new QPushButton("×");
    m_trimCancelBtn->setMaximumWidth(22);
    m_trimCancelBtn->setVisible(false);
    m_trimCancelBtn->setToolTip("Cancel Mark In");
    m_trimCancelBtn->setStyleSheet("QPushButton { background: #334155; color: #F8FAFC; font-weight: 800; padding: 2px; border-radius: 3px; font-size: 10px; }");
    m_replayScrubSlider = new QSlider(Qt::Horizontal);
    m_replayScrubSlider->setRange(0, 1000);
    m_replayScrubSlider->setMinimumWidth(40);
    m_replayScrubSlider->setEnabled(false);
    m_replayScrubSlider->setToolTip("Scrub replay clip (click a clip below to preview & trim off-air)");
    m_replayTimeLabel = new QLabel("00:00 / 00:00");
    m_replayTimeLabel->setStyleSheet("color: #94A3B8; font-size: 10px; font-weight: 700; min-width: 68px;");
    scrubRow->addWidget(m_replayPrevFrameBtn);
    scrubRow->addWidget(m_replayPauseBtn);
    scrubRow->addWidget(m_replayNextFrameBtn);
    scrubRow->addWidget(m_trimToggleBtn);
    scrubRow->addWidget(m_trimCancelBtn);
    scrubRow->addWidget(m_replayScrubSlider, 1);
    scrubRow->addWidget(m_replayTimeLabel);

    auto resetTrimUi = [this]() {
        m_trimInSec = -1.0;
        if (m_trimToggleBtn) {
            m_trimToggleBtn->setText("Mark In");
            m_trimToggleBtn->setStyleSheet(
                "QPushButton { background: #1E293B; color: #38BDF8; font-weight: 800; padding: 2px 7px; border-radius: 3px; border: 1px solid #38BDF8; font-size: 10px; }"
                "QPushButton:disabled { border-color: #334155; color: #64748B; }");
        }
        if (m_trimCancelBtn) m_trimCancelBtn->setVisible(false);
    };

    connect(m_trimCancelBtn, &QPushButton::clicked, this, [this, resetTrimUi]() {
        resetTrimUi();
        statusBar()->showMessage("Cancelled replay trim.", 2000);
    });

    connect(m_trimToggleBtn, &QPushButton::clicked, this, [this, resetTrimUi]() {
        double pos = 0.0, dur = 0.0;
        bool paused = false;
        if (!m_engine.replayPlaybackState(pos, dur, paused)) return;

        if (m_trimInSec < 0.0) {
            m_trimInSec = pos;
            if (m_trimToggleBtn) {
                m_trimToggleBtn->setText(QString("Out & Save (%1s)").arg(pos, 0, 'f', 1));
                m_trimToggleBtn->setStyleSheet(
                    "QPushButton { background: #B45309; color: #FFFFFF; font-weight: 800; padding: 2px 7px; border-radius: 3px; border: 1px solid #F59E0B; font-size: 10px; }");
            }
            if (m_trimCancelBtn) m_trimCancelBtn->setVisible(true);
            statusBar()->showMessage(QString("Marked IN at %1s — play/scrub to end of shot and click again to trim & save").arg(pos, 0, 'f', 1), 4000);
        } else {
            const double startSec = std::min(m_trimInSec, pos);
            const double endSec = std::max(m_trimInSec, pos);
            std::string srcPath = m_engine.previewReplayPath();
            if (srcPath.empty() && m_highlightsList && m_highlightsList->currentItem()) {
                srcPath = m_highlightsList->currentItem()->data(Qt::UserRole).toString().toStdString();
            }
            if (srcPath.empty()) {
                QMessageBox::information(this, "Trim Replay", "Select a replay clip in the list first.");
                resetTrimUi();
                return;
            }
            const QString outFile = QString::fromStdString(m_engine.recordingsDirectory())
                + "/replay_trim_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss")
                + QString("_%1s.mkv").arg(endSec - startSec, 0, 'f', 1);
            std::string msg;
            if (m_engine.trimReplayClipMkv(srcPath, startSec, endSec, outFile.toStdString(), msg)) {
                resetTrimUi();
                refreshHighlightsList();
                if (m_highlightsList) {
                    for (int i = 0; i < m_highlightsList->count(); ++i) {
                        if (m_highlightsList->item(i)->data(Qt::UserRole).toString() == outFile) {
                            m_highlightsList->setCurrentRow(i);
                            break;
                        }
                    }
                }
                statusBar()->showMessage(QString::fromStdString(msg) + " (ready to tag or Play Replay!)", 5500);
            } else {
                QMessageBox::warning(this, "Trim Failed", QString::fromStdString(msg));
                resetTrimUi();
            }
        }
    });

    connect(m_replayPrevFrameBtn, &QPushButton::clicked, this, [this]() {
        if (auto mediaSrc = activeTransportMediaSource()) {
            mediaSrc->stepFrame(-1);
            if (m_replayPauseBtn) m_replayPauseBtn->setText("▶");
        }
    });
    connect(m_replayNextFrameBtn, &QPushButton::clicked, this, [this]() {
        if (auto mediaSrc = activeTransportMediaSource()) {
            mediaSrc->stepFrame(1);
            if (m_replayPauseBtn) m_replayPauseBtn->setText("▶");
        }
    });
    connect(m_replayPauseBtn, &QPushButton::clicked, this, [this]() {
        bool isReplay = false;
        if (auto mediaSrc = activeTransportMediaSource(&isReplay)) {
            const bool nextPaused = !mediaSrc->isPaused();
            mediaSrc->setPaused(nextPaused);
            m_replayPauseBtn->setText(nextPaused ? "▶" : "⏸");
        }
    });
    connect(m_replayScrubSlider, &QSlider::sliderPressed, this, [this]() { m_replayScrubbing = true; });
    connect(m_replayScrubSlider, &QSlider::sliderReleased, this, [this]() {
        m_replayScrubbing = false;
        if (auto mediaSrc = activeTransportMediaSource()) {
            mediaSrc->seekToFraction(static_cast<float>(m_replayScrubSlider->value()) / 1000.0f);
        }
    });
    connect(m_replayScrubSlider, &QSlider::sliderMoved, this, [this](int val) {
        if (auto mediaSrc = activeTransportMediaSource()) {
            mediaSrc->seekToFraction(static_cast<float>(val) / 1000.0f);
        }
    });

    connect(m_autoReplayCheck, &QCheckBox::toggled, this, [this](bool) { scheduleProfileSave(); });
    connect(m_autoPlayReplayCheck, &QCheckBox::toggled, this, [this](bool) { scheduleProfileSave(); });
    connect(m_replaySpeedSlider, &QSlider::valueChanged, this, [this](int val) {
        const float speed = std::clamp(static_cast<float>(val) / 100.0f, 0.25f, 2.0f);
        if (m_replaySpeedLabel) {
            m_replaySpeedLabel->setText(QString("%1x").arg(speed, 0, 'f', 2));
        }
        // Apply immediately to active on-air replay & replay preview
        m_engine.setReplayPlaybackSpeed(speed);
        // Also apply immediately to active transport video/media source (if any)
        if (auto mediaSrc = activeTransportMediaSource()) {
            mediaSrc->setPlaybackSpeed(speed);
        }
        scheduleProfileSave();
    });

    m_highlightsList = new QListWidget();
    m_highlightsList->setToolTip("Single-click while a player is selected to tag clip • Double-click to play on-air");

    replayL->addLayout(playersRow);
    replayL->addLayout(scrubRow);
    replayL->addWidget(m_highlightsList, 1);
    replayDock->setWidget(replayW);
    addDockWidget(Qt::BottomDockWidgetArea, replayDock);

    // 6. Left & Right Social Side Panels (OBS-style persistent WebView2 Dashboard & Live Chat)
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);

    m_socialLeftDock = new QDockWidget("Social Dashboard", this);
    m_socialLeftDock->setObjectName("dock_social_left");
    m_socialLeftWidget = new SocialWebDockWidget({
        {"YouTube Studio", "https://studio.youtube.com"},
        {"Facebook Live", "https://www.facebook.com/live/producer"},
        {"Twitch Dashboard", "https://dashboard.twitch.tv"},
        {"Kick Dashboard", "https://dashboard.kick.com"},
    }, m_socialLeftDock);
    m_socialLeftDock->setWidget(m_socialLeftWidget);
    addDockWidget(Qt::LeftDockWidgetArea, m_socialLeftDock);

    // 7. Draggable, Detachable & Orientation-Adaptive Stingers Dock
    //    Adapts seamlessly between Vertical (middle column / side) and Horizontal (top / bottom bar)
    m_stingersDock = new QDockWidget("Stingers", this);
    m_stingersDock->setObjectName("dock_stingers");
    m_stingersDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    m_stingersDock->setAllowedAreas(Qt::AllDockWidgetAreas);

    auto* stingersWidget = new AdaptiveDockPanel(m_stingersDock);
    stingersWidget->setMinimumSize(94, 44);
    auto* stingersL = stingersWidget->boxLayout();
    stingersL->setContentsMargins(5, 5, 5, 5);
    stingersL->setSpacing(5);

    auto* stingerHdr = new QLabel("STINGERS");
    stingerHdr->setAlignment(Qt::AlignCenter);
    stingerHdr->setStyleSheet("color: #94A3B8; font-size: 9px; font-weight: 800; letter-spacing: 1px;");

    auto* replayTransBtn = new QPushButton("Replay ↻");
    replayTransBtn->setMinimumHeight(28);
    replayTransBtn->setToolTip("Manual Replay Transition: plays themed Replay Splash and cuts to Instant Replay");
    replayTransBtn->setStyleSheet(
        "QPushButton { background: #4C1D95; color: #F5F3FF; font-weight: 800; font-size: 11px; border: 1px solid #7C3AED; border-radius: 5px; padding: 0 7px; }"
        "QPushButton:hover { background: #6D28D9; }");

    auto* liveTransBtn = new QPushButton("Live ●");
    liveTransBtn->setMinimumHeight(28);
    liveTransBtn->setToolTip("Back to Live Transition: plays themed Live Splash and returns to Main Broadcast");
    liveTransBtn->setStyleSheet(
        "QPushButton { background: #991B1B; color: #FEF2F2; font-weight: 800; font-size: 11px; border: 1px solid #EF4444; border-radius: 5px; padding: 0 7px; }"
        "QPushButton:hover { background: #DC2626; }");

    auto* reviewTransBtn = new QPushButton("Review ⚖");
    reviewTransBtn->setMinimumHeight(28);
    reviewTransBtn->setToolTip("Umpire Review / DRS Transition: plays themed Review Splash and transitions Preview to Live");
    reviewTransBtn->setStyleSheet(
        "QPushButton { background: #92400E; color: #FFFBEB; font-weight: 800; font-size: 11px; border: 1px solid #F59E0B; border-radius: 5px; padding: 0 7px; }"
        "QPushButton:hover { background: #B45309; }");

    auto* themeStingerBtn = new QPushButton("Stinger ✦");
    themeStingerBtn->setMinimumHeight(28);
    themeStingerBtn->setToolTip("Theme Stinger Transition: plays full-screen themed wipe from Preview to Program");
    themeStingerBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #38BDF8; font-weight: 800; font-size: 11px; border: 1px solid #0284C7; border-radius: 5px; padding: 0 7px; }"
        "QPushButton:hover { background: #0369A1; color: #FFFFFF; }");

    auto* fmtSep = new QFrame();
    fmtSep->setFrameShape(QFrame::HLine);
    fmtSep->setStyleSheet("color: #334155;");

    auto* fmtHdr = new QLabel("FORMATS");
    fmtHdr->setAlignment(Qt::AlignCenter);
    fmtHdr->setStyleSheet("color: #94A3B8; font-size: 9px; font-weight: 800; letter-spacing: 1px;");

    auto makeFormatBtn = [this](const QString& label, const QString& bg, const QString& hover, const QString& border,
                                SplashType spType, const QString& title, const QString& sub) {
        auto* btn = new QPushButton(label);
        btn->setMinimumHeight(26);
        btn->setToolTip(QString("%1 Stinger Transition: plays full-screen %1 wipe and transitions Preview to Live").arg(label));
        btn->setStyleSheet(QString(
            "QPushButton { background: %1; color: #FFFFFF; font-weight: 800; font-size: 10px; border: 1px solid %3; border-radius: 5px; padding: 0 6px; }"
            "QPushButton:hover { background: %2; }").arg(bg, hover, border));
        connect(btn, &QPushButton::clicked, this, [this, spType, title, sub, label]() {
            playSplashTransition(spType, title, sub, [this]() {
                if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                    m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                    refreshScenesList();
                    refreshSourcesList();
                    if (m_switcherWidget) m_switcherWidget->refreshNow();
                    scheduleProfileSave();
                }
            });
            statusBar()->showMessage(label + " Broadcast Stinger triggered", 2500);
        });
        return btn;
    };

    auto* t10Btn  = makeFormatBtn("T10",       "#7E22CE", "#9333EA", "#C084FC", SplashType::FormatT10,  "T10 CRICKET",   "10-OVER BLITZ  •  LIVE BROADCAST");
    auto* t20Btn  = makeFormatBtn("T20",       "#BE185D", "#DB2777", "#F472B6", SplashType::FormatT20,  "T20 CRICKET",   "TWENTY20  •  MAXIMUM ACTION");
    auto* loBtn   = makeFormatBtn("Ltd Overs", "#0369A1", "#0284C7", "#38BDF8", SplashType::FormatODI,  "LIMITED OVERS", "LIMITED OVERS CRICKET  •  LIVE COVERAGE");
    auto* testBtn = makeFormatBtn("Test",      "#7F1D1D", "#B91C1C", "#F87171", SplashType::FormatTest, "TEST MATCH",    "FIVE-DAY CRICKET  •  LIVE COVERAGE");

    auto* fmtWrap = new QWidget(stingersWidget);
    auto* fmtGrid = new QGridLayout(fmtWrap);
    fmtGrid->setContentsMargins(0, 0, 0, 0);
    fmtGrid->setSpacing(4);
    fmtGrid->addWidget(t10Btn,  0, 0);
    fmtGrid->addWidget(t20Btn,  0, 1);
    fmtGrid->addWidget(loBtn,   1, 0);
    fmtGrid->addWidget(testBtn, 1, 1);

    stingersL->addWidget(stingerHdr);
    stingersL->addWidget(replayTransBtn);
    stingersL->addWidget(liveTransBtn);
    stingersL->addWidget(reviewTransBtn);
    stingersL->addWidget(themeStingerBtn);
    stingersL->addWidget(fmtSep);
    stingersL->addWidget(fmtHdr);
    stingersL->addWidget(fmtWrap);

    m_sfxMuteBtn = new QPushButton("🔊 SFX");
    m_sfxMuteBtn->setCheckable(true);
    m_sfxMuteBtn->setChecked(m_stingerSfxEnabled);
    m_sfxMuteBtn->setMinimumHeight(24);
    m_sfxMuteBtn->setToolTip("Toggle Stinger & Event Sound Effects ON/OFF (configure sounds in Settings → Audio)");
    m_sfxMuteBtn->setStyleSheet(
        "QPushButton { background: #1E293B; color: #94A3B8; font-weight: 700; font-size: 10px; border: 1px solid #334155; border-radius: 5px; padding: 0 6px; }"
        "QPushButton:checked { background: #065F46; color: #A7F3D0; border-color: #10B981; }"
        "QPushButton:hover { background: #334155; }");
    connect(m_sfxMuteBtn, &QPushButton::toggled, this, [this](bool on) {
        m_stingerSfxEnabled = on;
        m_engine.audio().setStingerSfxEnabled(on);
        m_sfxMuteBtn->setText(on ? "🔊 SFX" : "🔇 SFX");
        scheduleProfileSave();
    });
    stingersL->addWidget(m_sfxMuteBtn);
    stingersL->addStretch();

    stingersWidget->setOnOrientationChanged([stingerHdr, fmtHdr, fmtSep, fmtGrid, t10Btn, t20Btn, loBtn, testBtn](Qt::Orientation o) {
        const bool horiz = (o == Qt::Horizontal);
        stingerHdr->setVisible(!horiz);
        fmtHdr->setVisible(!horiz);
        fmtSep->setFrameShape(horiz ? QFrame::VLine : QFrame::HLine);
        fmtGrid->removeWidget(t10Btn);
        fmtGrid->removeWidget(t20Btn);
        fmtGrid->removeWidget(loBtn);
        fmtGrid->removeWidget(testBtn);
        if (horiz) {
            fmtGrid->addWidget(t10Btn,  0, 0);
            fmtGrid->addWidget(t20Btn,  0, 1);
            fmtGrid->addWidget(loBtn,   0, 2);
            fmtGrid->addWidget(testBtn, 0, 3);
        } else {
            fmtGrid->addWidget(t10Btn,  0, 0);
            fmtGrid->addWidget(t20Btn,  0, 1);
            fmtGrid->addWidget(loBtn,   1, 0);
            fmtGrid->addWidget(testBtn, 1, 1);
        }
    });

    connect(replayTransBtn, &QPushButton::clicked, this, [this]() {
        const float speed = selectedReplaySpeed();
        if (m_engine.isReplayOnAir()) {
            playSplashTransition(SplashType::ReplayIn, "INSTANT REPLAY",
                                 speed < 0.99f ? QString("SLOW-MO %1x").arg(speed, 0, 'g', 3) : QString("MATCH REPLAY"));
            return;
        }
        startReplayWithSplash({}, speed, false);
    });

    connect(liveTransBtn, &QPushButton::clicked, this, [this]() {
        if (m_engine.isReplayOnAir()) {
            stopReplayWithSplash();
            return;
        }
        playSplashTransition(SplashType::BackToLive, "BACK TO LIVE", "LIVE MATCH COVERAGE", [this]() {
            if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                refreshScenesList();
                refreshSourcesList();
                if (m_switcherWidget) m_switcherWidget->refreshNow();
                scheduleProfileSave();
            }
        });
        statusBar()->showMessage("Back to Live Splash Transition triggered", 2500);
    });

    connect(reviewTransBtn, &QPushButton::clicked, this, [this]() {
        playSplashTransition(SplashType::ReviewDRS, "UMPIRE REVIEW", "THIRD UMPIRE  •  DRS", [this]() {
            if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                refreshScenesList();
                refreshSourcesList();
                if (m_switcherWidget) m_switcherWidget->refreshNow();
                scheduleProfileSave();
            }
        });
        statusBar()->showMessage("Umpire Review / DRS Splash Transition triggered", 2500);
    });

    connect(themeStingerBtn, &QPushButton::clicked, this, [this]() {
        const QString themeName = m_themeCombo ? m_themeCombo->currentText().toUpper() : QString("CRICKETCORE");
        playSplashTransition(SplashType::ThemeStinger, "CRICKETCORE LIVE", themeName + "  •  BROADCAST", [this]() {
            m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
            refreshScenesList();
            refreshSourcesList();
            if (m_switcherWidget) m_switcherWidget->refreshNow();
            scheduleProfileSave();
        });
        statusBar()->showMessage("Theme Stinger Transition → Preview to Program", 2500);
    });

    m_stingersDock->setWidget(stingersWidget);
    addDockWidget(Qt::LeftDockWidgetArea, m_previewDock);
    splitDockWidget(m_socialLeftDock, m_previewDock, Qt::Horizontal);
    addDockWidget(Qt::LeftDockWidgetArea, m_transitionsDock);
    splitDockWidget(m_previewDock, m_transitionsDock, Qt::Horizontal);
    addDockWidget(Qt::LeftDockWidgetArea, m_stingersDock);
    splitDockWidget(m_transitionsDock, m_stingersDock, Qt::Vertical);

    connect(m_stingersDock, &QDockWidget::dockLocationChanged, this, [this, stingersWidget](Qt::DockWidgetArea area) {
        if (area == Qt::TopDockWidgetArea || area == Qt::BottomDockWidgetArea) {
            stingersWidget->setOrientationHint(Qt::Horizontal);
        } else if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
            stingersWidget->setOrientationHint(Qt::Vertical);
        }
        scheduleProfileSave();
    });
    connect(m_stingersDock, &QDockWidget::topLevelChanged, this, [this](bool) { scheduleProfileSave(); });

    // 8. Low-Resolution Multiview Video Switcher Dock (adaptive horizontal/vertical, draggable & detachable)
    m_switcherDock = new QDockWidget("Video Switcher", this);
    m_switcherDock->setObjectName("dock_switcher");
    m_switcherDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    m_switcherDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_switcherWidget = new VideoSwitcherWidget(&m_engine, m_switcherDock);
    m_switcherDock->setWidget(m_switcherWidget);
    addDockWidget(Qt::TopDockWidgetArea, m_switcherDock);
    connect(m_switcherWidget, &VideoSwitcherWidget::sourceClicked, this, &MainWindow::switchToSourceFromSwitcher);
    m_switcherWidget->setSourceFilter([this](const std::string& srcId, bool usedInAnyScene) {
        return isSourceVisibleInSwitcher(srcId, usedInAnyScene);
    });
    connect(m_switcherWidget, &VideoSwitcherWidget::settingsChanged, this, [this]() { scheduleProfileSave(); });
    connect(m_switcherDock, &QDockWidget::dockLocationChanged, this, [this](Qt::DockWidgetArea area) {
        if (m_switcherWidget) {
            if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
                m_switcherWidget->setOrientationHint(Qt::Vertical);
            } else if (area == Qt::TopDockWidgetArea || area == Qt::BottomDockWidgetArea) {
                m_switcherWidget->setOrientationHint(Qt::Horizontal);
            }
        }
        scheduleProfileSave();
    });
    connect(m_switcherDock, &QDockWidget::topLevelChanged, this, [this](bool) { scheduleProfileSave(); });

    m_socialRightDock = new QDockWidget("Live Chat", this);
    m_socialRightDock->setObjectName("dock_social_right");
    m_socialRightWidget = new SocialWebDockWidget({
        {"YouTube Live Chat", "https://studio.youtube.com"},
        {"Facebook Live", "https://www.facebook.com/live/producer"},
        {"Twitch Chat", "https://www.twitch.tv"},
        {"CricketCore Match", "https://cricketcore.pro"},
    }, m_socialRightDock);
    m_socialRightDock->setWidget(m_socialRightWidget);
    addDockWidget(Qt::RightDockWidgetArea, m_socialRightDock);

    connect(m_socialLeftWidget, &SocialWebDockWidget::navigationConfigChanged, this, [this](const QString&, const QString&) {
        scheduleProfileSave();
    });
    connect(m_socialRightWidget, &SocialWebDockWidget::navigationConfigChanged, this, [this](const QString&, const QString&) {
        scheduleProfileSave();
    });
    connect(m_socialLeftWidget, &SocialWebDockWidget::zoomChanged, this, [this](double) {
        scheduleProfileSave();
    });
    connect(m_socialRightWidget, &SocialWebDockWidget::zoomChanged, this, [this](double) {
        scheduleProfileSave();
    });

    if (m_viewMenu) {
        m_lightModeAct = m_viewMenu->addAction("Light Mode");
        m_lightModeAct->setCheckable(true);
        m_lightModeAct->setChecked(false);
        connect(m_lightModeAct, &QAction::toggled, this, [this](bool light) {
            applyAppTheme(light);
            scheduleProfileSave();
        });
        m_viewMenu->addSeparator();
        m_viewMenu->addAction(m_socialLeftDock->toggleViewAction());
        m_viewMenu->addAction(m_stingersDock->toggleViewAction());
        m_viewMenu->addAction(m_transitionsDock->toggleViewAction());
        m_viewMenu->addAction(m_switcherDock->toggleViewAction());
        m_viewMenu->addAction(m_socialRightDock->toggleViewAction());
        m_viewMenu->addSeparator();
        m_viewMenu->addAction(scenesDock->toggleViewAction());
        m_viewMenu->addAction(sourcesDock->toggleViewAction());
        m_viewMenu->addAction(matchDock->toggleViewAction());
        m_viewMenu->addAction(audioDock->toggleViewAction());
        m_viewMenu->addAction(replayDock->toggleViewAction());
        m_viewMenu->addSeparator();
        auto* showAllAct = m_viewMenu->addAction("Show All Panels");
        connect(showAllAct, &QAction::triggered, this, [this]() {
            for (auto* dock : findChildren<QDockWidget*>()) {
                if (dock == m_previewDock && !m_studioMode) continue;
                dock->show();
            }
            scheduleProfileSave();
        });
        auto* resetLayoutAct = m_viewMenu->addAction("Reset Default Layout");
        connect(resetLayoutAct, &QAction::triggered, this, &MainWindow::resetDefaultLayout);
    }

    // Comprehensive Help Menu (Tour, Layout Reset, Docs, Releases, About)
    auto* helpMenu = menuBar()->addMenu("Help");
    auto* tourAct = helpMenu->addAction("Start Interactive Studio Tour");
    connect(tourAct, &QAction::triggered, this, &MainWindow::showStudioTour);
    auto* helpResetLayoutAct = helpMenu->addAction("Reset Default Layout");
    connect(helpResetLayoutAct, &QAction::triggered, this, &MainWindow::resetDefaultLayout);
    helpMenu->addSeparator();
    auto* shortcutsAct = helpMenu->addAction("Keyboard Shortcuts & Hotkeys...");
    connect(shortcutsAct, &QAction::triggered, this, &MainWindow::openSettingsDialog);
    auto* errLogAct = helpMenu->addAction("View Error Log...");
    connect(errLogAct, &QAction::triggered, this, &MainWindow::openSettingsDialog);
    helpMenu->addSeparator();
    auto* docsAct = helpMenu->addAction("Online Documentation & User Guide");
    connect(docsAct, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl("https://cricketcore.pro/docs"));
    });
    auto* releasesAct = helpMenu->addAction("Release Notes & Updates");
    connect(releasesAct, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl("https://cricketcore.pro/docs#releases"));
    });
    helpMenu->addSeparator();
    auto* aboutAct = helpMenu->addAction("About CricketCore Desktop Pro");
    connect(aboutAct, &QAction::triggered, this, [this]() {
        QMessageBox::about(
            this,
            "About CricketCore Desktop Pro",
            "<h3>CricketCore Desktop Pro Broadcast Studio</h3>"
            "<p>Hardware-accelerated D3D11 cricket broadcast studio with multiview switcher, "
            "live slow-motion replay, stingers &amp; SFX, and CricketCore Match Sync.</p>"
            "<p>Documentation &amp; Releases: <a href=\"https://cricketcore.pro/docs\">https://cricketcore.pro/docs</a></p>");
    });

    // Ensure every single dock can snap to any edge (side, top, bottom), shrink freely, or detach
    for (auto* dock : findChildren<QDockWidget*>()) {
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
        dock->setMinimumSize(100, 68);
    }

    // Balanced proportions matching default broadcast control-room layout:
    // Top: Video Switcher | Middle: Social | Preview | (Transitions / Stingers) | Program | Live Chat
    resizeDocks({m_socialLeftDock, m_previewDock, m_transitionsDock}, {220, 340, 118}, Qt::Horizontal);
    resizeDocks({m_transitionsDock, m_stingersDock}, {210, 260}, Qt::Vertical);
    resizeDocks({m_socialRightDock}, {220}, Qt::Horizontal);
    resizeDocks({m_switcherDock}, {132}, Qt::Vertical);
    resizeDocks({scenesDock, sourcesDock, matchDock, audioDock, replayDock}, {165, 225, 340, 290, 260}, Qt::Horizontal);

    connect(scoreBarBtn, &QPushButton::clicked, this, [this]() {
        triggerBroadcastView("Lower Third", "Score Bar");
    });
    connect(hideOverlayBtn, &QPushButton::clicked, this, [this]() {
        triggerBroadcastView("Hidden", "Hidden");
    });

    connect(refreshBtn, &QPushButton::clicked, this, [this]() {
        m_pb.fetchRecentMatches();
        statusBar()->showMessage("Refreshing live matches from cricketcore.pro...", 2000);
    });

    connect(loadIdBtn, &QPushButton::clicked, this, [this, matchIdEdit]() {
        QString raw = matchIdEdit->text().trimmed();
        if (raw.isEmpty()) return;
        // Support pasting either a raw PocketBase ID or a full URL like https://cricketcore.pro/match/<id>
        if (raw.contains('/')) {
            const QUrl u(raw);
            const QStringList segs = u.path().split('/', Qt::SkipEmptyParts);
            if (!segs.isEmpty()) raw = segs.last();
        }
        if (raw.contains("match=")) {
            raw = raw.section("match=", 1, 1).section('&', 0, 0);
        }
        raw = raw.trimmed();
        if (!raw.isEmpty()) {
            m_activeMatchId = raw;
            m_pb.subscribeToMatch(raw);
            m_usingWebOverlay = true;
            m_webOverlay.setPocketBaseAuthJson(m_pb.rawAuthJson());
            m_webOverlay.loadOverlayUrl("https://cricketcore.pro/#/match/" + raw + "/broadcast");
            statusBar()->showMessage("Syncing Match ID + live web overlay: " + raw, 5000);
        }
    });

    connect(consoleBtn, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl("https://cricketcore.pro"));
    });

    connect(m_themeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_overlayRenderer.setTheme(static_cast<OverlayTheme>(idx));
        m_overlayRenderer.setScoreBarVisible(true);
        if (m_activeOverlayLabel) {
            m_activeOverlayLabel->setText("Overlay: " + m_themeCombo->currentText());
        }
        pushOverlayToGpu();
        if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
            QJsonObject patch;
            patch["scoreBarStyle"] = m_themeCombo->currentText();
            patch["currentView"] = "Lower Third";
            m_pb.patchMatchBroadcast(m_activeMatchId, patch);
        }
        saveStudioProfile();
    });

    connect(addPresetBtn, &QPushButton::clicked, this, [this]() {
        if (m_activeMatchId.isEmpty()) {
            QMessageBox::information(this, "Sync a Match First",
                                     "Select a live match (or paste a Match ID) and click Sync first so the Score Bar browser source knows which match to load.");
            return;
        }
        const QString styleName = m_themeCombo->currentText();
        const QString url = "https://cricketcore.pro/#/match/" + m_activeMatchId + "/broadcast?style=" + QUrl::toPercentEncoding(styleName);
        addBrowserSourceToPreview("Score Bar: " + styleName, url);
    });

    connect(syncBtn, &QPushButton::clicked, this, [this]() {
        const int idx = m_matchCombo->currentIndex();
        if (idx >= 0 && idx < static_cast<int>(m_loadedMatches.size())) {
            const auto& m = m_loadedMatches[idx];
            const QString mid = QString::fromStdString(m.id);
            m_activeMatchId = mid;
            m_pb.subscribeToMatch(mid);
            m_usingWebOverlay = true;
            m_webOverlay.setPocketBaseAuthJson(m_pb.rawAuthJson());
            m_webOverlay.loadOverlayUrl("https://cricketcore.pro/#/match/" + mid + "/broadcast");
            statusBar()->showMessage("Loading live CricketCore web overlay for match " + mid + "...", 5000);
        } else {
            m_pb.fetchRecentMatches();
        }
    });

    connect(fourBtn, &QPushButton::clicked, this, [this]() {
        triggerMatchEvent("FOUR", "FOUR!", "#2563EB");
    });
    connect(sixBtn, &QPushButton::clicked, this, [this]() {
        triggerMatchEvent("SIX", "MAXIMUM SIX!", "#7C3AED");
    });
    connect(wicketBtn, &QPushButton::clicked, this, [this]() {
        triggerMatchEvent("WICKET", "WICKET!", "#DC2626");
    });
}

void MainWindow::setupConnections() {
    connect(m_authBtn, &QPushButton::clicked, this, [this]() {
        if (m_pb.isAuthenticated()) {
            const auto res = QMessageBox::question(this, "Sign Out", "Sign out of " + m_pb.userEmail() + "?");
            if (res == QMessageBox::Yes) m_pb.signOut();
            return;
        }
        AuthDialog dlg(&m_pb, this);
        dlg.exec();
    });

    connect(&m_webOverlay, &WebOverlayHost::overlayFrameReady, this, [this](const cc::VideoFrame& frame) {
        if (m_usingWebOverlay) {
            m_engine.compositor().updateOverlayFrame(frame);
        }
    });

    connect(&m_webOverlay, &WebOverlayHost::statusChanged, this, [this](const QString& st) {
        statusBar()->showMessage(st, 4000);
    });

    connect(&m_pb, &PocketBaseSession::authStateChanged, this, [this](bool auth, const QString& name, const QString&) {
        m_authBtn->setText(auth ? ("Account: " + name) : "Sign In (Google)");
        m_pbStatusLabel->setText(auth ? "PocketBase: Signed In" : "PocketBase: Signed Out");
        if (auth) {
            m_webOverlay.setPocketBaseAuthJson(m_pb.rawAuthJson());
        }
        const QString nextAccount = m_pb.accountKey();
        if (!m_activeAccountKey.isEmpty() && nextAccount != m_activeAccountKey) {
            m_profileSaveTimer.stop();
            saveStudioProfile();
            switchAccountContext(nextAccount);
            statusBar()->showMessage(
                auth ? ("Loaded studio profiles for " + name)
                     : "Switched to Guest (Local) studio profiles",
                4000);
        } else {
            refreshProfilesMenu();
        }
    });

    connect(&m_pb, &PocketBaseSession::connectionStateChanged, this, [this](bool online) {
        m_overlayRenderer.setOfflineIndicator(!online);
        pushOverlayToGpu();
        m_pbStatusLabel->setText(online ? "PocketBase: Online (cricketcore.pro)" : "PocketBase: Offline (Local Cache)");
    });

    connect(&m_pb, &PocketBaseSession::matchesLoaded, this, [this](const std::vector<cc::MatchSummary>& matches) {
        m_loadedMatches = matches;
        m_matchCombo->clear();
        for (const auto& m : matches) {
            m_matchCombo->addItem(QString::fromStdString(m.title));
        }
        if (matches.empty()) {
            m_matchCombo->addItem("No Matches Found (Local Mode)");
        }
    });

    connect(&m_pb, &PocketBaseSession::fullMatchRecordUpdated, this,
            [this](const QString&, const QJsonObject& fullRecord) {
                updateLiveMatchGraphics(LiveMatchGraphicData::fromPocketBaseRecord(fullRecord));
            });

    connect(&m_pb, &PocketBaseSession::liveMatchUpdated, this,
            [this](const QString&, const QString& teamA, const QString& teamB,
                   const QString& scoreText, const QString& subLine, const QString& detailLine,
                   const QString& autoEvent, const QString& scoreBarStyle,
                   const QString& currentView, const QString& lowerThirdTitle,
                   const QString& lowerThirdSub) {
                m_liveTeamA = teamA;
                m_liveScoreText = scoreText;
                m_overlayRenderer.setMatchHeader(teamA, teamB, scoreText, subLine, detailLine);

                // Mirror Scoring Console ScoreBarStyle & Hidden view live
                if (!scoreBarStyle.isEmpty()) {
                    m_overlayRenderer.setScoreBarStyleByName(scoreBarStyle);
                    if (m_themeCombo) {
                        m_themeCombo->blockSignals(true);
                        m_themeCombo->setCurrentIndex(static_cast<int>(m_overlayRenderer.theme()));
                        m_themeCombo->blockSignals(false);
                    }
                }
                if (!currentView.isEmpty()) {
                    m_overlayRenderer.setScoreBarVisible(currentView != "Hidden");
                    if (m_activeOverlayLabel) {
                        m_activeOverlayLabel->setText("Overlay: " + (currentView == "Lower Third" ? QString("Score Bar") : currentView));
                    }
                }
                if (!lowerThirdTitle.isEmpty()) {
                    m_overlayRenderer.setLowerThird(lowerThirdTitle, lowerThirdSub);
                } else if (currentView == "Lower Third" || currentView == "Hidden") {
                    m_overlayRenderer.clearLowerThird();
                }

                if (!autoEvent.isEmpty()) {
                    const QString accent = (autoEvent == "WICKET") ? "#DC2626"
                                         : (autoEvent == "SIX")    ? "#7C3AED"
                                                                   : "#2563EB";
                    const QString banner = (autoEvent == "SIX") ? "MAXIMUM SIX!" : (autoEvent + "!");
                    triggerBroadcastEvent(banner, accent);

                    // Instantly auto-save RAM Replay clip(s) in background; optionally Auto-Play on-air
                    if (m_autoReplayCheck && m_autoReplayCheck->isChecked()) {
                        std::string replayMsg;
                        const QString ctx = buildReplayContextLabel(autoEvent);
                        if (m_engine.triggerInstantReplay(replayMsg, ctx.toStdString())) {
                            refreshScenesList();
                            refreshSourcesList();
                            refreshHighlightsList();
                            statusBar()->showMessage("Auto-saved: " + QString::fromStdString(replayMsg), 5000);
                            if (m_autoPlayReplayCheck && m_autoPlayReplayCheck->isChecked()) {
                                m_autoPlayReplayTimer.start(2500);
                            }
                        }
                    }
                } else {
                    pushOverlayToGpu();
                }
            });

    connect(m_scenesList, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const std::string sceneId = item->data(Qt::UserRole).toString().toStdString();
        if (sceneId.empty()) return;
        const bool checked = (item->checkState() == Qt::Checked);
        if (checked) {
            int checkedCount = 0;
            for (const auto& s : m_engine.sceneGraph().scenes()) {
                if (s.replayCapture && s.id != sceneId) ++checkedCount;
            }
            if (checkedCount >= 4) {
                m_scenesList->blockSignals(true);
                item->setCheckState(Qt::Unchecked);
                m_scenesList->blockSignals(false);
                statusBar()->showMessage("Up to 4 scenes can be checked for multi-scene replay capture.", 4000);
                return;
            }
        }
        m_engine.sceneGraph().setSceneReplayCapture(sceneId, checked);
        m_engine.syncMultiSceneReplayBuffers();
        scheduleProfileSave();
        statusBar()->showMessage(
            checked ? ("Enabled multi-scene replay buffer for: " + item->text())
                    : ("Disabled replay buffer for: " + item->text()),
            3000);
    });

    connect(m_scenesList, &QListWidget::currentRowChanged, this, [this](int row) {
        const auto scenes = m_engine.sceneGraph().scenes();
        if (row >= 0 && row < static_cast<int>(scenes.size())) {
            m_engine.sceneGraph().setPreviewScene(scenes[row].id);
            onSceneActivated(scenes[row].id);
            if (!m_studioMode) {
                // Studio Mode OFF: switching a scene immediately transitions LIVE (just like OBS)
                m_engine.sceneGraph().triggerTransition(selectedTransitionType(), selectedTransitionDurationMs());
                refreshScenesList();
                m_engine.syncMultiSceneReplayBuffers();
                statusBar()->showMessage("LIVE → " + QString::fromStdString(scenes[row].name), 2500);
            }
            refreshSourcesList();
            scheduleProfileSave();
        }
    });

    connect(m_scenesList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        // In Studio Mode ON, nothing goes directly to Live on scene click/double-click — use CUT / TRANS!
        if (m_studioMode) return;
        const int row = m_scenesList->currentRow();
        const auto scenes = m_engine.sceneGraph().scenes();
        if (row >= 0 && row < static_cast<int>(scenes.size())) {
            m_engine.sceneGraph().setPreviewScene(scenes[row].id);
            m_engine.sceneGraph().triggerTransition(selectedTransitionType(), selectedTransitionDurationMs());
            refreshScenesList();
            refreshSourcesList();
            m_engine.syncMultiSceneReplayBuffers();
            scheduleProfileSave();
            statusBar()->showMessage("LIVE → " + QString::fromStdString(scenes[row].name), 2500);
        }
    });

    connect(&m_pb, &PocketBaseSession::activePlayersUpdated, this,
            [this](const QString& striker, const QString& nonStriker, const QString& bowler, const QStringList& allPlayers) {
                m_liveStrikerName = striker;
                m_liveNonStrikerName = nonStriker;
                m_liveBowlerName = bowler;
                if (!allPlayers.isEmpty()) m_allMatchPlayers = allPlayers;
                if (m_strikerTagBtn) m_strikerTagBtn->setText("🏏 " + (striker.isEmpty() ? QString("Batter 1") : striker));
                if (m_nonStrikerTagBtn) m_nonStrikerTagBtn->setText("🏏 " + (nonStriker.isEmpty() ? QString("Batter 2") : nonStriker));
                if (m_bowlerTagBtn) m_bowlerTagBtn->setText("⚾ " + (bowler.isEmpty() ? QString("Bowler") : bowler));
            });

    connect(m_highlightsList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString clipPath = item->data(Qt::UserRole).toString();
        if (clipPath.isEmpty()) return;
        if (!m_selectedTagPlayer.isEmpty()) {
            toggleClipPlayerTag(clipPath, m_selectedTagPlayer);
            return;
        }
        if (!m_engine.isReplayOnAir() && m_engine.previewReplayFile(clipPath.toStdString(), selectedReplaySpeed())) {
            refreshScenesList();
            refreshSourcesList();
            statusBar()->showMessage("Previewing clip off-air: " + QFileInfo(clipPath).fileName() + " — scrub & click Mark In to trim", 4000);
        }
    });

    connect(m_highlightsList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString clipPath = item->data(Qt::UserRole).toString();
        if (clipPath.isEmpty()) {
            statusBar()->showMessage("This bookmark has no saved replay file attached.", 3000);
            return;
        }
        const float speed = selectedReplaySpeed();
        startReplayWithSplash(clipPath, speed, false);
    });

    connect(m_sourcesList, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        const std::string itemId = item->data(Qt::UserRole).toString().toStdString();
        const bool visible = (item->checkState() == Qt::Checked);
        m_engine.sceneGraph().setItemVisibility(sceneId, itemId, visible);

        // In Info Overlays scene, checking one built-in slate/graphic auto-switches from others (1-click design swap!)
        if (visible) {
            if (auto sc = m_engine.sceneGraph().getSceneCopy(sceneId)) {
                auto picked = m_engine.sceneGraph().getItemCopy(sceneId, itemId);
                const bool pickedInfo = picked && (picked->sourceId.rfind("slate_", 0) == 0 || picked->sourceId.rfind("mg_", 0) == 0);
                if (pickedInfo) {
                    bool changedOthers = false;
                    for (const auto& other : sc->items) {
                        const bool otherInfo = (other.sourceId.rfind("slate_", 0) == 0 || other.sourceId.rfind("mg_", 0) == 0);
                        if (other.id != itemId && other.visible && otherInfo) {
                            m_engine.sceneGraph().setItemVisibility(sceneId, other.id, false);
                            changedOthers = true;
                        }
                    }
                    if (changedOthers) {
                        refreshSourcesList();
                    }
                }
            }
        }
        refreshInfoOverlayDropdown();
        scheduleProfileSave();
    });

    // Audio mixer wiring
    auto updateAudio = [this]() {
        const auto chs = m_engine.audio().channels();
        if (chs.empty()) return;
        const std::string id = chs.front().id;
        m_engine.audio().setChannelGain(id, static_cast<float>(m_gainSlider->value()) / 100.0f);
        m_engine.audio().setChannelMuted(id, m_muteBtn->isChecked());
        m_engine.audio().setChannelDelayMs(id, m_delaySpin->value());
        cc::AudioFilterConfig f;
        f.highPassWindCut = m_hpfCheck->isChecked();
        f.noiseGate = m_gateCheck->isChecked();
        f.compressorLimiter = m_limiterCheck->isChecked();
        m_engine.audio().setChannelFilters(id, f);
    };
    connect(m_gainSlider, &QSlider::valueChanged, this, updateAudio);
    connect(m_muteBtn, &QPushButton::toggled, this, updateAudio);
    connect(m_delaySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateAudio);
    connect(m_hpfCheck, &QCheckBox::toggled, this, updateAudio);
    connect(m_gateCheck, &QCheckBox::toggled, this, updateAudio);
    connect(m_limiterCheck, &QCheckBox::toggled, this, updateAudio);

    // Output buttons
    connect(m_folderBtn, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(m_engine.recordingsDirectory())));
    });

    connect(m_destBtn, &QPushButton::clicked, this, [this]() {
        openSettingsDialog();
    });

    // Freeform Preview Canvas Drag + 4-Corner Resize + Magnetic Edge/Center Snapping
    auto snapEdge = [](float val, float target, float thresh = 0.025f) {
        return std::fabs(val - target) < thresh ? target : val;
    };

    m_previewView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_previewView, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(this);
        auto* fitAct = menu.addAction("Fit to Screen (Ctrl+F)");
        auto* centerAct = menu.addAction("Center on Screen (Ctrl+D)");
        menu.addSeparator();
        auto* pipTrAct = menu.addAction("Snap PiP Top-Right");
        auto* pipBlAct = menu.addAction("Snap PiP Bottom-Left");
        menu.addSeparator();
        auto* interactAct = menu.addAction("Interact with Browser Source...");
        auto* propsAct = menu.addAction("Source Properties...");

        QAction* picked = menu.exec(m_previewView->mapToGlobal(pos));
        if (!picked) return;
        if (picked == fitAct) fitSelectedToScreen();
        else if (picked == centerAct) centerSelectedOnScreen();
        else if (picked == interactAct) interactWithSelectedSource();
        else if (picked == propsAct) openSelectedSourceProperties();
        else if (picked == pipTrAct || picked == pipBlAct) {
            auto* cur = m_sourcesList->currentItem();
            if (cur) {
                const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
                if (picked == pipTrAct) m_engine.sceneGraph().updateItemTransform(m_engine.sceneGraph().previewSceneId(), itemId, 0.66f, 0.04f, 0.30f, 0.30f, 1.0f);
                else m_engine.sceneGraph().updateItemTransform(m_engine.sceneGraph().previewSceneId(), itemId, 0.04f, 0.62f, 0.30f, 0.30f, 1.0f);
                scheduleProfileSave();
            }
        }
    });

    connect(m_previewView, &D3D11ViewportWidget::canvasMousePressed, this, [this](float nx, float ny) {
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        // Check if user grabbed one of the 4 corner handles of the currently selected item first
        auto* cur = m_sourcesList->currentItem();
        std::string itemId = cur ? cur->data(Qt::UserRole).toString().toStdString() : std::string();
        if (!itemId.empty()) {
            if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, itemId)) {
                const float r = 0.032f;
                const float vx = item->x + item->width * item->cropLeft;
                const float vy = item->y + item->height * item->cropTop;
                const float vw = item->width * (1.0f - item->cropLeft - item->cropRight);
                const float vh = item->height * (1.0f - item->cropTop - item->cropBottom);
                const bool nearL = std::fabs(nx - vx) < r;
                const bool nearR = std::fabs(nx - (vx + vw)) < r;
                const bool nearT = std::fabs(ny - vy) < r;
                const bool nearB = std::fabs(ny - (vy + vh)) < r;
                const bool altHeld = (QGuiApplication::keyboardModifiers() & Qt::AltModifier);
                DragMode corner = DragMode::None;
                if (altHeld) {
                    if (nearL && ny >= vy - r && ny <= vy + vh + r) corner = DragMode::CropL;
                    else if (nearR && ny >= vy - r && ny <= vy + vh + r) corner = DragMode::CropR;
                    else if (nearT && nx >= vx - r && nx <= vx + vw + r) corner = DragMode::CropT;
                    else if (nearB && nx >= vx - r && nx <= vx + vw + r) corner = DragMode::CropB;
                } else {
                    if (nearL && nearT) corner = DragMode::ResizeTL;
                    else if (nearR && nearT) corner = DragMode::ResizeTR;
                    else if (nearL && nearB) corner = DragMode::ResizeBL;
                    else if (nearR && nearB) corner = DragMode::ResizeBR;
                }
                if (corner != DragMode::None) {
                    m_dragMode = corner;
                    m_dragItemId = itemId;
                    m_dragStartNx = nx;
                    m_dragStartNy = ny;
                    m_dragStartItem = *item;
                    return;
                }
            }
        }

        // Otherwise hit-test topmost visible source in Preview
        const std::string hit = m_engine.sceneGraph().hitTestItem(sceneId, nx, ny);
        if (hit.empty()) {
            m_engine.compositor().setSelectedPreviewItem({});
            m_dragMode = DragMode::None;
            return;
        }
        // Sync Sources list selection
        for (int i = 0; i < m_sourcesList->count(); ++i) {
            if (m_sourcesList->item(i)->data(Qt::UserRole).toString().toStdString() == hit) {
                m_sourcesList->setCurrentRow(i);
                break;
            }
        }
        m_engine.compositor().setSelectedPreviewItem(hit);
        if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, hit)) {
            m_dragMode = DragMode::Move;
            m_dragItemId = hit;
            m_dragStartNx = nx;
            m_dragStartNy = ny;
            m_dragStartItem = *item;
        }
    });

    connect(m_previewView, &D3D11ViewportWidget::canvasMouseMoved, this, [this, snapEdge](float nx, float ny) {
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        if (m_dragMode == DragMode::None) {
            // Update hover cursor over handles
            auto* cur = m_sourcesList->currentItem();
            if (cur) {
                const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
                if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, itemId)) {
                    const float r = 0.032f;
                    const bool nearL = std::fabs(nx - item->x) < r;
                    const bool nearR = std::fabs(nx - (item->x + item->width)) < r;
                    const bool nearT = std::fabs(ny - item->y) < r;
                    const bool nearB = std::fabs(ny - (item->y + item->height)) < r;
                    if ((nearL && nearT) || (nearR && nearB)) m_previewView->setCursor(Qt::SizeFDiagCursor);
                    else if ((nearR && nearT) || (nearL && nearB)) m_previewView->setCursor(Qt::SizeBDiagCursor);
                    else if (nx >= item->x && nx <= item->x + item->width && ny >= item->y && ny <= item->y + item->height)
                        m_previewView->setCursor(Qt::SizeAllCursor);
                    else m_previewView->setCursor(Qt::ArrowCursor);
                }
            }
            return;
        }

        const float dx = nx - m_dragStartNx;
        const float dy = ny - m_dragStartNy;
        float x = m_dragStartItem.x;
        float y = m_dragStartItem.y;
        float w = m_dragStartItem.width;
        float h = m_dragStartItem.height;
        const float minSz = 0.08f;

        if (m_dragMode == DragMode::CropL || m_dragMode == DragMode::CropR ||
            m_dragMode == DragMode::CropT || m_dragMode == DragMode::CropB) {
            float cl = m_dragStartItem.cropLeft;
            float cr = m_dragStartItem.cropRight;
            float ct = m_dragStartItem.cropTop;
            float cb = m_dragStartItem.cropBottom;
            const float invW = m_dragStartItem.width > 0.01f ? (1.0f / m_dragStartItem.width) : 1.0f;
            const float invH = m_dragStartItem.height > 0.01f ? (1.0f / m_dragStartItem.height) : 1.0f;
            if (m_dragMode == DragMode::CropL) cl = std::clamp(m_dragStartItem.cropLeft + dx * invW, 0.0f, 0.92f - cr);
            else if (m_dragMode == DragMode::CropR) cr = std::clamp(m_dragStartItem.cropRight - dx * invW, 0.0f, 0.92f - cl);
            else if (m_dragMode == DragMode::CropT) ct = std::clamp(m_dragStartItem.cropTop + dy * invH, 0.0f, 0.92f - cb);
            else if (m_dragMode == DragMode::CropB) cb = std::clamp(m_dragStartItem.cropBottom - dy * invH, 0.0f, 0.92f - ct);
            m_engine.sceneGraph().updateItemCrop(sceneId, m_dragItemId, cl, ct, cr, cb);
            return;
        }

        if (m_dragMode == DragMode::Move) {
            x += dx;
            y += dy;
            // OBS-style magnetic snap to canvas edges & center
            x = snapEdge(x, 0.0f);
            y = snapEdge(y, 0.0f);
            if (std::fabs((x + w) - 1.0f) < 0.025f) x = 1.0f - w;
            if (std::fabs((y + h) - 1.0f) < 0.025f) y = 1.0f - h;
            if (std::fabs((x + w * 0.5f) - 0.5f) < 0.02f) x = 0.5f - w * 0.5f;
            if (std::fabs((y + h * 0.5f) - 0.5f) < 0.02f) y = 0.5f - h * 0.5f;
        } else if (m_dragMode == DragMode::ResizeBR) {
            w = std::max(minSz, m_dragStartItem.width + dx);
            h = std::max(minSz, m_dragStartItem.height + dy);
            if (std::fabs((x + w) - 1.0f) < 0.025f) w = 1.0f - x;
            if (std::fabs((y + h) - 1.0f) < 0.025f) h = 1.0f - y;
        } else if (m_dragMode == DragMode::ResizeTR) {
            w = std::max(minSz, m_dragStartItem.width + dx);
            const float bottom = m_dragStartItem.y + m_dragStartItem.height;
            y = std::min(bottom - minSz, m_dragStartItem.y + dy);
            y = snapEdge(y, 0.0f);
            h = bottom - y;
            if (std::fabs((x + w) - 1.0f) < 0.025f) w = 1.0f - x;
        } else if (m_dragMode == DragMode::ResizeBL) {
            const float right = m_dragStartItem.x + m_dragStartItem.width;
            x = std::min(right - minSz, m_dragStartItem.x + dx);
            x = snapEdge(x, 0.0f);
            w = right - x;
            h = std::max(minSz, m_dragStartItem.height + dy);
            if (std::fabs((y + h) - 1.0f) < 0.025f) h = 1.0f - y;
        } else if (m_dragMode == DragMode::ResizeTL) {
            const float right = m_dragStartItem.x + m_dragStartItem.width;
            const float bottom = m_dragStartItem.y + m_dragStartItem.height;
            x = std::min(right - minSz, m_dragStartItem.x + dx);
            y = std::min(bottom - minSz, m_dragStartItem.y + dy);
            x = snapEdge(x, 0.0f);
            y = snapEdge(y, 0.0f);
            w = right - x;
            h = bottom - y;
        }

        m_engine.sceneGraph().updateItemTransform(sceneId, m_dragItemId, x, y, w, h, m_dragStartItem.opacity);
    });

    connect(m_previewView, &D3D11ViewportWidget::canvasMouseReleased, this, [this](float, float) {
        if (m_dragMode != DragMode::None) {
            m_dragMode = DragMode::None;
            scheduleProfileSave();
        }
    });

    // When Studio Mode is OFF, allow dragging/resizing sources directly on the single Live viewport
    connect(m_programView, &D3D11ViewportWidget::canvasMousePressed, this, [this](float nx, float ny) {
        if (!m_studioMode) emit m_previewView->canvasMousePressed(nx, ny);
    });
    connect(m_programView, &D3D11ViewportWidget::canvasMouseMoved, this, [this](float nx, float ny) {
        if (!m_studioMode) emit m_previewView->canvasMouseMoved(nx, ny);
    });
    connect(m_programView, &D3D11ViewportWidget::canvasMouseReleased, this, [this](float nx, float ny) {
        if (!m_studioMode) emit m_previewView->canvasMouseReleased(nx, ny);
    });

    connect(m_streamBtn, &QPushButton::toggled, this, [this](bool on) {
        if (on) {
            bool hasKey = false;
            for (const auto& d : m_engine.destinations()) {
                if (d.enabled && !d.rtmpUrl.empty() && !d.streamKey.empty()) hasKey = true;
            }
            if (!hasKey) {
                QMessageBox::information(this, "Add RTMP Stream Key",
                                         "Click 'RTMP Targets' first and add at least one RTMP URL + Stream Key (YouTube, Facebook, or custom RTMP).");
                m_streamBtn->blockSignals(true);
                m_streamBtn->setChecked(false);
                m_streamBtn->blockSignals(false);
                return;
            }
        }
        const bool active = m_engine.setStreaming(on);
        m_streamBtn->setText(active ? "STOP STREAM (LIVE)" : "GO LIVE (RTMP)");
    });
    connect(m_recordBtn, &QPushButton::toggled, this, [this](bool on) {
        std::string path;
        const bool active = m_engine.setRecording(on, &path);
        m_recordBtn->setText(active ? "STOP RECORDING" : "Record MKV");
        if (active && !path.empty()) {
            statusBar()->showMessage("Recording MKV -> " + QString::fromStdString(path), 6000);
        } else {
            statusBar()->showMessage("Saved MKV recording cleanly.", 4000);
        }
    });
    connect(m_replayBtn, &QPushButton::clicked, this, [this]() {
        std::string msg;
        const QString ctx = buildReplayContextLabel();
        if (m_engine.triggerInstantReplay(msg, ctx.toStdString())) {
            refreshScenesList();
            refreshSourcesList();
            refreshHighlightsList();
            statusBar()->showMessage(QString::fromStdString(msg), 5000);
        } else {
            statusBar()->showMessage(QString::fromStdString(msg), 4000);
        }
    });
    connect(m_playReplayBtn, &QPushButton::clicked, this, [this]() {
        if (m_engine.isReplayOnAir()) {
            stopReplayWithSplash();
            return;
        }
        const float speed = selectedReplaySpeed();
        startReplayWithSplash({}, speed, false);
    });
}

float MainWindow::selectedReplaySpeed() const {
    if (!m_replaySpeedSlider) return 0.5f;
    return std::clamp(static_cast<float>(m_replaySpeedSlider->value()) / 100.0f, 0.25f, 2.0f);
}

cc::TransitionType MainWindow::selectedTransitionType() const {
    if (!m_transitionCombo) return cc::TransitionType::Fade;
    switch (m_transitionCombo->currentIndex()) {
    case 1: return cc::TransitionType::SlideLeft;
    case 2: return cc::TransitionType::SlideRight;
    case 3: return cc::TransitionType::ZoomIn;
    case 4: return cc::TransitionType::DipToBlack;
    case 0:
    default: return cc::TransitionType::Fade;
    }
}

double MainWindow::selectedTransitionDurationMs() const {
    return m_transitionMsSpin ? static_cast<double>(m_transitionMsSpin->value()) : 400.0;
}

void MainWindow::refreshScenesList() {
    m_scenesList->blockSignals(true);
    m_scenesList->clear();
    const auto scenes = m_engine.sceneGraph().scenes();
    const std::string previewId = m_engine.sceneGraph().previewSceneId();
    const std::string programId = m_engine.sceneGraph().programSceneId();
    int selectRow = 0;
    QString previewName, programName;
    for (int i = 0; i < static_cast<int>(scenes.size()); ++i) {
        QString label = QString::fromStdString(scenes[i].name);
        if (scenes[i].id == programId) {
            programName = label;
            label += "  [LIVE]";
        }
        if (m_autoAdCheck && m_autoAdCheck->isChecked() && !m_autoAdSceneId.empty() && scenes[i].id == m_autoAdSceneId) {
            label += "  [AD]";
        }
        if (scenes[i].id == previewId) {
            previewName = QString::fromStdString(scenes[i].name);
            selectRow = i;
        }
        auto* lwItem = new QListWidgetItem(label);
        lwItem->setFlags(lwItem->flags() | Qt::ItemIsUserCheckable);
        lwItem->setCheckState(scenes[i].replayCapture ? Qt::Checked : Qt::Unchecked);
        lwItem->setData(Qt::UserRole, QString::fromStdString(scenes[i].id));
        lwItem->setToolTip("Check to capture this scene in Multi-Scene Instant Replay (up to 4 scenes)");
        m_scenesList->addItem(lwItem);
    }
    if (!scenes.empty()) m_scenesList->setCurrentRow(selectRow);
    if (m_previewHdrLabel) m_previewHdrLabel->setText("PREVIEW (STAGED): " + previewName.toUpper());
    if (m_programHdrLabel) m_programHdrLabel->setText("PROGRAM (LIVE): " + programName.toUpper());
    m_scenesList->blockSignals(false);
    if (m_autoAdSceneCombo) {
        m_autoAdSceneCombo->blockSignals(true);
        m_autoAdSceneCombo->clear();
        m_autoAdSceneCombo->addItem("Select Ad Scene...", QString());
        int adIdx = 0;
        for (int i = 0; i < static_cast<int>(scenes.size()); ++i) {
            const QString sid = QString::fromStdString(scenes[i].id);
            m_autoAdSceneCombo->addItem(QString::fromStdString(scenes[i].name), sid);
            if (scenes[i].id == m_autoAdSceneId) adIdx = i + 1;
        }
        m_autoAdSceneCombo->setCurrentIndex(adIdx);
        m_autoAdSceneCombo->blockSignals(false);
    }
    refreshInfoOverlayDropdown();
}

bool MainWindow::isSourceVisibleInSwitcher(const std::string& sourceId, bool usedInAnyScene) const {
    const QString key = QString::fromStdString(sourceId);
    auto it = m_switcherSourceOverrides.constFind(key);
    if (it != m_switcherSourceOverrides.constEnd()) {
        return it.value();
    }
    if (sourceId.rfind("slate_", 0) == 0 || sourceId.rfind("mg_", 0) == 0) {
        return usedInAnyScene;
    }
    return true;
}

void MainWindow::refreshSourcesList() {
    m_sourcesList->blockSignals(true);
    m_sourcesList->clear();
    if (auto scene = m_engine.sceneGraph().getSceneCopy(m_engine.sceneGraph().previewSceneId())) {
        for (const auto& item : scene->items) {
            auto* lwItem = new QListWidgetItem();
            lwItem->setData(Qt::UserRole, QString::fromStdString(item.id));
            lwItem->setSizeHint(QSize(0, 24));
            m_sourcesList->addItem(lwItem);

            // Build explicit row controls inside the item widget so visibility checkbox,
            // row selection, double-click properties, and SW toggle all work reliably.
            struct ClickableSourceRow : public QWidget {
                QListWidget* list;
                QListWidgetItem* item;
                std::function<void()> onDoubleClick;
                ClickableSourceRow(QListWidget* l, QListWidgetItem* it, std::function<void()> dbl, QWidget* parent = nullptr)
                    : QWidget(parent), list(l), item(it), onDoubleClick(std::move(dbl)) {}
                void mousePressEvent(QMouseEvent* e) override {
                    if (list && item) list->setCurrentItem(item);
                    QWidget::mousePressEvent(e);
                }
                void mouseDoubleClickEvent(QMouseEvent* e) override {
                    if (list && item) list->setCurrentItem(item);
                    if (onDoubleClick) onDoubleClick();
                    QWidget::mouseDoubleClickEvent(e);
                }
            };
            auto* rowW = new ClickableSourceRow(m_sourcesList, lwItem, [this]() { openSelectedSourceProperties(); }, m_sourcesList);
            rowW->setAttribute(Qt::WA_TranslucentBackground);
            rowW->setStyleSheet("background: transparent;");
            auto* rowL = new QHBoxLayout(rowW);
            rowL->setContentsMargins(4, 0, 4, 0);
            rowL->setSpacing(6);

            auto* visCheck = new QCheckBox(rowW);
            visCheck->setChecked(item.visible);
            visCheck->setToolTip("Show or hide this source in the scene");
            visCheck->setStyleSheet("QCheckBox { background: transparent; } QCheckBox::indicator { width: 14px; height: 14px; }");
            const std::string itemIdStr = item.id;
            connect(visCheck, &QCheckBox::toggled, this, [this, lwItem, itemIdStr](bool checked) {
                if (m_sourcesList && lwItem) m_sourcesList->setCurrentItem(lwItem);
                const std::string sceneId = m_engine.sceneGraph().previewSceneId();
                m_engine.sceneGraph().setItemVisibility(sceneId, itemIdStr, checked);
                if (m_switcherWidget) m_switcherWidget->refreshNow();
                scheduleProfileSave();
            });
            rowL->addWidget(visCheck);

            auto* nameLbl = new QLabel(QString::fromStdString(item.name), rowW);
            nameLbl->setStyleSheet("color: #E2E8F0; font-size: 11px; background: transparent;");
            nameLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            rowL->addWidget(nameLbl, 1);

            auto* swCheck = new QCheckBox("SW", rowW);
            swCheck->setToolTip("Show this source in the Video Switcher");
            swCheck->setChecked(isSourceVisibleInSwitcher(item.sourceId, item.visible));
            swCheck->setStyleSheet(
                "QCheckBox { color: #94A3B8; font-size: 10px; font-weight: 700; spacing: 3px; background: transparent; }"
                "QCheckBox::indicator { width: 13px; height: 13px; }");
            const QString srcKey = QString::fromStdString(item.sourceId);
            connect(swCheck, &QCheckBox::toggled, this, [this, srcKey](bool checked) {
                m_switcherSourceOverrides.insert(srcKey, checked);
                if (m_switcherWidget) m_switcherWidget->refreshNow();
                scheduleProfileSave();
            });
            rowL->addWidget(swCheck);
            m_sourcesList->setItemWidget(lwItem, rowW);
        }
    }
    m_sourcesList->blockSignals(false);
    refreshInfoOverlayDropdown();
    refreshActiveSourceMixer();
}

void MainWindow::refreshActiveSourceMixer() {
    if (!m_sourceMixerLayout) return;

    auto isAudioCapableMedia = [](const std::shared_ptr<cc::FFmpegMediaSource>& ff) -> bool {
        if (!ff) return false;
        if (ff->hasAudio()) return true;
        if (ff->kind() == cc::SourceKind::NetworkStream || ff->kind() == cc::SourceKind::MobileWebRTC) return true;
        const QString lower = QString::fromStdString(ff->urlOrPath()).toLower();
        static const QStringList kMediaExts = {
            ".mp4", ".mkv", ".mov", ".webm", ".avi", ".ts", ".m4v", ".flv",
            ".mp3", ".wav", ".aac", ".m4a", ".ogg", ".flac", ".wma", ".opus"
        };
        for (const QString& ext : kMediaExts) {
            if (lower.endsWith(ext)) return true;
        }
        return false;
    };

    struct ActiveEntry {
        std::string sourceId;
        QString name;
        bool onAir = false;
    };
    std::vector<ActiveEntry> active;
    QSet<QString> seen;

    auto collectFromScene = [&](const std::optional<cc::Scene>& scene, bool onAir) {
        if (!scene) return;
        for (const auto& item : scene->items) {
            if (!item.visible) continue;
            const QString key = QString::fromStdString(item.sourceId);
            if (seen.contains(key)) continue;
            auto src = m_engine.getSource(item.sourceId);
            auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src);
            if (!isAudioCapableMedia(ff)) continue;
            seen.insert(key);
            QString label = QString::fromStdString(!item.name.empty() ? item.name : ff->name());
            active.push_back({item.sourceId, label, onAir});
        }
    };

    const std::string progId = m_engine.sceneGraph().programSceneId();
    const std::string prevId = m_engine.sceneGraph().previewSceneId();
    collectFromScene(m_engine.sceneGraph().getProgramSceneCopy(), true);
    if (m_studioMode && prevId != progId) {
        collectFromScene(m_engine.sceneGraph().getSceneCopy(prevId), false);
    }

    // Remove rows for sources that are no longer active
    for (auto it = m_sourceMixerRows.begin(); it != m_sourceMixerRows.end();) {
        if (!seen.contains(it.key())) {
            if (it->container) {
                m_sourceMixerLayout->removeWidget(it->container);
                it->container->deleteLater();
            }
            it = m_sourceMixerRows.erase(it);
        } else {
            ++it;
        }
    }

    const QString muteBtnStyle =
        "QPushButton { background: #1E293B; color: #E2E8F0; font-weight: 700; padding: 2px 6px; border-radius: 4px; border: 1px solid #334155; font-size: 10px; }"
        "QPushButton:hover { background: #334155; }"
        "QPushButton:checked { background: #DC2626; color: #FFFFFF; font-weight: 800; border: 1px solid #F87171; }";

    for (const auto& entry : active) {
        const QString key = QString::fromStdString(entry.sourceId);
        const QString labelText = entry.onAir ? entry.name : (entry.name + " (PRV)");
        const QString labelStyle = entry.onAir
            ? "font-size: 10px; color: #F59E0B; font-weight: 700; min-width: 72px; max-width: 115px;"
            : "font-size: 10px; color: #94A3B8; font-weight: 600; min-width: 72px; max-width: 115px;";
        const QString tip = entry.onAir
            ? (entry.name + " — Live on Program")
            : (entry.name + " — In Preview (pre-adjust volume/mute before going live)");

        auto existing = m_sourceMixerRows.find(key);
        if (existing != m_sourceMixerRows.end()) {
            if (existing->displayName != labelText || existing->onAir != entry.onAir) {
                existing->displayName = labelText;
                existing->onAir = entry.onAir;
                if (existing->nameLabel) {
                    const QString elided = existing->nameLabel->fontMetrics().elidedText(labelText, Qt::ElideRight, 112);
                    existing->nameLabel->setText(elided);
                    existing->nameLabel->setStyleSheet(labelStyle);
                    existing->nameLabel->setToolTip(tip);
                }
            }
            continue;
        }

        auto* rowWidget = new QWidget();
        auto* rowL = new QHBoxLayout(rowWidget);
        rowL->setContentsMargins(0, 0, 0, 0);
        rowL->setSpacing(5);

        auto* nameLbl = new QLabel();
        nameLbl->setStyleSheet(labelStyle);
        nameLbl->setText(nameLbl->fontMetrics().elidedText(labelText, Qt::ElideRight, 112));
        nameLbl->setToolTip(tip);

        auto* vu = new QProgressBar();
        vu->setRange(0, 100);
        vu->setTextVisible(false);
        vu->setMaximumHeight(7);
        vu->setMinimumWidth(26);
        vu->setMaximumWidth(65);
        vu->setStyleSheet("QProgressBar { background: #1E293B; border-radius: 3px; } QProgressBar::chunk { background: #F59E0B; border-radius: 3px; }");

        const int initPct = std::clamp(static_cast<int>(std::lround(m_engine.audio().sourceAudioGain(entry.sourceId) * 100.0f)), 0, 200);
        const bool initMuted = m_engine.audio().isSourceAudioMuted(entry.sourceId);

        auto* slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 200);
        slider->setValue(initPct);
        slider->setMinimumWidth(45);
        slider->setToolTip(QString("Volume: %1%").arg(initPct));

        auto* pctLbl = new QLabel(QString("%1%").arg(initPct));
        pctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        pctLbl->setStyleSheet("font-size: 9px; color: #94A3B8; font-weight: 600; min-width: 28px;");

        auto* muteBtn = new QPushButton(initMuted ? "✕ Muted" : "Mute");
        muteBtn->setCheckable(true);
        muteBtn->setChecked(initMuted);
        muteBtn->setMinimumWidth(54);
        muteBtn->setStyleSheet(muteBtnStyle);

        rowL->addWidget(nameLbl);
        rowL->addWidget(vu);
        rowL->addWidget(slider, 1);
        rowL->addWidget(pctLbl);
        rowL->addWidget(muteBtn);

        const std::string srcIdCopy = entry.sourceId;
        connect(slider, &QSlider::valueChanged, this, [this, srcIdCopy, slider, pctLbl](int val) {
            m_engine.audio().setSourceAudioGain(srcIdCopy, static_cast<float>(val) / 100.0f);
            if (slider) slider->setToolTip(QString("Volume: %1%").arg(val));
            if (pctLbl) pctLbl->setText(QString("%1%").arg(val));
            scheduleProfileSave();
        });
        connect(muteBtn, &QPushButton::toggled, this, [this, srcIdCopy, muteBtn](bool muted) {
            m_engine.audio().setSourceAudioMuted(srcIdCopy, muted);
            if (muteBtn) muteBtn->setText(muted ? "✕ Muted" : "Mute");
            scheduleProfileSave();
        });

        m_sourceMixerLayout->addWidget(rowWidget);

        SourceMixerRow row;
        row.sourceId = entry.sourceId;
        row.onAir = entry.onAir;
        row.displayName = labelText;
        row.container = rowWidget;
        row.nameLabel = nameLbl;
        row.vuMeter = vu;
        row.gainSlider = slider;
        row.pctLabel = pctLbl;
        row.muteBtn = muteBtn;
        m_sourceMixerRows.insert(key, row);
    }
}

void MainWindow::refreshHighlightsList() {
    m_highlightsList->clear();
    QSet<QString> listedPaths;

    auto tagSuffix = [this](const QString& clipPath) -> QString {
        const QStringList tags = m_clipPlayerTags.value(clipPath);
        if (tags.isEmpty()) return {};
        return "  [★ " + tags.join(", ") + "]";
    };

    const auto highlights = m_engine.highlights();
    for (auto it = highlights.rbegin(); it != highlights.rend(); ++it) {
        const auto& h = *it;
        const QString ctx = QString::fromStdString(h.scoreContext);
        const bool isFile = ctx.endsWith(".mkv", Qt::CaseInsensitive) || ctx.endsWith(".mp4", Qt::CaseInsensitive);
        auto* item = new QListWidgetItem(QString("T+%1s  %2  (%3)%4")
                                             .arg(h.sessionSeconds)
                                             .arg(QString::fromStdString(h.label))
                                             .arg(QFileInfo(ctx).fileName().isEmpty() ? ctx : QFileInfo(ctx).fileName())
                                             .arg(isFile ? tagSuffix(ctx) : QString()));
        if (isFile) {
            item->setData(Qt::UserRole, ctx);
            listedPaths.insert(ctx);
        }
        m_highlightsList->addItem(item);
    }

    // Also list saved replay_*.mkv clips from disk so double-clicking plays them immediately
    QDir recDir(QString::fromStdString(m_engine.recordingsDirectory()));
    const QFileInfoList files = recDir.entryInfoList(QStringList{"replay_*.mkv", "match_*.mkv"}, QDir::Files, QDir::Time);
    for (const QFileInfo& fi : files) {
        const QString fullPath = fi.absoluteFilePath();
        if (listedPaths.contains(fullPath)) continue;
        auto* item = new QListWidgetItem(QString("▶ %1  (%2 MB)%3")
                                             .arg(fi.fileName())
                                             .arg(static_cast<double>(fi.size()) / (1024.0 * 1024.0), 0, 'f', 1)
                                             .arg(tagSuffix(fullPath)));
        item->setData(Qt::UserRole, fullPath);
        item->setToolTip("Click with a player selected to tag • Double-click to play on-air");
        m_highlightsList->addItem(item);
    }
}

void MainWindow::pushOverlayToGpu() {
    if (!m_usingWebOverlay) {
        m_engine.compositor().updateOverlayFrame(m_overlayRenderer.renderFrame());
    }
}

void MainWindow::pushStingerToGpu() {
    if (m_overlayRenderer.hasActiveStingerLayer()) {
        m_engine.compositor().updateStingerFrame(m_overlayRenderer.renderStingerFrame());
    } else {
        m_engine.compositor().clearStingerFrame();
    }
}

void MainWindow::tickStingerAnimation() {
    bool stillAnimating = false;

    if (m_overlayRenderer.hasAnimatedEvent()) {
        const qint64 elapsed = m_eventAnimClock.elapsed();
        if (elapsed >= m_eventAnimDurationMs) {
            m_overlayRenderer.clearAnimatedEvent();
        } else {
            m_overlayRenderer.setEventProgress(static_cast<float>(elapsed) / static_cast<float>(m_eventAnimDurationMs));
            stillAnimating = true;
        }
    }

    if (m_overlayRenderer.hasSplashStinger()) {
        const qint64 elapsed = m_splashAnimClock.elapsed();
        const float prog = static_cast<float>(elapsed) / static_cast<float>(m_splashAnimDurationMs);
        if (!m_stingerPeakFired && prog >= 0.42f) {
            m_stingerPeakFired = true;
            if (m_stingerPeakAction) {
                auto action = std::move(m_stingerPeakAction);
                m_stingerPeakAction = nullptr;
                action();
            }
        }
        if (elapsed >= m_splashAnimDurationMs) {
            m_overlayRenderer.clearSplashStinger();
        } else {
            m_overlayRenderer.setSplashProgress(prog);
            stillAnimating = true;
        }
    }

    pushStingerToGpu();
    if (!stillAnimating) {
        m_stingerAnimTimer.stop();
    }
}

std::shared_ptr<cc::FFmpegMediaSource> MainWindow::activeTransportMediaSource(bool* outIsReplay) {
    if (outIsReplay) *outIsReplay = false;

    auto isPlayableMedia = [](const std::shared_ptr<cc::IVideoSource>& s) -> std::shared_ptr<cc::FFmpegMediaSource> {
        auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(s);
        if (!ff) return nullptr;
        if (ff->kind() == cc::SourceKind::NetworkStream || ff->kind() == cc::SourceKind::MobileWebRTC) return nullptr;
        // Skip static single-frame images (PNG/JPG/BMP/WEBP) which have duration ~0
        const QString p = QString::fromStdString(ff->urlOrPath()).toLower();
        if (p.endsWith(".png") || p.endsWith(".jpg") || p.endsWith(".jpeg") || p.endsWith(".bmp") || p.endsWith(".webp")) {
            return nullptr;
        }
        return ff;
    };

    // 1. Active on-air Replay (from Play Replay, Auto-Play, Replay Stinger, Highlight double-click, or Compilation)
    if (m_engine.isReplayOnAir()) {
        if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(m_engine.getSource("src_replay_active"))) {
            if (outIsReplay) *outIsReplay = true;
            return ff;
        }
    }

    // 2. Off-air Replay Preview (single-clicked highlight clip)
    if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(m_engine.getSource("src_replay_preview"))) {
        if (ff->isRunning() || ff->durationSeconds() > 0.1) {
            if (outIsReplay) *outIsReplay = true;
            return ff;
        }
    }

    // 3. Currently selected Video/Audio Media Source in the Sources list
    if (m_sourcesList && m_sourcesList->currentItem()) {
        const std::string sceneId = m_engine.sceneGraph().previewSceneId();
        const std::string itemId = m_sourcesList->currentItem()->data(Qt::UserRole).toString().toStdString();
        if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, itemId)) {
            if (auto ff = isPlayableMedia(m_engine.getSource(item->sourceId))) {
                return ff;
            }
        }
    }

    // 4. Any visible Video/Audio Media Source in Program (Live)
    if (auto prog = m_engine.sceneGraph().getProgramSceneCopy()) {
        for (const auto& it : prog->items) {
            if (!it.visible) continue;
            if (auto ff = isPlayableMedia(m_engine.getSource(it.sourceId))) {
                return ff;
            }
        }
    }

    // 5. Any visible Video/Audio Media Source in Preview
    if (auto prev = m_engine.sceneGraph().getSceneCopy(m_engine.sceneGraph().previewSceneId())) {
        for (const auto& it : prev->items) {
            if (!it.visible) continue;
            if (auto ff = isPlayableMedia(m_engine.getSource(it.sourceId))) {
                return ff;
            }
        }
    }

    return nullptr;
}

void MainWindow::playSfxForSplash(SplashType type) {
    if (!m_stingerSfxEnabled) return;
    int sfxId = 0;
    switch (type) {
    case SplashType::ReplayIn:
    case SplashType::ReplayOut:
        sfxId = m_sfxReplay;
        break;
    case SplashType::BackToLive:
        sfxId = m_sfxLive;
        break;
    case SplashType::ReviewDRS:
        sfxId = m_sfxReview;
        break;
    case SplashType::FormatT10:
    case SplashType::FormatT20:
    case SplashType::FormatODI:
    case SplashType::FormatTest:
    case SplashType::ThemeStinger:
        sfxId = m_sfxFormat;
        break;
    default:
        return;
    }
    m_engine.audio().playStingerSfx(static_cast<cc::StingerSfx>(std::clamp(sfxId, 0, 5)));
}

void MainWindow::triggerAnimatedEvent(const QString& eventCode, const QString& title, const QString& subtitle) {
    if (m_themeCombo && m_themeCombo->currentIndex() >= 0) {
        m_overlayRenderer.setTheme(static_cast<OverlayTheme>(m_themeCombo->currentIndex()));
    }
    m_overlayRenderer.startAnimatedEvent(eventCode, title, subtitle);
    m_eventAnimDurationMs = 2600;
    m_eventAnimClock.restart();
    if (m_stingerSfxEnabled) {
        const bool isWicket = eventCode.contains("WICKET", Qt::CaseInsensitive);
        const int sfxId = isWicket ? m_sfxReview : m_sfxEvent;
        m_engine.audio().playStingerSfx(static_cast<cc::StingerSfx>(std::clamp(sfxId, 0, 5)));
    }
    pushStingerToGpu();
    if (!m_stingerAnimTimer.isActive()) {
        m_stingerAnimTimer.start();
    }
}

void MainWindow::playSplashTransition(SplashType type, const QString& title, const QString& subtitle,
                                      std::function<void()> onPeakAction) {
    if (m_themeCombo && m_themeCombo->currentIndex() >= 0) {
        m_overlayRenderer.setTheme(static_cast<OverlayTheme>(m_themeCombo->currentIndex()));
    }
    m_overlayRenderer.startSplashStinger(type, title, subtitle);
    m_splashAnimDurationMs = 1050;
    m_splashAnimClock.restart();
    m_stingerPeakFired = false;
    m_stingerPeakAction = std::move(onPeakAction);
    playSfxForSplash(type);
    pushStingerToGpu();
    if (!m_stingerAnimTimer.isActive()) {
        m_stingerAnimTimer.start();
    }
}

void MainWindow::startReplayWithSplash(const QString& clipPath, float speed, bool isAuto, const QString& customTitle) {
    const QString title = !customTitle.isEmpty()
        ? customTitle
        : (isAuto ? QString("AUTO REPLAY") : QString("INSTANT REPLAY"));
    const QString speedSub = (speed < 0.99f)
        ? QString("SLOW-MO %1x  •  MATCH REPLAY").arg(speed, 0, 'g', 3)
        : QString("MATCH REPLAY  •  CRICKETCORE PRO");
    const QString bugLabel = (speed < 0.99f)
        ? QString("REPLAY %1x").arg(speed, 0, 'g', 3)
        : QString("REPLAY");

    playSplashTransition(SplashType::ReplayIn, title, speedSub, [this, clipPath, speed, bugLabel, isAuto]() {
        std::string msg;
        const bool ok = clipPath.isEmpty()
            ? m_engine.playLastReplayOnAir(speed, msg)
            : m_engine.playReplayFileOnAir(clipPath.toStdString(), speed, msg);
        if (ok) {
            refreshScenesList();
            m_overlayRenderer.setReplayBug(true, bugLabel);
            if (m_playReplayBtn) m_playReplayBtn->setText("Stop Replay");
            statusBar()->showMessage(QString::fromStdString(msg), 5000);
        } else {
            // No saved replay clip yet: if manual Replay transition in Studio Mode, transition Preview -> Program cleanly
            if (!isAuto && m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                refreshScenesList();
                refreshSourcesList();
                scheduleProfileSave();
            }
            statusBar()->showMessage(QString::fromStdString(msg), 4000);
        }
    });
}

void MainWindow::stopReplayWithSplash() {
    playSplashTransition(SplashType::BackToLive, "BACK TO LIVE", "LIVE MATCH COVERAGE", [this]() {
        m_engine.stopReplayOnAir();
        m_overlayRenderer.clearEventBanner();
        m_overlayRenderer.setReplayBug(false);
        pushOverlayToGpu();
        if (m_playReplayBtn) m_playReplayBtn->setText("Play Replay");
        refreshScenesList();
        refreshSourcesList();
        statusBar()->showMessage("Returned to live Program scene.", 3000);
    });
}

void MainWindow::triggerBroadcastEvent(const QString& label, const QString& accentHex) {
    QString code = label.trimmed().toUpper();
    if (code.contains("SIX")) code = "SIX";
    else if (code.contains("FOUR")) code = "FOUR";
    else if (code.contains("WICKET")) code = "WICKET";

    const QString themeSub = m_themeCombo
        ? (m_themeCombo->currentText().toUpper() + "  •  LIVE MATCH")
        : QString("CRICKETCORE LIVE");
    triggerAnimatedEvent(code, label, (code == "SIX" || code == "FOUR" || code == "WICKET") ? QString() : themeSub);

    m_overlayRenderer.triggerEventBanner(label, accentHex);
    pushOverlayToGpu();
    m_engine.addHighlightBookmark(label.toStdString(), "Auto-triggered overlay event");
    refreshHighlightsList();
    m_bannerClearTimer.start(3500);
}

void MainWindow::triggerBroadcastView(const QString& viewName, const QString& displayLabel) {
    const QString label = displayLabel.isEmpty() ? viewName : displayLabel;
    if (m_activeOverlayLabel) {
        m_activeOverlayLabel->setText("Overlay: " + label);
    }

    m_overlayRenderer.setScoreBarVisible(viewName != "Hidden");
    if (viewName == "Lower Third" || viewName == "Hidden") {
        m_overlayRenderer.clearLowerThird();
    } else {
        m_overlayRenderer.setLowerThird(label.toUpper(), "CricketCore Broadcast Overlay");
    }
    pushOverlayToGpu();

    if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
        QJsonObject patch;
        patch["currentView"] = viewName;
        patch["activeGraphic"] = QJsonValue::Null;
        m_pb.patchMatchBroadcast(m_activeMatchId, patch);
        statusBar()->showMessage("Live Overlay → " + label, 3000);
    } else if (m_activeMatchId.isEmpty()) {
        statusBar()->showMessage("Overlay preview set to " + label + " (Sync a match to push live)", 3500);
    } else {
        statusBar()->showMessage("Sign in to push \"" + label + "\" to the live web overlay", 3500);
    }
}

void MainWindow::triggerBroadcastGraphic(const QString& graphicType, const QString& displayLabel) {
    if (m_activeOverlayLabel) {
        m_activeOverlayLabel->setText("Overlay: " + displayLabel);
    }
    if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
        QJsonObject patch;
        if (graphicType.isEmpty()) {
            patch["activeGraphic"] = QJsonValue::Null;
        } else {
            QJsonObject graphic;
            graphic["type"] = graphicType;
            if (graphicType == "versus" || graphicType == "player_intro") {
                graphic["style"] = "cutout";
            }
            patch["activeGraphic"] = graphic;
            patch["activeEvent"] = QJsonValue::Null;
        }
        m_pb.patchMatchBroadcast(m_activeMatchId, patch);
        statusBar()->showMessage("Broadcast Graphic → " + displayLabel, 3000);
    } else {
        statusBar()->showMessage("Sync a match & sign in to trigger " + displayLabel, 3500);
    }
}

void MainWindow::triggerMatchEvent(const QString& eventCode, const QString& bannerLabel, const QString& accentHex) {
    triggerBroadcastEvent(bannerLabel, accentHex);
    if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
        QJsonObject patch;
        patch["activeEvent"] = eventCode;
        patch["activeEventUntil"] = static_cast<double>(QDateTime::currentMSecsSinceEpoch() + 3000);
        m_pb.patchMatchBroadcast(m_activeMatchId, patch);
    }
    if (m_autoReplayCheck && m_autoReplayCheck->isChecked()) {
        std::string replayMsg;
        const QString ctx = buildReplayContextLabel(eventCode);
        if (m_engine.triggerInstantReplay(replayMsg, ctx.toStdString())) {
            refreshScenesList();
            refreshSourcesList();
            refreshHighlightsList();
            statusBar()->showMessage(QString::fromStdString(replayMsg), 4000);
            if (m_autoPlayReplayCheck && m_autoPlayReplayCheck->isChecked()) {
                m_autoPlayReplayTimer.start(2500);
            }
        }
    }
}

QString MainWindow::buildReplayContextLabel(const QString& eventTag) const {
    QString prefix = eventTag.trimmed().isEmpty() ? QString("Replay") : (eventTag.trimmed().toUpper() + "!");
    QStringList parts;
    parts << prefix;
    if (!m_liveStrikerName.isEmpty() && !m_liveBowlerName.isEmpty()) {
        parts << (m_liveStrikerName + " vs " + m_liveBowlerName);
    } else if (!m_liveStrikerName.isEmpty()) {
        parts << m_liveStrikerName;
    } else if (!m_liveBowlerName.isEmpty()) {
        parts << ("b " + m_liveBowlerName);
    }
    if (!m_liveTeamA.isEmpty() && !m_liveScoreText.isEmpty()) {
        parts << (m_liveTeamA + " " + m_liveScoreText);
    } else if (!m_liveScoreText.isEmpty()) {
        parts << m_liveScoreText;
    }
    return parts.join(" · ");
}

void MainWindow::setAutomationMode(const QString& mode, bool pushToServer) {
    const QString next = (mode == "auto" || mode == "auto_cards") ? mode : QString("manual");
    m_automationMode = next;
    if (m_autoModeBtn) {
        m_autoModeBtn->blockSignals(true);
        m_autoModeBtn->setChecked(next == "auto");
        m_autoModeBtn->blockSignals(false);
    }
    if (m_autoCardsModeBtn) {
        m_autoCardsModeBtn->blockSignals(true);
        m_autoCardsModeBtn->setChecked(next == "auto_cards");
        m_autoCardsModeBtn->blockSignals(false);
    }
    if (pushToServer) {
        scheduleProfileSave();
        if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
            QJsonObject patch;
            patch["automationMode"] = next;
            if (next != "manual") patch["automationPaused"] = false;
            m_pb.patchMatchBroadcast(m_activeMatchId, patch);
        }
        const QString desc = (next == "auto") ? "Auto Graphics ON"
                           : (next == "auto_cards") ? "Auto + 10s Cards ON"
                                                    : "Manual Graphics";
        statusBar()->showMessage("Overlay Automation → " + desc, 3000);
    }
}

void MainWindow::addBrowserSourceToPreview(const QString& label, const QString& rawUrl) {
    QString url = rawUrl.trimmed();
    if (!url.isEmpty() && !url.startsWith("http://", Qt::CaseInsensitive) &&
        !url.startsWith("https://", Qt::CaseInsensitive) &&
        !url.startsWith("file://", Qt::CaseInsensitive)) {
        url = "https://" + url;
    }
    const std::string srcId = "web_" + std::to_string(m_cameraCounter++);
    auto webSrc = std::make_shared<WebBrowserVideoSource>(
        srcId, label.toStdString(), url.toStdString(),
        m_pb.rawAuthJson().toStdString(), this, 1280, 720, m_browserCaptureFps);
    webSrc->start();
    m_engine.registerSource(webSrc);

    cc::SceneItem item;
    item.sourceId = srcId;
    item.name = label.toStdString();
    item.x = 0.0f;
    item.y = 0.0f;
    item.width = 1.0f;
    item.height = 1.0f;
    m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
    refreshSourcesList();
    if (m_sourcesList && m_sourcesList->count() > 0) {
        m_sourcesList->setCurrentRow(m_sourcesList->count() - 1);
    }
    scheduleProfileSave();
    statusBar()->showMessage("Loading Browser Source -> " + url + "  (Click Interact to click/sign in)", 5000);
}

void MainWindow::openAddPhoneCameraDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("Phone Camera (Wi-Fi / USB) — CricketCore Cam");
    dlg.setMinimumSize(540, 380);
    auto* root = new QVBoxLayout(&dlg);

    const auto ips = cc::PhoneCameraServer::localLanIpv4Addresses();
    QString ipList = ips.empty() ? QString("127.0.0.1") : QString();
    for (size_t i = 0; i < ips.size(); ++i) {
        if (i > 0) ipList += "  |  ";
        ipList += QString::fromStdString(ips[i]);
    }

    auto* infoLbl = new QLabel(
        QString("<b>Studio LAN IP(s):</b> <code>%1</code><br>"
                "<span style='color:#94A3B8'>Stream uses <b>TCP Port</b> below (Discovery = Port+1). Edit IP or Port and click <b>Apply</b> if needed.</span>")
            .arg(ipList));
    infoLbl->setWordWrap(true);
    infoLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(infoLbl);

    // Editable Bind IP & Port row
    auto* netRow = new QHBoxLayout();
    netRow->setSpacing(6);
    auto* ipCombo = new QComboBox();
    ipCombo->setEditable(true);
    for (const auto& ip : ips) {
        ipCombo->addItem(QString::fromStdString(ip));
    }
    ipCombo->addItem("0.0.0.0");
    const QString curBindIp = QString::fromStdString(m_engine.phoneCameras().bindIp());
    const QString autoStudioIp = (!curBindIp.isEmpty() && curBindIp != "0.0.0.0")
        ? curBindIp
        : (ips.empty() ? QString("127.0.0.1") : QString::fromStdString(ips.front()));
    ipCombo->setCurrentText(autoStudioIp);
    ipCombo->setToolTip("Studio LAN IP (auto-filled; edit if needed, or choose 0.0.0.0 to listen on all adapters)");

    auto* portSpin = new QSpinBox();
    portSpin->setRange(1024, 65535);
    portSpin->setValue(m_engine.phoneCameras().streamPort());
    portSpin->setToolTip("TCP stream port (must match the Port box in CricketCore Cam on your phone)");

    auto* applyNetBtn = new QPushButton("Apply IP / Port");
    applyNetBtn->setStyleSheet("QPushButton { background: #D97706; color: white; font-weight: 700; padding: 4px 10px; border-radius: 4px; }");

    netRow->addWidget(new QLabel("Bind IP:"));
    netRow->addWidget(ipCombo, 1);
    netRow->addWidget(new QLabel("Port:"));
    netRow->addWidget(portSpin);
    netRow->addWidget(applyNetBtn);
    root->addLayout(netRow);

    auto* phoneList = new QListWidget();
    phoneList->setMinimumHeight(160);
    root->addWidget(phoneList, 1);

    auto* statusLbl = new QLabel("Scanning for connected phones...");
    statusLbl->setStyleSheet("color: #38BDF8; font-size: 11px;");
    root->addWidget(statusLbl);

    connect(applyNetBtn, &QPushButton::clicked, &dlg, [this, ipCombo, portSpin, statusLbl]() {
        const QString ip = ipCombo->currentText().trimmed().isEmpty() ? QString("0.0.0.0") : ipCombo->currentText().trimmed();
        const uint16_t port = static_cast<uint16_t>(portSpin->value());
        const uint16_t discPort = static_cast<uint16_t>(port < 65535 ? port + 1 : port - 1);
        const bool ok = m_engine.phoneCameras().start(port, discPort, ip.toStdString());
        if (ok) {
            statusLbl->setText(QString("Receiver listening on %1:%2 (Discovery UDP %3) — tap GO LIVE on phone.")
                                   .arg(ip).arg(port).arg(discPort));
        } else {
            statusLbl->setText(QString("Failed to bind %1:%2 — try another port or check if another app uses it.").arg(ip).arg(port));
        }
    });

    std::vector<cc::PhoneCameraInfo> currentPhones;
    auto refreshPhones = [&]() {
        const int prevRow = phoneList->currentRow();
        currentPhones = m_engine.phoneCameras().listPhones();
        phoneList->clear();
        for (const auto& p : currentPhones) {
            const QString batt = (p.batteryPct >= 0) ? QString("  •  Batt %1%").arg(p.batteryPct) : QString();
            const QString state = p.connected ? "LIVE" : "OFFLINE";
            const QString label = QString("[%1]  %2  (%3×%4 @ %5 fps, %6 kbps%7)  —  %8")
                                      .arg(state)
                                      .arg(QString::fromStdString(p.displayName))
                                      .arg(p.width)
                                      .arg(p.height)
                                      .arg(p.measuredFps, 0, 'f', 1)
                                      .arg(p.bitrateKbps, 0, 'f', 0)
                                      .arg(batt)
                                      .arg(QString::fromStdString(p.remoteIp));
            auto* item = new QListWidgetItem(label);
            item->setData(Qt::UserRole, QString::fromStdString(p.sourceId));
            phoneList->addItem(item);
        }
        if (currentPhones.empty()) {
            auto* emptyItem = new QListWidgetItem("Waiting for CricketCore Cam phone to connect...");
            emptyItem->setFlags(Qt::NoItemFlags);
            phoneList->addItem(emptyItem);
            statusLbl->setText("No phones connected yet — launch CricketCore Cam on your phone.");
        } else {
            if (prevRow >= 0 && prevRow < static_cast<int>(currentPhones.size())) {
                phoneList->setCurrentRow(prevRow);
            } else {
                phoneList->setCurrentRow(0);
            }
            statusLbl->setText(QString("%1 phone camera(s) ready — select one and click Add to Preview.").arg(currentPhones.size()));
        }
    };

    refreshPhones();
    QTimer poll(&dlg);
    poll.setInterval(500);
    connect(&poll, &QTimer::timeout, &dlg, refreshPhones);
    poll.start();

    auto* btnRow = new QHBoxLayout();
    auto* usbBtn = new QPushButton("Enable USB Tether (ADB)");
    usbBtn->setToolTip("Runs 'adb reverse tcp:9400 tcp:9400' so a USB-connected Android phone streams at ~25-40ms with zero Wi-Fi lag");
    auto* addBtn = new QPushButton("Add to Preview");
    addBtn->setStyleSheet("QPushButton { background: #10B981; color: #022C22; font-weight: 800; padding: 6px 14px; border-radius: 4px; }");
    auto* closeBtn = new QPushButton("Close");
    btnRow->addWidget(usbBtn);
    btnRow->addStretch();
    btnRow->addWidget(closeBtn);
    btnRow->addWidget(addBtn);
    root->addLayout(btnRow);

    connect(usbBtn, &QPushButton::clicked, &dlg, [&]() {
        const QStringList candidates = {
            "E:/Development Project/CricketCoreRebuild/tools/android-sdk/platform-tools/adb.exe",
            "adb"
        };
        QString adbExe = "adb";
        for (const auto& c : candidates) {
            if (QFileInfo::exists(c)) { adbExe = c; break; }
        }
        QProcess proc;
        const QString portSpec = QString("tcp:%1").arg(m_engine.phoneCameras().streamPort());
        proc.start(adbExe, {"reverse", portSpec, portSpec});
        if (!proc.waitForFinished(4000)) {
            statusLbl->setText("ADB timed out — check USB Debugging on your phone.");
            return;
        }
        if (proc.exitCode() == 0) {
            statusLbl->setText("USB Tether enabled! Tap 'USB (127.0.0.1)' in CricketCore Cam on your phone.");
        } else {
            const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
            statusLbl->setText("ADB error: " + (err.isEmpty() ? QString("No Android USB device found (enable USB Debugging).") : err));
        }
    });

    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(addBtn, &QPushButton::clicked, &dlg, [&]() {
        auto* cur = phoneList->currentItem();
        if (!cur) return;
        const QString sid = cur->data(Qt::UserRole).toString();
        if (sid.isEmpty()) return;
        QString disp = "Phone Cam";
        for (const auto& p : currentPhones) {
            if (QString::fromStdString(p.sourceId) == sid) {
                disp = QString::fromStdString(p.displayName);
                break;
            }
        }
        auto src = m_engine.phoneCameras().getOrCreateSource(sid.toStdString(), disp.toStdString());
        src->start();
        m_engine.registerSource(src);

        cc::SceneItem item;
        item.sourceId = src->id();
        item.name = "Phone: " + disp.toStdString();
        item.x = 0.0f;
        item.y = 0.0f;
        item.width = 1.0f;
        item.height = 1.0f;
        m_engine.sceneGraph().addItemToScene(m_engine.sceneGraph().previewSceneId(), item);
        refreshSourcesList();
        scheduleProfileSave();
        statusBar()->showMessage("Added Phone Camera -> " + disp, 4000);
        dlg.accept();
    });

    dlg.exec();
}

void MainWindow::interactWithSelectedSource() {
    auto* cur = m_sourcesList ? m_sourcesList->currentItem() : nullptr;
    if (!cur) {
        QMessageBox::information(this, "Interact", "Select a Browser Source in the Sources list first.");
        return;
    }
    const std::string sceneId = m_engine.sceneGraph().previewSceneId();
    const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
    auto itemOpt = m_engine.sceneGraph().getItemCopy(sceneId, itemId);
    if (!itemOpt) return;
    auto webSrc = std::dynamic_pointer_cast<WebBrowserVideoSource>(m_engine.getSource(itemOpt->sourceId));
    if (!webSrc) {
        QMessageBox::information(this, "Interact", "Interact is available for Browser Sources.");
        return;
    }
    webSrc->openInteractWindow(this);
    scheduleProfileSave();
}

void MainWindow::scheduleProfileSave() {
    if (m_loadingProfile || m_activeAccountKey.isEmpty()) return;
    m_profileSaveTimer.start();
}

QString MainWindow::activeProfileName() const {
    for (const auto& e : m_profileIndex.profiles) {
        if (e.id == m_profileIndex.activeProfileId) return e.name;
    }
    return "Default";
}

void MainWindow::switchAccountContext(const QString& accountKey) {
    m_activeAccountKey = accountKey.isEmpty() ? "guest" : accountKey;
    m_profileIndex = StudioConfigStore::loadIndex(m_activeAccountKey);
    loadStudioProfile();
    refreshScenesList();
    refreshSourcesList();
    refreshProfilesMenu();
    pushOverlayToGpu();
}

void MainWindow::switchProfile(const QString& profileId) {
    if (profileId.isEmpty() || profileId == m_profileIndex.activeProfileId) return;
    m_profileSaveTimer.stop();
    saveStudioProfile();

    m_profileIndex.activeProfileId = profileId;
    StudioConfigStore::saveIndex(m_activeAccountKey, m_profileIndex);

    loadStudioProfile();
    refreshScenesList();
    refreshSourcesList();
    refreshProfilesMenu();
    pushOverlayToGpu();
    statusBar()->showMessage("Switched profile → " + activeProfileName(), 4000);
}

void MainWindow::createNewProfile(bool duplicateCurrent) {
    bool ok = false;
    const QString title = duplicateCurrent ? "Save Current Setup As New Profile" : "New Blank Studio Profile";
    const QString prompt = duplicateCurrent
        ? "Profile / Tournament name (copies current scenes, sources, and settings):"
        : "Profile / Tournament name (starts with default scenes):";
    const QString name = QInputDialog::getText(
        this, title, prompt, QLineEdit::Normal, "Tournament 2026", &ok);
    const QString trimmed = name.trimmed();
    if (!ok || trimmed.isEmpty()) return;

    m_profileSaveTimer.stop();
    saveStudioProfile();

    const QString newId = StudioConfigStore::makeProfileId(trimmed, m_profileIndex.profiles);
    m_profileIndex.profiles.push_back(ProfileEntry{newId, trimmed});
    m_profileIndex.activeProfileId = newId;
    StudioConfigStore::saveIndex(m_activeAccountKey, m_profileIndex);

    if (duplicateCurrent) {
        // Save current state directly into the newly active profile
        saveStudioProfile();
        refreshProfilesMenu();
        statusBar()->showMessage("Saved new profile → " + trimmed, 4000);
    } else {
        // Load blank profile (resets to default scenes/sources & clean destinations) and persist it
        loadStudioProfile();
        saveStudioProfile();
        refreshScenesList();
        refreshSourcesList();
        refreshProfilesMenu();
        pushOverlayToGpu();
        statusBar()->showMessage("Created new profile → " + trimmed, 4000);
    }
}

void MainWindow::renameCurrentProfile() {
    const QString curName = activeProfileName();
    bool ok = false;
    const QString nextName = QInputDialog::getText(
        this, "Rename Profile", "New profile / tournament name:", QLineEdit::Normal, curName, &ok);
    const QString trimmed = nextName.trimmed();
    if (!ok || trimmed.isEmpty() || trimmed == curName) return;

    for (auto& e : m_profileIndex.profiles) {
        if (e.id == m_profileIndex.activeProfileId) {
            e.name = trimmed;
            break;
        }
    }
    StudioConfigStore::saveIndex(m_activeAccountKey, m_profileIndex);
    refreshProfilesMenu();
    statusBar()->showMessage("Renamed profile → " + trimmed, 3000);
}

void MainWindow::deleteCurrentProfile() {
    if (m_profileIndex.profiles.size() <= 1) {
        QMessageBox::information(this, "Delete Profile", "At least one profile must remain for this account.");
        return;
    }
    const QString curId = m_profileIndex.activeProfileId;
    const QString curName = activeProfileName();
    const auto res = QMessageBox::question(
        this, "Delete Profile",
        "Delete profile \"" + curName + "\" and all its saved scenes, sources, and RTMP targets?");
    if (res != QMessageBox::Yes) return;

    m_profileSaveTimer.stop();
    StudioConfigStore::removeProfile(m_activeAccountKey, curId);

    auto& list = m_profileIndex.profiles;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const ProfileEntry& e) { return e.id == curId; }),
               list.end());
    m_profileIndex.activeProfileId = list.front().id;
    StudioConfigStore::saveIndex(m_activeAccountKey, m_profileIndex);

    loadStudioProfile();
    refreshScenesList();
    refreshSourcesList();
    refreshProfilesMenu();
    pushOverlayToGpu();
    statusBar()->showMessage("Deleted profile \"" + curName + "\" — switched to " + activeProfileName(), 4000);
}

void MainWindow::exportCurrentProfile() {
    m_profileSaveTimer.stop();
    saveStudioProfile();
    const QString curId = m_profileIndex.activeProfileId.isEmpty() ? "default" : m_profileIndex.activeProfileId;
    const StudioProfile p = StudioConfigStore::load(m_activeAccountKey, curId);

    QString safeName = activeProfileName();
    safeName.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
    const QString file = QFileDialog::getSaveFileName(
        this, "Export Studio Profile Backup",
        QString::fromStdString(m_engine.recordingsDirectory()) + "/" + safeName + ".ccprofile.json",
        "CricketCore Profile (*.ccprofile.json);;JSON Files (*.json)");
    if (file.isEmpty()) return;

    if (StudioConfigStore::exportPortableJson(p, file)) {
        statusBar()->showMessage("Exported profile backup (stream keys excluded) -> " + file, 5000);
    } else {
        QMessageBox::warning(this, "Export Failed", "Could not write profile backup file.");
    }
}

void MainWindow::importProfileFromFile() {
    const QString file = QFileDialog::getOpenFileName(
        this, "Import Studio Profile Backup", QString(),
        "CricketCore Profile (*.ccprofile.json *.json);;All Files (*.*)");
    if (file.isEmpty()) return;

    StudioProfile imported;
    if (!StudioConfigStore::importPortableJson(file, imported)) {
        QMessageBox::warning(this, "Import Failed", "Selected file is not a valid CricketCore profile backup.");
        return;
    }

    bool ok = false;
    const QString defaultName = QFileInfo(file).completeBaseName().replace(".ccprofile", "");
    const QString name = QInputDialog::getText(
        this, "Import Profile Name", "Save imported profile as:", QLineEdit::Normal,
        defaultName.isEmpty() ? "Imported Profile" : defaultName, &ok);
    const QString trimmed = name.trimmed();
    if (!ok || trimmed.isEmpty()) return;

    m_profileSaveTimer.stop();
    saveStudioProfile();

    const QString newId = StudioConfigStore::makeProfileId(trimmed, m_profileIndex.profiles);
    m_profileIndex.profiles.push_back(ProfileEntry{newId, trimmed});
    m_profileIndex.activeProfileId = newId;
    StudioConfigStore::saveIndex(m_activeAccountKey, m_profileIndex);
    StudioConfigStore::save(m_activeAccountKey, newId, imported);

    loadStudioProfile();
    refreshScenesList();
    refreshSourcesList();
    refreshProfilesMenu();
    pushOverlayToGpu();
    statusBar()->showMessage("Imported & switched to profile → " + trimmed, 5000);
}

void MainWindow::refreshProfilesMenu() {
    if (!m_profilesMenu) return;

    m_profilesMenu->clear();

    const QString acctLabel = m_pb.isAuthenticated()
        ? ("Account: " + (m_pb.userEmail().isEmpty() ? m_pb.userName() : m_pb.userEmail()))
        : "Account: Guest (Local)";
    auto* acctAct = m_profilesMenu->addAction(acctLabel);
    acctAct->setEnabled(false);
    m_profilesMenu->addSeparator();

    for (const auto& entry : m_profileIndex.profiles) {
        auto* act = m_profilesMenu->addAction(entry.name);
        act->setCheckable(true);
        act->setChecked(entry.id == m_profileIndex.activeProfileId);
        const QString targetId = entry.id;
        connect(act, &QAction::triggered, this, [this, targetId]() {
            switchProfile(targetId);
        });
    }

    m_profilesMenu->addSeparator();

    auto* newBlankAct = m_profilesMenu->addAction("+ New Profile (Blank)...");
    connect(newBlankAct, &QAction::triggered, this, [this]() { createNewProfile(false); });

    auto* dupAct = m_profilesMenu->addAction("Save Current As New Profile...");
    connect(dupAct, &QAction::triggered, this, [this]() { createNewProfile(true); });

    m_profilesMenu->addSeparator();

    auto* renameAct = m_profilesMenu->addAction("Rename Current Profile...");
    connect(renameAct, &QAction::triggered, this, [this]() { renameCurrentProfile(); });

    auto* delAct = m_profilesMenu->addAction("Delete Current Profile...");
    delAct->setEnabled(m_profileIndex.profiles.size() > 1);
    connect(delAct, &QAction::triggered, this, [this]() { deleteCurrentProfile(); });

    m_profilesMenu->addSeparator();
    auto* exportAct = m_profilesMenu->addAction("Export Current Profile Backup...");
    connect(exportAct, &QAction::triggered, this, [this]() { exportCurrentProfile(); });
    auto* importAct = m_profilesMenu->addAction("Import Profile Backup...");
    connect(importAct, &QAction::triggered, this, [this]() { importProfileFromFile(); });
}

void MainWindow::loadStudioProfile() {
    m_loadingProfile = true;
    const QString acctKey = m_activeAccountKey.isEmpty() ? "guest" : m_activeAccountKey;
    const QString profId = m_profileIndex.activeProfileId.isEmpty() ? "default" : m_profileIndex.activeProfileId;
    const StudioProfile p = StudioConfigStore::load(acctKey, profId);
    m_hotkeys = p.hotkeys;
    m_outputProfileIndex = p.outputProfileIndex;
    const bool outChanged = (p.outputWidth != m_outputWidth || p.outputHeight != m_outputHeight ||
                             p.outputFps != m_outputFps || p.videoBitrateKbps != m_videoBitrateKbps);
    m_outputWidth = p.outputWidth;
    m_outputHeight = p.outputHeight;
    m_outputFps = p.outputFps;
    m_browserCaptureFps = std::clamp(p.browserCaptureFps, 15, 60);
    m_videoBitrateKbps = p.videoBitrateKbps;
    m_replayDurationSec = p.replayDurationSeconds;
    m_streamDelayEnabled = p.streamDelayEnabled;
    m_streamDelaySec = std::clamp(p.streamDelaySeconds, 1, 60);
    m_cameraCounter = std::max(1, p.sourceCounter);
    m_switcherSourceOverrides = p.switcherSourceOverrides;

    if (!p.destinations.empty()) {
        m_engine.setDestinations(p.destinations);
    } else {
        cc::StreamDestination yt;
        yt.id = "dest_youtube";
        yt.name = "YouTube Live (Primary)";
        yt.rtmpUrl = "rtmps://a.rtmps.youtube.com/live2";
        yt.enabled = true;
        m_engine.setDestinations({yt});
    }
    if (m_themeCombo) {
        m_themeCombo->blockSignals(true);
        m_themeCombo->setCurrentIndex(static_cast<int>(p.overlayTheme));
        m_themeCombo->blockSignals(false);
    }
    m_overlayRenderer.setTheme(p.overlayTheme);

    if (m_gainSlider) m_gainSlider->setValue(p.audioGainPercent);
    if (m_muteBtn) {
        m_muteBtn->setChecked(p.audioMuted);
        m_muteBtn->setText(p.audioMuted ? "✕ Muted" : "Mute");
    }
    if (m_monitorBtn) {
        m_monitorBtn->setChecked(p.audioMonitorEnabled);
        m_monitorBtn->setText(p.audioMonitorEnabled ? "🎧 ON" : "🎧 Mon");
    }
    m_engine.audio().setMonitorEnabled(p.audioMonitorEnabled);
    if (!p.audioMonitorDeviceId.isEmpty()) {
        m_engine.audio().setMonitorDeviceId(p.audioMonitorDeviceId.toStdString());
    }
    if (m_delaySpin) m_delaySpin->setValue(p.audioDelayMs);
    if (m_hpfCheck) m_hpfCheck->setChecked(p.audioWindHpf);
    if (m_gateCheck) m_gateCheck->setChecked(p.audioNoiseGate);
    if (m_limiterCheck) m_limiterCheck->setChecked(p.audioLimiter);
    m_engine.audio().setDesktopAudioEnabled(p.desktopAudioEnabled);
    if (m_deskGainSlider) m_deskGainSlider->setValue(p.desktopAudioGainPercent);
    if (m_deskMuteBtn) {
        m_deskMuteBtn->setChecked(p.desktopAudioMuted);
        m_deskMuteBtn->setText(p.desktopAudioMuted ? "✕ Muted" : "Mute");
    }
    m_engine.audio().setDesktopAudioGain(static_cast<float>(p.desktopAudioGainPercent) / 100.0f);
    m_engine.audio().setDesktopAudioMuted(p.desktopAudioMuted);
    applyAppTheme(p.lightMode);
    setStudioMode(p.studioMode, false);
    if (m_micDeviceCombo && !p.audioDeviceId.isEmpty()) {
        for (int i = 0; i < m_micDeviceCombo->count(); ++i) {
            if (m_micDeviceCombo->itemData(i).toString() == p.audioDeviceId) {
                m_micDeviceCombo->blockSignals(true);
                m_micDeviceCombo->setCurrentIndex(i);
                m_micDeviceCombo->blockSignals(false);
                m_engine.audio().setPrimaryInputDevice(p.audioDeviceId.toStdString(),
                                                       m_micDeviceCombo->itemText(i).toStdString());
                break;
            }
        }
    }

    if (!p.recordingsDirectory.trimmed().isEmpty()) {
        m_engine.setRecordingsDirectory(p.recordingsDirectory.trimmed().toStdString());
    }
    if (outChanged) {
        applyOutputSettings(m_outputWidth, m_outputHeight, m_outputFps, m_videoBitrateKbps);
    }
    m_engine.setReplayBufferEnabled(true, m_replayDurationSec);
    m_engine.setStreamDelay(m_streamDelayEnabled, m_streamDelaySec);
    if (m_replayBtn) {
        m_replayBtn->setText(QString("Save %1s").arg(m_replayDurationSec));
    }
    rebuildShortcuts();

    // Restore persistent scenes & sources if present in saved profile
    if (!p.scenes.empty()) {
        bool hasCamera = false;
        for (const auto& s : p.sources) {
            if (s.type == "camera") {
                hasCamera = true;
                break;
            }
        }
        const auto detectedCams = hasCamera
            ? cc::MediaFoundationCameraSource::enumerateCameras()
            : std::vector<cc::CameraDeviceInfo>{};

        m_engine.clearSources();

        auto bumpCounter = [this](const std::string& id) {
            const auto pos = id.rfind('_');
            if (pos == std::string::npos || pos + 1 >= id.size()) return;
            try {
                const int num = std::stoi(id.substr(pos + 1));
                if (num >= m_cameraCounter) m_cameraCounter = num + 1;
            } catch (...) {
            }
        };

        std::unordered_set<std::string> restoredSourceIds;
        for (const auto& s : p.sources) {
            if (s.id.empty() || s.id == "src_replay_active") continue;
            bumpCounter(s.id);

            std::shared_ptr<cc::IVideoSource> src;
            if (s.type == "color_bars") {
                src = std::make_shared<cc::ColorBarSource>(
                    s.id, s.name,
                    s.width > 0 ? s.width : 1280,
                    s.height > 0 ? s.height : 720);
            } else if (s.type == "solid_color") {
                src = std::make_shared<cc::SolidColorSource>(s.id, s.name, s.r, s.g, s.b, s.a);
            } else if (s.type == "camera") {
                std::string symLink = s.uri.toStdString();
                bool exactFound = false;
                for (const auto& c : detectedCams) {
                    if (c.id == symLink) {
                        exactFound = true;
                        break;
                    }
                }
                if (!exactFound) {
                    for (const auto& c : detectedCams) {
                        if (c.friendlyName == s.name) {
                            symLink = c.id;
                            break;
                        }
                    }
                }
                src = std::make_shared<cc::MediaFoundationCameraSource>(
                    s.id, s.name, symLink, s.width, s.height, s.fps > 0 ? s.fps : 30);
            } else if (s.type == "screen") {
                src = std::make_shared<cc::ScreenCaptureSource>(
                    s.id, s.name, s.fps > 0 ? static_cast<int>(s.fps) : 30);
            } else if (s.type == "media") {
                src = std::make_shared<cc::FFmpegMediaSource>(
                    s.id, s.name, s.uri.toStdString(), cc::SourceKind::ImageFile, s.loop, s.playbackSpeed);
                m_engine.audio().setSourceAudioGain(s.id, static_cast<float>(s.audioGainPercent) / 100.0f);
                m_engine.audio().setSourceAudioMuted(s.id, s.audioMuted);
            } else if (s.type == "network") {
                src = std::make_shared<cc::FFmpegMediaSource>(
                    s.id, s.name, s.uri.toStdString(), cc::SourceKind::NetworkStream, s.loop, s.playbackSpeed);
                m_engine.audio().setSourceAudioGain(s.id, static_cast<float>(s.audioGainPercent) / 100.0f);
                m_engine.audio().setSourceAudioMuted(s.id, s.audioMuted);
            } else if (s.type == "slideshow") {
                src = std::make_shared<ImageSlideshowSource>(
                    s.id, s.name, s.slidePaths, s.slideIntervalSec, s.loop, s.randomOrder);
            } else if (s.type == "browser") {
                src = std::make_shared<WebBrowserVideoSource>(
                    s.id, s.name, s.uri.toStdString(), m_pb.rawAuthJson().toStdString(), this,
                    s.width > 0 ? static_cast<int>(s.width) : 1280,
                    s.height > 0 ? static_cast<int>(s.height) : 720,
                    m_browserCaptureFps);
            } else if (s.type == "phone") {
                src = m_engine.phoneCameras().getOrCreateSource(s.id, s.name);
            } else if (s.type == "slate") {
                src = std::make_shared<BroadcastSlateSource>(
                    s.id, s.name, s.uri.toStdString(),
                    s.width > 0 ? s.width : 1280,
                    s.height > 0 ? s.height : 720);
            } else if (s.type == "match_graphic") {
                src = std::make_shared<MatchGraphicSource>(
                    s.id, s.name, s.uri.toStdString(),
                    s.width > 0 ? s.width : 1280,
                    s.height > 0 ? s.height : 720);
            }

            if (src) {
                src->start();
                m_engine.registerSource(src);
                restoredSourceIds.insert(s.id);
            }
        }

        std::vector<cc::Scene> restoredScenes;
        restoredScenes.reserve(p.scenes.size());
        for (const auto& sc : p.scenes) {
            cc::Scene cleanScene;
            cleanScene.id = sc.id;
            cleanScene.name = sc.name;
            for (const auto& item : sc.items) {
                if (item.sourceId == "src_replay_active") continue;
                if (restoredSourceIds.count(item.sourceId)) {
                    cleanScene.items.push_back(item);
                }
            }
            restoredScenes.push_back(std::move(cleanScene));
        }

        if (!restoredScenes.empty()) {
            m_engine.sceneGraph().replaceAll(std::move(restoredScenes), p.previewSceneId, p.programSceneId);
            m_engine.ensureInstantReplayScene();
        } else {
            m_engine.resetToDefaultScenes();
        }
    } else {
        m_engine.resetToDefaultScenes();
    }

    if (!p.windowGeometry.isEmpty()) restoreGeometry(p.windowGeometry);
    if (p.layoutVersion >= 5 && !p.windowState.isEmpty()) restoreState(p.windowState);

    // Always open all View UI docks on startup/profile load so panels aren't left hidden
    for (auto* dock : findChildren<QDockWidget*>()) {
        if ((dock == m_previewDock || dock == m_transitionsDock) && !m_studioMode) {
            dock->hide();
            continue;
        }
        dock->show();
    }

    m_commName = p.commName;
    m_commRole = p.commRole;
    m_commImage = p.commImage;
    m_customMessage = p.customMessage;
    m_customImageUrl = p.customImageUrl;

    if (m_socialLeftWidget) {
        m_socialLeftWidget->setAccountKey(acctKey);
        m_socialLeftWidget->setCricketCoreAuthJson(m_pb.rawAuthJson());
        m_socialLeftWidget->setZoomFactor(p.socialLeftZoom);
        m_socialLeftWidget->setPlatformAndUrl(p.socialLeftPlatform, p.socialLeftUrl, true);
    }
    if (m_socialRightWidget) {
        m_socialRightWidget->setAccountKey(acctKey);
        m_socialRightWidget->setCricketCoreAuthJson(m_pb.rawAuthJson());
        m_socialRightWidget->setZoomFactor(p.socialRightZoom);
        m_socialRightWidget->setPlatformAndUrl(p.socialRightPlatform, p.socialRightUrl, true);
    }

    if (m_autoReplayCheck) m_autoReplayCheck->setChecked(p.autoSaveReplay);
    if (m_autoPlayReplayCheck) m_autoPlayReplayCheck->setChecked(p.autoPlayReplay);
    if (m_replaySpeedSlider) {
        int pct = p.replaySpeedIndex;
        // Backwards compatibility with legacy 0..3 dropdown indices
        if (pct == 0) pct = 25;
        else if (pct == 1) pct = 50;
        else if (pct == 2) pct = 75;
        else if (pct == 3) pct = 100;
        m_replaySpeedSlider->setValue(std::clamp(pct, 25, 200));
    }
    if (m_transitionCombo) m_transitionCombo->setCurrentIndex(std::clamp(p.transitionTypeIndex, 0, 4));
    if (m_transitionMsSpin) m_transitionMsSpin->setValue(std::clamp(p.transitionDurationMs, 100, 1500));
    if (m_switcherWidget) {
        m_switcherWidget->setSnapIntervalSec(p.switcherSnapIntervalSec, false);
        m_switcherWidget->setLiveMode(p.switcherLiveMode, false);
    }
    m_stingerSfxEnabled = p.stingerSfxEnabled;
    m_hasCompletedTour = p.hasCompletedTour;
    if (!m_hasCompletedTour) {
        QTimer::singleShot(900, this, [this]() {
            if (!m_hasCompletedTour) showStudioTour();
        });
    }
    if (m_muteBtn) m_muteBtn->setChecked(p.micMuted);
    if (m_deskMuteBtn) m_deskMuteBtn->setChecked(p.desktopAudioMuted);
    if (m_phoneMuteBtn) m_phoneMuteBtn->setChecked(p.phoneAudioMuted);
    m_stingerSfxVolumePct = std::clamp(p.stingerSfxVolumePct, 0, 150);
    m_sfxReplay = std::clamp(p.sfxReplay, 0, 5);
    m_sfxLive = std::clamp(p.sfxLive, 0, 5);
    m_sfxReview = std::clamp(p.sfxReview, 0, 5);
    m_sfxFormat = std::clamp(p.sfxFormat, 0, 5);
    m_sfxEvent = std::clamp(p.sfxEvent, 0, 5);
    m_engine.audio().setStingerSfxEnabled(m_stingerSfxEnabled);
    m_engine.audio().setStingerSfxVolume(static_cast<float>(m_stingerSfxVolumePct) / 100.0f);
    if (m_sfxMuteBtn) {
        m_sfxMuteBtn->blockSignals(true);
        m_sfxMuteBtn->setChecked(m_stingerSfxEnabled);
        m_sfxMuteBtn->setText(m_stingerSfxEnabled ? "🔊 SFX" : "🔇 SFX");
        m_sfxMuteBtn->blockSignals(false);
    }
    setAutomationMode(p.automationMode, false);

    ensureInfoOverlaysScene();
    m_engine.syncMultiSceneReplayBuffers();
    m_loadingProfile = false;
}

void MainWindow::ensureInfoOverlaysScene() {
    static const std::unordered_set<std::string> kLegacyInfoScenes = {
        "Be Right Back",
        "Innings Break Slate",
        "Team vs Team",
        "Score at the Break",
        "Match Result",
        "Match Graphics"
    };

    auto isBuiltInInfoItem = [](const cc::SceneItem& item) {
        return item.sourceId.rfind("slate_", 0) == 0 ||
               item.sourceId.rfind("mg_", 0) == 0 ||
               item.sourceId == "src_slate";
    };

    std::string infoSceneId;
    std::string preferredVisibleSourceId;
    const auto allScenes = m_engine.sceneGraph().scenes();

    // Reuse an existing "Info Overlays" scene if present
    for (const auto& sc : allScenes) {
        if (sc.name == "Info Overlays") {
            infoSceneId = sc.id;
            break;
        }
    }

    // Otherwise upgrade legacy "Be Right Back" / "Innings Break Slate" into "Info Overlays"
    if (infoSceneId.empty()) {
        for (const auto& sc : allScenes) {
            if (sc.name == "Be Right Back" || sc.name == "Innings Break Slate") {
                m_engine.sceneGraph().renameScene(sc.id, "Info Overlays");
                if (sc.items.size() == 1 && sc.items.front().sourceId == "src_slate") {
                    m_engine.sceneGraph().clearSceneItems(sc.id);
                    m_engine.removeSource("src_slate");
                }
                infoSceneId = sc.id;
                break;
            }
        }
    }

    if (infoSceneId.empty()) {
        infoSceneId = m_engine.sceneGraph().ensureSceneAtIndex("Info Overlays", 2);
    }

    // Consolidate any remaining legacy info-only scenes into "Info Overlays"
    for (const auto& sc : allScenes) {
        if (sc.id == infoSceneId) continue;
        if (!kLegacyInfoScenes.count(sc.name)) continue;
        bool allBuiltIn = true;
        for (const auto& item : sc.items) {
            if (!isBuiltInInfoItem(item)) {
                allBuiltIn = false;
                break;
            }
            if (item.visible && preferredVisibleSourceId.empty()) {
                preferredVisibleSourceId = item.sourceId;
            }
        }
        if (allBuiltIn) {
            m_engine.sceneGraph().removeScene(sc.id);
        }
    }

    auto infoOpt = m_engine.sceneGraph().getSceneCopy(infoSceneId);
    if (!infoOpt) return;

    std::unordered_set<std::string> existingSrcIds;
    bool anyInfoVisible = false;
    for (const auto& item : infoOpt->items) {
        existingSrcIds.insert(item.sourceId);
        if (item.visible && isBuiltInInfoItem(item)) {
            anyInfoVisible = true;
        }
    }

    bool firstAdded = true;
    for (const auto& spec : builtInBroadcastSlates()) {
        if (!m_engine.getSource(spec.id)) {
            auto slateSrc = std::make_shared<BroadcastSlateSource>(
                spec.id, spec.displayName, spec.presetKey, 1280, 720);
            slateSrc->start();
            m_engine.registerSource(slateSrc);
        }
        if (!existingSrcIds.count(spec.id)) {
            cc::SceneItem item;
            item.sourceId = spec.id;
            item.name = spec.displayName;
            item.x = 0.0f;
            item.y = 0.0f;
            item.width = 1.0f;
            item.height = 1.0f;
            item.opacity = 1.0f;
            item.visible = (!anyInfoVisible && (preferredVisibleSourceId.empty() ? firstAdded : (spec.id == preferredVisibleSourceId)));
            m_engine.sceneGraph().addItemToScene(infoSceneId, item);
            if (item.visible) anyInfoVisible = true;
            firstAdded = false;
        }
    }

    for (const auto& spec : builtInMatchGraphics()) {
        if (!m_engine.getSource(spec.id)) {
            auto mgSrc = std::make_shared<MatchGraphicSource>(
                spec.id, spec.displayName, spec.presetKey, 1280, 720);
            mgSrc->start();
            m_engine.registerSource(mgSrc);
        }
        if (!existingSrcIds.count(spec.id)) {
            cc::SceneItem item;
            item.sourceId = spec.id;
            item.name = spec.sceneGroup + " — " + spec.displayName;
            item.x = 0.0f;
            item.y = 0.0f;
            item.width = 1.0f;
            item.height = 1.0f;
            item.opacity = 1.0f;
            item.visible = (!anyInfoVisible && (preferredVisibleSourceId.empty() ? firstAdded : (spec.id == preferredVisibleSourceId)));
            m_engine.sceneGraph().addItemToScene(infoSceneId, item);
            if (item.visible) anyInfoVisible = true;
            firstAdded = false;
        }
    }
}

void MainWindow::refreshInfoOverlayDropdown() {
    if (!m_infoOverlayBar || !m_infoOverlayCombo) return;
    auto scene = m_engine.sceneGraph().getSceneCopy(m_engine.sceneGraph().previewSceneId());
    if (!scene) {
        m_infoOverlayBar->setVisible(false);
        return;
    }

    std::vector<cc::SceneItem> infoItems;
    for (const auto& item : scene->items) {
        if (item.sourceId.rfind("slate_", 0) == 0 || item.sourceId.rfind("mg_", 0) == 0) {
            infoItems.push_back(item);
        }
    }

    if (infoItems.empty()) {
        m_infoOverlayBar->setVisible(false);
        return;
    }

    m_infoOverlayCombo->blockSignals(true);
    m_infoOverlayCombo->clear();
    int activeIdx = 0;
    for (int i = 0; i < static_cast<int>(infoItems.size()); ++i) {
        m_infoOverlayCombo->addItem(
            QString::fromStdString(infoItems[i].name),
            QString::fromStdString(infoItems[i].id));
        if (infoItems[i].visible) {
            activeIdx = i;
        }
    }
    m_infoOverlayCombo->setCurrentIndex(activeIdx);
    m_infoOverlayCombo->blockSignals(false);
    m_infoOverlayBar->setVisible(true);
}

void MainWindow::ensureBeRightBackScene() {
    std::string brbSceneId;
    const auto allScenes = m_engine.sceneGraph().scenes();
    for (const auto& sc : allScenes) {
        if (sc.name == "Be Right Back") {
            brbSceneId = sc.id;
            break;
        }
    }
    // Upgrade legacy default "Innings Break Slate" into the 8-design "Be Right Back" scene
    if (brbSceneId.empty()) {
        for (const auto& sc : allScenes) {
            if (sc.name == "Innings Break Slate") {
                m_engine.sceneGraph().renameScene(sc.id, "Be Right Back");
                if (sc.items.size() == 1 && sc.items.front().sourceId == "src_slate") {
                    m_engine.sceneGraph().clearSceneItems(sc.id);
                    m_engine.removeSource("src_slate");
                }
                brbSceneId = sc.id;
                break;
            }
        }
    }
    if (brbSceneId.empty()) {
        brbSceneId = m_engine.sceneGraph().ensureSceneAtIndex("Be Right Back", 2);
    }

    auto brbOpt = m_engine.sceneGraph().getSceneCopy(brbSceneId);
    if (!brbOpt) return;

    std::unordered_set<std::string> existingSrcIds;
    bool anySlateVisible = false;
    for (const auto& item : brbOpt->items) {
        existingSrcIds.insert(item.sourceId);
        if (item.visible && item.sourceId.rfind("slate_", 0) == 0) {
            anySlateVisible = true;
        }
    }

    bool firstAdded = true;
    for (const auto& spec : builtInBroadcastSlates()) {
        if (!m_engine.getSource(spec.id)) {
            auto slateSrc = std::make_shared<BroadcastSlateSource>(
                spec.id, spec.displayName, spec.presetKey, 1280, 720);
            slateSrc->start();
            m_engine.registerSource(slateSrc);
        }
        if (!existingSrcIds.count(spec.id)) {
            cc::SceneItem item;
            item.sourceId = spec.id;
            item.name = spec.displayName;
            item.x = 0.0f;
            item.y = 0.0f;
            item.width = 1.0f;
            item.height = 1.0f;
            item.opacity = 1.0f;
            item.visible = (!anySlateVisible && firstAdded);
            m_engine.sceneGraph().addItemToScene(brbSceneId, item);
            if (item.visible) anySlateVisible = true;
            firstAdded = false;
        }
    }
}

void MainWindow::ensureBuiltInMatchGraphicScenes() {
    static const std::vector<std::string> kSceneOrder = {
        "Team vs Team",
        "Score at the Break",
        "Match Result",
        "Match Graphics"
    };

    const auto allScenes = m_engine.sceneGraph().scenes();
    for (const auto& sceneName : kSceneOrder) {
        std::string sceneId;
        for (const auto& sc : allScenes) {
            if (sc.name == sceneName) {
                sceneId = sc.id;
                break;
            }
        }
        if (sceneId.empty()) {
            sceneId = m_engine.sceneGraph().addScene(sceneName);
        }

        auto scOpt = m_engine.sceneGraph().getSceneCopy(sceneId);
        if (!scOpt) continue;

        std::unordered_set<std::string> existingSrcIds;
        bool anyGraphicVisible = false;
        for (const auto& item : scOpt->items) {
            existingSrcIds.insert(item.sourceId);
            if (item.visible && item.sourceId.rfind("mg_", 0) == 0) {
                anyGraphicVisible = true;
            }
        }

        bool firstAdded = true;
        for (const auto& spec : builtInMatchGraphics()) {
            if (spec.sceneGroup != sceneName) continue;
            if (!m_engine.getSource(spec.id)) {
                auto mgSrc = std::make_shared<MatchGraphicSource>(
                    spec.id, spec.displayName, spec.presetKey, 1280, 720);
                mgSrc->start();
                m_engine.registerSource(mgSrc);
            }
            if (!existingSrcIds.count(spec.id)) {
                cc::SceneItem item;
                item.sourceId = spec.id;
                item.name = spec.displayName;
                item.x = 0.0f;
                item.y = 0.0f;
                item.width = 1.0f;
                item.height = 1.0f;
                item.opacity = 1.0f;
                item.visible = (!anyGraphicVisible && firstAdded);
                m_engine.sceneGraph().addItemToScene(sceneId, item);
                if (item.visible) anyGraphicVisible = true;
                firstAdded = false;
            }
        }
    }
}

void MainWindow::updateLiveMatchGraphics(const LiveMatchGraphicData& data) {
    for (const auto& spec : builtInMatchGraphics()) {
        if (auto mg = std::dynamic_pointer_cast<MatchGraphicSource>(m_engine.getSource(spec.id))) {
            mg->updateMatchData(data);
        }
    }
    // Monitor completed overs from live match scorebar data for Auto Ad After Over
    const QString oversStr = data.currentOvers.section(' ', 0, 0).trimmed();
    const QStringList parts = oversStr.split('.');
    bool okOv = false;
    const int completedOvers = parts.isEmpty() ? -1 : parts[0].toInt(&okOv);
    const int ballsInOver = (parts.size() > 1) ? parts[1].toInt() : 0;
    if (okOv) {
        if (!m_lastAutoAdBattingTeam.isEmpty() && data.battingTeam != m_lastAutoAdBattingTeam) {
            m_lastCompletedOvers = completedOvers;
        } else if (m_lastCompletedOvers >= 0 && completedOvers > m_lastCompletedOvers && ballsInOver == 0) {
            triggerOverBreakAd();
        }
        m_lastCompletedOvers = completedOvers;
        m_lastAutoAdBattingTeam = data.battingTeam;
    }
}

void MainWindow::triggerOverBreakAd(bool manual) {
    if (!manual && (!m_autoAdCheck || !m_autoAdCheck->isChecked())) return;
    if (m_autoAdSceneId.empty() || m_autoAdPlaying) {
        if (manual && m_autoAdSceneId.empty()) {
            statusBar()->showMessage("Select an Ad Scene first.", 3000);
        }
        return;
    }
    auto adScene = m_engine.sceneGraph().getSceneCopy(m_autoAdSceneId);
    if (!adScene) return;
    const std::string curProg = m_engine.sceneGraph().programSceneId();
    if (curProg == m_autoAdSceneId) return;

    // Pick one source within the Ad Scene at random (avoiding immediate repeat when 2+ sources exist)
    QString chosenAdName;
    if (!adScene->items.empty()) {
        int pickIdx = 0;
        if (adScene->items.size() > 1) {
            std::vector<int> candidates;
            candidates.reserve(adScene->items.size());
            for (int i = 0; i < static_cast<int>(adScene->items.size()); ++i) {
                if (adScene->items[i].id != m_lastRandomAdItemId) candidates.push_back(i);
            }
            if (!candidates.empty()) {
                pickIdx = candidates[QRandomGenerator::global()->bounded(static_cast<int>(candidates.size()))];
            } else {
                pickIdx = QRandomGenerator::global()->bounded(static_cast<int>(adScene->items.size()));
            }
        }
        const std::string chosenId = adScene->items[pickIdx].id;
        chosenAdName = QString::fromStdString(adScene->items[pickIdx].name);
        m_lastRandomAdItemId = chosenId;
        for (const auto& it : adScene->items) {
            const bool shouldShow = (it.id == chosenId);
            if (it.visible != shouldShow) {
                m_engine.sceneGraph().setItemVisibility(m_autoAdSceneId, it.id, shouldShow);
            }
        }
    }

    m_preAdProgramSceneId = curProg;
    m_autoAdPlaying = true;
    m_autoAdRemainingSec = m_autoAdSecSpin ? m_autoAdSecSpin->value() : 30;
    m_engine.sceneGraph().setProgramScene(m_autoAdSceneId);
    if (!m_studioMode) m_engine.sceneGraph().setPreviewScene(m_autoAdSceneId);
    onSceneActivated(m_autoAdSceneId);
    refreshScenesList();
    refreshSourcesList();
    if (m_switcherWidget) m_switcherWidget->refreshNow();
    if (m_autoAdTriggerBtn) m_autoAdTriggerBtn->setText("Stop Ad");
    if (m_autoAdStatusLabel) {
        m_autoAdStatusLabel->setText(chosenAdName.isEmpty()
            ? QString("Ad playing — returning in %1s").arg(m_autoAdRemainingSec)
            : QString("Ad: %1 (%2s)").arg(chosenAdName).arg(m_autoAdRemainingSec));
        m_autoAdStatusLabel->setVisible(true);
    }
    if (m_autoAdTimer) m_autoAdTimer->start();
    statusBar()->showMessage(QString("%1 — playing %2 for %3s")
        .arg(manual ? "Manual Ad" : "Over completed")
        .arg(chosenAdName.isEmpty() ? QString("Ad Scene") : chosenAdName)
        .arg(m_autoAdRemainingSec), 4000);
}

void MainWindow::stopOverBreakAd(bool restoreScene) {
    if (m_autoAdTimer) m_autoAdTimer->stop();
    const bool wasPlaying = m_autoAdPlaying;
    m_autoAdPlaying = false;
    m_autoAdRemainingSec = 0;
    if (m_autoAdTriggerBtn) m_autoAdTriggerBtn->setText("Play Ad");
    if (m_autoAdStatusLabel) m_autoAdStatusLabel->setVisible(false);
    if (wasPlaying && restoreScene && !m_preAdProgramSceneId.empty() &&
        m_engine.sceneGraph().getSceneCopy(m_preAdProgramSceneId)) {
        m_engine.sceneGraph().setProgramScene(m_preAdProgramSceneId);
        if (!m_studioMode) m_engine.sceneGraph().setPreviewScene(m_preAdProgramSceneId);
        onSceneActivated(m_preAdProgramSceneId);
        refreshScenesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        statusBar()->showMessage("Ad break finished — returned to live scene", 3000);
    }
    m_preAdProgramSceneId.clear();
}

void MainWindow::saveStudioProfile() {
    if (m_loadingProfile || m_activeAccountKey.isEmpty()) return;
    StudioProfile p;
    p.overlayTheme = m_overlayRenderer.theme();
    p.outputProfileIndex = m_outputProfileIndex;
    p.outputWidth = m_outputWidth;
    p.outputHeight = m_outputHeight;
    p.outputFps = m_outputFps;
    p.browserCaptureFps = m_browserCaptureFps;
    p.videoBitrateKbps = m_videoBitrateKbps;
    p.replayDurationSeconds = m_replayDurationSec;
    p.streamDelayEnabled = m_streamDelayEnabled;
    p.streamDelaySeconds = m_streamDelaySec;
    p.audioGainPercent = m_gainSlider ? m_gainSlider->value() : 100;
    p.audioMuted = m_muteBtn ? m_muteBtn->isChecked() : false;
    p.audioDelayMs = m_delaySpin ? m_delaySpin->value() : 0;
    p.audioWindHpf = m_hpfCheck ? m_hpfCheck->isChecked() : true;
    p.audioNoiseGate = m_gateCheck ? m_gateCheck->isChecked() : false;
    p.audioLimiter = m_limiterCheck ? m_limiterCheck->isChecked() : true;
    p.audioDeviceId = m_micDeviceCombo ? m_micDeviceCombo->currentData().toString() : QString();
    p.audioMonitorEnabled = m_monitorBtn ? m_monitorBtn->isChecked() : false;
    p.audioMonitorDeviceId = QString::fromStdString(m_engine.audio().monitorDeviceId());
    p.desktopAudioEnabled = m_engine.audio().isDesktopAudioEnabled();
    p.desktopAudioGainPercent = m_deskGainSlider ? m_deskGainSlider->value() : 80;
    p.desktopAudioMuted = m_deskMuteBtn ? m_deskMuteBtn->isChecked() : false;
    p.lightMode = m_lightMode;
    p.studioMode = m_studioMode;
    p.destinations = m_engine.destinations();
    p.hotkeys = m_hotkeys;
    p.windowGeometry = saveGeometry();
    p.windowState = saveState();
    p.layoutVersion = 5;
    p.commName = m_commName;
    p.commRole = m_commRole;
    p.commImage = m_commImage;
    p.customMessage = m_customMessage;
    p.customImageUrl = m_customImageUrl;
    if (m_socialLeftWidget) {
        p.socialLeftPlatform = m_socialLeftWidget->currentPlatform();
        p.socialLeftUrl = m_socialLeftWidget->currentUrl();
        p.socialLeftZoom = m_socialLeftWidget->zoomFactor();
    }
    if (m_socialRightWidget) {
        p.socialRightPlatform = m_socialRightWidget->currentPlatform();
        p.socialRightUrl = m_socialRightWidget->currentUrl();
        p.socialRightZoom = m_socialRightWidget->zoomFactor();
    }
    p.autoSaveReplay = m_autoReplayCheck ? m_autoReplayCheck->isChecked() : true;
    p.autoPlayReplay = m_autoPlayReplayCheck ? m_autoPlayReplayCheck->isChecked() : false;
    p.replaySpeedIndex = m_replaySpeedSlider ? m_replaySpeedSlider->value() : 50;
    p.automationMode = m_automationMode;
    p.recordingsDirectory = QString::fromStdString(m_engine.recordingsDirectory());
    p.transitionTypeIndex = m_transitionCombo ? m_transitionCombo->currentIndex() : 0;
    p.transitionDurationMs = m_transitionMsSpin ? m_transitionMsSpin->value() : 400;
    if (m_switcherWidget) {
        p.switcherLiveMode = m_switcherWidget->isLiveMode();
        p.switcherSnapIntervalSec = m_switcherWidget->snapIntervalSec();
    }
    p.stingerSfxEnabled = m_stingerSfxEnabled;
    p.hasCompletedTour = m_hasCompletedTour;
    p.micMuted = m_muteBtn ? m_muteBtn->isChecked() : false;
    p.desktopAudioMuted = m_deskMuteBtn ? m_deskMuteBtn->isChecked() : false;
    p.phoneAudioMuted = m_phoneMuteBtn ? m_phoneMuteBtn->isChecked() : false;
    p.stingerSfxVolumePct = m_stingerSfxVolumePct;
    p.sfxReplay = m_sfxReplay;
    p.sfxLive = m_sfxLive;
    p.sfxReview = m_sfxReview;
    p.sfxFormat = m_sfxFormat;
    p.sfxEvent = m_sfxEvent;

    // Persist scenes & referenced sources (excluding ephemeral on-air replay source)
    p.sourceCounter = m_cameraCounter;
    p.switcherSourceOverrides = m_switcherSourceOverrides;
    p.previewSceneId = m_engine.sceneGraph().previewSceneId();
    p.programSceneId = m_engine.sceneGraph().programSceneId();

    std::unordered_set<std::string> referencedSources;
    const auto allScenes = m_engine.sceneGraph().scenes();
    for (const auto& sc : allScenes) {
        cc::Scene cleanScene;
        cleanScene.id = sc.id;
        cleanScene.name = sc.name;
        cleanScene.replayCapture = sc.replayCapture;
        for (const auto& item : sc.items) {
            if (item.sourceId == "src_replay_active" || item.sourceId == "src_replay_preview" || item.sourceId.rfind("src_replay_slot_", 0) == 0) continue;
            cleanScene.items.push_back(item);
            referencedSources.insert(item.sourceId);
        }
        p.scenes.push_back(std::move(cleanScene));
    }

    for (const auto& src : m_engine.listSources()) {
        if (!src || src->id() == "src_replay_active") continue;
        if (!referencedSources.count(src->id())) continue;

        PersistedSource ps;
        ps.id = src->id();
        ps.name = src->name();

        if (auto cb = std::dynamic_pointer_cast<cc::ColorBarSource>(src)) {
            ps.type = "color_bars";
            ps.width = cb->width();
            ps.height = cb->height();
        } else if (auto sc = std::dynamic_pointer_cast<cc::SolidColorSource>(src)) {
            ps.type = "solid_color";
            ps.r = sc->r();
            ps.g = sc->g();
            ps.b = sc->b();
            ps.a = sc->a();
        } else if (auto cam = std::dynamic_pointer_cast<cc::MediaFoundationCameraSource>(src)) {
            ps.type = "camera";
            ps.uri = QString::fromStdString(cam->symbolicLink());
            ps.width = cam->requestedWidth();
            ps.height = cam->requestedHeight();
            ps.fps = cam->requestedFps();
        } else if (auto scr = std::dynamic_pointer_cast<cc::ScreenCaptureSource>(src)) {
            ps.type = "screen";
            ps.fps = static_cast<uint32_t>(scr->targetFps());
        } else if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src)) {
            const bool isNet = (ff->kind() == cc::SourceKind::NetworkStream || ff->kind() == cc::SourceKind::MobileWebRTC);
            ps.type = isNet ? "network" : "media";
            ps.uri = QString::fromStdString(ff->urlOrPath());
            ps.loop = ff->loop();
            ps.playbackSpeed = ff->playbackSpeed();
            ps.audioGainPercent = std::clamp(static_cast<int>(std::lround(m_engine.audio().sourceAudioGain(ff->id()) * 100.0f)), 0, 200);
            ps.audioMuted = m_engine.audio().isSourceAudioMuted(ff->id());
        } else if (auto slide = std::dynamic_pointer_cast<ImageSlideshowSource>(src)) {
            ps.type = "slideshow";
            ps.slidePaths = slide->imagePaths();
            ps.slideIntervalSec = slide->intervalSeconds();
            ps.loop = slide->loop();
            ps.randomOrder = slide->randomOrder();
        } else if (auto web = std::dynamic_pointer_cast<WebBrowserVideoSource>(src)) {
            ps.type = "browser";
            ps.uri = QString::fromStdString(web->url());
            ps.width = static_cast<uint32_t>(web->width());
            ps.height = static_cast<uint32_t>(web->height());
        } else if (auto phone = std::dynamic_pointer_cast<cc::PhoneCameraSource>(src)) {
            ps.type = "phone";
            ps.name = phone->name();
        } else if (auto slate = std::dynamic_pointer_cast<BroadcastSlateSource>(src)) {
            ps.type = "slate";
            ps.uri = QString::fromStdString(slate->presetKey());
            ps.width = slate->width();
            ps.height = slate->height();
        } else if (auto mg = std::dynamic_pointer_cast<MatchGraphicSource>(src)) {
            ps.type = "match_graphic";
            ps.uri = QString::fromStdString(mg->presetKey());
            ps.width = mg->width();
            ps.height = mg->height();
        } else {
            continue;
        }
        p.sources.push_back(std::move(ps));
    }

    const QString profId = m_profileIndex.activeProfileId.isEmpty() ? "default" : m_profileIndex.activeProfileId;
    StudioConfigStore::save(m_activeAccountKey, profId, p);
}

void MainWindow::applyOutputSettings(uint32_t width, uint32_t height, int fps, int bitrateKbps) {
    m_outputWidth = std::clamp<uint32_t>(width, 640, 1920);
    m_outputHeight = std::clamp<uint32_t>(height, 360, 1080);
    m_outputFps = std::clamp(fps, 15, 60);
    m_videoBitrateKbps = std::clamp(bitrateKbps, 800, 20000);
    m_engine.setOutputProfile(m_outputWidth, m_outputHeight, m_outputFps, m_videoBitrateKbps);
    statusBar()->showMessage(
        QString("Output set to %1×%2 @ %3 FPS  (%4 kbps CBR)")
            .arg(m_outputWidth).arg(m_outputHeight).arg(m_outputFps).arg(m_videoBitrateKbps),
        4000);
}

void MainWindow::applyBrowserCaptureFps(int fps) {
    m_browserCaptureFps = std::clamp(fps, 15, 60);
    m_webOverlay.setTargetFps(m_browserCaptureFps);
    for (const auto& src : m_engine.listSources()) {
        if (auto web = std::dynamic_pointer_cast<WebBrowserVideoSource>(src)) {
            web->setTargetFps(m_browserCaptureFps);
        }
    }
}

void MainWindow::switchToSourceFromSwitcher(const QString& sourceId, bool forceLive, bool useTransition) {
    const std::string sid = sourceId.toStdString();
    if (sid.empty()) return;

    // 1. Find the best existing scene containing this source (preferring scenes where it is visible & primary)
    std::string targetSceneId;
    const auto scenes = m_engine.sceneGraph().scenes();
    for (const auto& sc : scenes) {
        if (sc.name == "Instant Replay") continue;
        int visibleCount = 0;
        bool hasVisibleTarget = false;
        for (const auto& it : sc.items) {
            if (it.visible) {
                ++visibleCount;
                if (it.sourceId == sid) hasVisibleTarget = true;
            }
        }
        if (hasVisibleTarget) {
            targetSceneId = sc.id;
            if (visibleCount == 1) break; // Exact dedicated camera/source scene
        }
    }

    // 2. If no scene contains this source yet, create a clean scene for it
    QString srcDisplayName = sourceId;
    if (auto src = m_engine.getSource(sid)) {
        srcDisplayName = QString::fromStdString(src->name());
    }
    if (targetSceneId.empty()) {
        targetSceneId = m_engine.sceneGraph().addScene(srcDisplayName.toStdString());
        cc::SceneItem item;
        item.sourceId = sid;
        item.name = srcDisplayName.toStdString();
        m_engine.sceneGraph().addItemToScene(targetSceneId, item);
    }

    // 3. Apply click action (Cut Live, Transition Live, or Stage Preview in Studio Mode)
    const bool goLive = (!m_studioMode) || forceLive;
    if (goLive) {
        if (useTransition && m_engine.sceneGraph().programSceneId() != targetSceneId) {
            m_engine.sceneGraph().setPreviewScene(targetSceneId);
            m_engine.sceneGraph().triggerTransition(selectedTransitionType(), selectedTransitionDurationMs());
        } else {
            m_engine.sceneGraph().setProgramScene(targetSceneId);
            if (!m_studioMode) {
                m_engine.sceneGraph().setPreviewScene(targetSceneId);
            }
        }
        statusBar()->showMessage("Switcher → LIVE: " + srcDisplayName, 2500);
    } else {
        m_engine.sceneGraph().setPreviewScene(targetSceneId);
        statusBar()->showMessage("Switcher → PREVIEW: " + srcDisplayName + " (double-click or click CUT to go Live)", 2500);
    }

    refreshScenesList();
    refreshSourcesList();
    if (m_switcherWidget) m_switcherWidget->refreshNow();
    scheduleProfileSave();
}

void MainWindow::onSceneActivated(const std::string& sceneId) {
    if (sceneId.empty()) return;
    auto sceneOpt = m_engine.sceneGraph().getSceneCopy(sceneId);
    if (!sceneOpt || sceneOpt->name == "Instant Replay") return;

    // Collect playable media/slideshow items in this scene
    bool hasChained = false;
    bool hasRandomChain = false;
    std::vector<cc::SceneItem> mediaItems;
    for (const auto& item : sceneOpt->items) {
        auto src = m_engine.getSource(item.sourceId);
        auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src);
        auto slide = std::dynamic_pointer_cast<ImageSlideshowSource>(src);
        if (!ff && !slide) continue;
        mediaItems.push_back(item);
        if (item.startAfterPrevious) hasChained = true;
        if (item.randomOrder) hasRandomChain = true;
    }

    if (mediaItems.empty()) return;

    // 1. Standard Restart-on-Activate for non-chained items
    if (!hasChained) {
        for (const auto& item : mediaItems) {
            if (!item.restartOnActivate || !item.visible) continue;
            auto src = m_engine.getSource(item.sourceId);
            if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src)) {
                ff->restart();
            } else if (auto slide = std::dynamic_pointer_cast<ImageSlideshowSource>(src)) {
                slide->restart();
            }
        }
        return;
    }

    // 2. Chained Sequential / Random Playback inside the scene
    size_t startIdx = 0;
    if (hasRandomChain && mediaItems.size() > 1) {
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_int_distribution<size_t> dist(0, mediaItems.size() - 1);
        startIdx = dist(rng);
    } else {
        for (size_t i = 0; i < mediaItems.size(); ++i) {
            if (!mediaItems[i].startAfterPrevious) {
                startIdx = i;
                break;
            }
        }
    }

    for (size_t i = 0; i < mediaItems.size(); ++i) {
        const auto& item = mediaItems[i];
        const bool activeNow = (i == startIdx);
        m_engine.sceneGraph().setItemVisibility(sceneId, item.id, activeNow);
        auto src = m_engine.getSource(item.sourceId);
        const std::string itemIdCopy = item.id;
        auto finishHook = [this, sceneId, itemIdCopy]() {
            QMetaObject::invokeMethod(this, [this, sceneId, itemIdCopy]() {
                advanceScenePlaybackChain(sceneId, itemIdCopy);
            }, Qt::QueuedConnection);
        };
        if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src)) {
            ff->setPlaybackFinishedCallback(activeNow ? finishHook : std::function<void()>{});
            if (activeNow) {
                ff->restart();
            } else {
                ff->setPaused(true);
            }
        } else if (auto slide = std::dynamic_pointer_cast<ImageSlideshowSource>(src)) {
            slide->setPlaybackFinishedCallback(activeNow ? finishHook : std::function<void()>{});
            if (activeNow) {
                slide->restart();
            }
        }
    }
    if (m_engine.sceneGraph().programSceneId() == sceneId && m_studioMode) {
        // Refresh isolated Program snapshot so newly visible chained item shows immediately
        m_engine.sceneGraph().setProgramScene(sceneId);
    }
}

void MainWindow::advanceScenePlaybackChain(const std::string& sceneId, const std::string& finishedItemId) {
    auto sceneOpt = m_engine.sceneGraph().getSceneCopy(sceneId);
    if (!sceneOpt) return;

    std::vector<cc::SceneItem> mediaItems;
    bool useRandom = false;
    int finishedIdx = -1;
    for (const auto& item : sceneOpt->items) {
        auto src = m_engine.getSource(item.sourceId);
        if (!std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src) &&
            !std::dynamic_pointer_cast<ImageSlideshowSource>(src)) {
            continue;
        }
        if (item.id == finishedItemId) finishedIdx = static_cast<int>(mediaItems.size());
        if (item.randomOrder) useRandom = true;
        mediaItems.push_back(item);
    }
    if (mediaItems.size() < 2 || finishedIdx < 0) return;

    size_t nextIdx = static_cast<size_t>((finishedIdx + 1) % static_cast<int>(mediaItems.size()));
    if (useRandom) {
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::vector<size_t> candidates;
        for (size_t i = 0; i < mediaItems.size(); ++i) {
            if (static_cast<int>(i) != finishedIdx) candidates.push_back(i);
        }
        if (!candidates.empty()) {
            std::uniform_int_distribution<size_t> dist(0, candidates.size() - 1);
            nextIdx = candidates[dist(rng)];
        }
    } else {
        // Sequential: only advance if next item is marked startAfterPrevious or wraps cleanly
        if (finishedIdx + 1 >= static_cast<int>(mediaItems.size())) {
            // Wrap only if the first item restarts on activate; otherwise stop at end
            if (!mediaItems[0].restartOnActivate && !mediaItems[0].startAfterPrevious) return;
        }
    }

    for (size_t i = 0; i < mediaItems.size(); ++i) {
        const auto& item = mediaItems[i];
        const bool activeNow = (i == nextIdx);
        m_engine.sceneGraph().setItemVisibility(sceneId, item.id, activeNow);
        auto src = m_engine.getSource(item.sourceId);
        const std::string itemIdCopy = item.id;
        auto finishHook = [this, sceneId, itemIdCopy]() {
            QMetaObject::invokeMethod(this, [this, sceneId, itemIdCopy]() {
                advanceScenePlaybackChain(sceneId, itemIdCopy);
            }, Qt::QueuedConnection);
        };
        if (auto ff = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src)) {
            ff->setPlaybackFinishedCallback(activeNow ? finishHook : std::function<void()>{});
            if (activeNow) ff->restart();
            else ff->setPaused(true);
        } else if (auto slide = std::dynamic_pointer_cast<ImageSlideshowSource>(src)) {
            slide->setPlaybackFinishedCallback(activeNow ? finishHook : std::function<void()>{});
            if (activeNow) slide->restart();
        }
    }
    if (m_engine.sceneGraph().programSceneId() == sceneId && m_studioMode) {
        m_engine.sceneGraph().setProgramScene(sceneId);
    }
    refreshSourcesList();
}

void MainWindow::setStudioMode(bool enabled, bool saveProfile) {
    m_studioMode = enabled;
    m_engine.sceneGraph().setStudioMode(enabled);
    if (m_studioModeBtn) {
        m_studioModeBtn->blockSignals(true);
        m_studioModeBtn->setChecked(enabled);
        m_studioModeBtn->blockSignals(false);
    }
    if (m_previewDock) m_previewDock->setVisible(enabled);
    if (m_transitionsDock) m_transitionsDock->setVisible(enabled);
    if (m_sourcesDock) {
        m_sourcesDock->setWindowTitle(enabled ? "Sources (Preview)" : "Sources (Live)");
    }
    if (!enabled) {
        // Studio Mode OFF: sync editing target directly to Live Program scene
        const std::string progId = m_engine.sceneGraph().programSceneId();
        if (!progId.empty()) {
            m_engine.sceneGraph().setPreviewScene(progId);
        }
    }
    refreshScenesList();
    refreshSourcesList();
    if (saveProfile) {
        scheduleProfileSave();
        statusBar()->showMessage(
            enabled ? "Studio Mode ON — Build scenes in Preview, then click CUT or TRANS to send Live."
                    : "Studio Mode OFF — Single Live View (all scene & source changes apply directly Live).",
            3500);
    }
}

void MainWindow::applyAppTheme(bool lightMode) {
    m_lightMode = lightMode;
    if (m_lightModeAct) {
        m_lightModeAct->blockSignals(true);
        m_lightModeAct->setChecked(lightMode);
        m_lightModeAct->blockSignals(false);
    }
    if (lightMode) {
        QPalette light;
        light.setColor(QPalette::Window, QColor("#F1F5F9"));
        light.setColor(QPalette::WindowText, QColor("#0F172A"));
        light.setColor(QPalette::Base, QColor("#FFFFFF"));
        light.setColor(QPalette::AlternateBase, QColor("#F8FAFC"));
        light.setColor(QPalette::Text, QColor("#0F172A"));
        light.setColor(QPalette::Button, QColor("#E2E8F0"));
        light.setColor(QPalette::ButtonText, QColor("#0F172A"));
        light.setColor(QPalette::Highlight, QColor("#059669"));
        light.setColor(QPalette::HighlightedText, QColor("#FFFFFF"));
        qApp->setPalette(light);
        qApp->setStyleSheet(
            "QDockWidget::title { background: #E2E8F0; color: #0F172A; padding: 6px; font-weight: 700; border-bottom: 1px solid #CBD5E1; }"
            "QListWidget { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; border-radius: 4px; }"
            "QStatusBar { background: #E2E8F0; color: #334155; border-top: 1px solid #CBD5E1; }");
        menuBar()->setStyleSheet(
            "QMenuBar { background: #E2E8F0; color: #0F172A; border-bottom: 1px solid #CBD5E1; padding: 4px 8px; min-height: 32px; }"
            "QMenuBar::item { background: transparent; padding: 6px 10px; border-radius: 4px; font-weight: 700; }"
            "QMenuBar::item:selected { background: #CBD5E1; color: #0F172A; }"
            "QMenu { background: #FFFFFF; color: #0F172A; border: 1px solid #CBD5E1; padding: 4px; }"
            "QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }"
            "QMenu::item:selected { background: #E2E8F0; }"
            "QMenu::item:disabled { color: #64748B; font-weight: 700; }");
    } else {
        QPalette dark;
        dark.setColor(QPalette::Window, QColor("#0F172A"));
        dark.setColor(QPalette::WindowText, QColor("#F8FAFC"));
        dark.setColor(QPalette::Base, QColor("#1E293B"));
        dark.setColor(QPalette::AlternateBase, QColor("#0F172A"));
        dark.setColor(QPalette::Text, QColor("#F8FAFC"));
        dark.setColor(QPalette::Button, QColor("#1E293B"));
        dark.setColor(QPalette::ButtonText, QColor("#F8FAFC"));
        dark.setColor(QPalette::Highlight, QColor("#10B981"));
        dark.setColor(QPalette::HighlightedText, QColor("#022C22"));
        qApp->setPalette(dark);
        qApp->setStyleSheet(
            "QDockWidget::title { background: #1E293B; color: #CBD5E1; padding: 6px; font-weight: 700; }"
            "QListWidget { background: #0B1120; border: 1px solid #1E293B; border-radius: 4px; }"
            "QStatusBar { background: #020617; color: #94A3B8; border-top: 1px solid #1E293B; }");
        menuBar()->setStyleSheet(
            "QMenuBar { background: #0B1120; color: #CBD5E1; border-bottom: 1px solid #1E293B; padding: 4px 8px; min-height: 32px; }"
            "QMenuBar::item { background: transparent; padding: 6px 10px; border-radius: 4px; font-weight: 700; }"
            "QMenuBar::item:selected { background: #1E293B; color: #F8FAFC; }"
            "QMenu { background: #0F172A; color: #F8FAFC; border: 1px solid #334155; padding: 4px; }"
            "QMenu::item { padding: 6px 24px 6px 12px; border-radius: 4px; }"
            "QMenu::item:selected { background: #1E293B; }"
            "QMenu::item:disabled { color: #94A3B8; font-weight: 700; }");
    }
}

void MainWindow::fitSelectedToScreen() {
    auto* cur = m_sourcesList->currentItem();
    if (!cur) return;
    const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
    m_engine.sceneGraph().updateItemTransform(m_engine.sceneGraph().previewSceneId(), itemId, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
    scheduleProfileSave();
}

void MainWindow::centerSelectedOnScreen() {
    auto* cur = m_sourcesList->currentItem();
    if (!cur) return;
    const std::string sceneId = m_engine.sceneGraph().previewSceneId();
    const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
    if (auto item = m_engine.sceneGraph().getItemCopy(sceneId, itemId)) {
        const float cx = (1.0f - item->width) * 0.5f;
        const float cy = (1.0f - item->height) * 0.5f;
        m_engine.sceneGraph().updateItemTransform(sceneId, itemId, cx, cy, item->width, item->height, item->opacity);
        scheduleProfileSave();
    }
}

void MainWindow::openSelectedSourceProperties() {
    auto* cur = m_sourcesList->currentItem();
    if (!cur) {
        QMessageBox::information(this, "Source Properties", "Select a source in the Sources list first.");
        return;
    }
    const std::string sceneId = m_engine.sceneGraph().previewSceneId();
    const std::string itemId = cur->data(Qt::UserRole).toString().toStdString();
    auto itemOpt = m_engine.sceneGraph().getItemCopy(sceneId, itemId);
    if (!itemOpt) return;
    auto src = m_engine.getSource(itemOpt->sourceId);

    QDialog dlg(this);
    dlg.setWindowTitle("Properties — " + QString::fromStdString(itemOpt->name));
    dlg.setMinimumWidth(460);
    auto* root = new QVBoxLayout(&dlg);

    // Live 16:9 Source Preview inside Properties dialog
    auto* previewLbl = new QLabel("Waiting for video signal...");
    previewLbl->setFixedSize(416, 234);
    previewLbl->setAlignment(Qt::AlignCenter);
    previewLbl->setStyleSheet("background: #020617; color: #64748B; border: 1px solid #334155; border-radius: 6px; font-weight: 600;");
    auto* prevWrap = new QHBoxLayout();
    prevWrap->addStretch();
    prevWrap->addWidget(previewLbl);
    prevWrap->addStretch();
    root->addLayout(prevWrap);

    auto* form = new QFormLayout();

    // Previously created / existing sources switcher (live-previews the selected source immediately!)
    auto* reuseCombo = new QComboBox();
    reuseCombo->setToolTip("Select any previously created source to preview and assign it to this layer");
    std::shared_ptr<cc::IVideoSource> previewTargetSrc = src;
    const auto allSources = m_engine.listSources();
    int curSrcIdx = 0;
    for (const auto& s : allSources) {
        if (!s) continue;
        const std::string sid = s->id();
        if (sid.rfind("src_replay_", 0) == 0) continue;
        const QString label = QString::fromStdString(s->name());
        reuseCombo->addItem(label, QString::fromStdString(sid));
        if (sid == itemOpt->sourceId) {
            curSrcIdx = reuseCombo->count() - 1;
        }
    }
    if (reuseCombo->count() > 0) {
        reuseCombo->setCurrentIndex(curSrcIdx);
        form->addRow("Source (Existing):", reuseCombo);
    }

    connect(reuseCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [&, reuseCombo](int) {
        const std::string pickedId = reuseCombo->currentData().toString().toStdString();
        auto picked = m_engine.getSource(pickedId);
        if (picked) {
            previewTargetSrc = picked;
        }
    });

    auto* previewTimer = new QTimer(&dlg);
    previewTimer->setInterval(66); // ~15 FPS live preview
    connect(previewTimer, &QTimer::timeout, &dlg, [&previewTargetSrc, previewLbl]() {
        if (!previewTargetSrc) {
            previewLbl->setPixmap(QPixmap());
            previewLbl->setText("No source selected");
            return;
        }
        cc::VideoFrame frame;
        if (previewTargetSrc->latestFrame(frame) && frame.isValid()) {
            QImage img(frame.data.data(), static_cast<int>(frame.width), static_cast<int>(frame.height),
                       static_cast<int>(frame.stride), QImage::Format_ARGB32);
            QPixmap pm = QPixmap::fromImage(img).scaled(previewLbl->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            previewLbl->setPixmap(pm);
        } else {
            previewLbl->setPixmap(QPixmap());
            previewLbl->setText("Waiting for video signal...");
        }
    });
    previewTimer->start();

    // If this is a Media Foundation USB/HDMI Camera, show native Resolution & FPS controls
    QComboBox* resCombo = nullptr;
    QComboBox* fpsCombo = nullptr;
    auto camSrc = std::dynamic_pointer_cast<cc::MediaFoundationCameraSource>(src);
    if (camSrc) {
        resCombo = new QComboBox();
        resCombo->addItems({"1920x1080 (Full HD)", "1280x720 (HD)", "854x480 (SD)", "640x360 (Low BW)", "Device Default"});
        const uint32_t rw = camSrc->requestedWidth();
        if (rw >= 1920) resCombo->setCurrentIndex(0);
        else if (rw >= 1280) resCombo->setCurrentIndex(1);
        else if (rw >= 854) resCombo->setCurrentIndex(2);
        else if (rw >= 640) resCombo->setCurrentIndex(3);
        else resCombo->setCurrentIndex(4);

        fpsCombo = new QComboBox();
        fpsCombo->addItems({"60 FPS", "30 FPS", "24 FPS"});
        const uint32_t rfps = camSrc->requestedFps();
        fpsCombo->setCurrentIndex(rfps >= 50 ? 0 : (rfps >= 28 ? 1 : 2));

        form->addRow("Camera Resolution:", resCombo);
        form->addRow("Camera Frame Rate:", fpsCombo);
    }

    // If this is a Phone Camera (CricketCore Cam), show live connection status, Studio LAN IP, and Restart / Manager controls
    auto phoneSrc = std::dynamic_pointer_cast<cc::PhoneCameraSource>(src);
    if (phoneSrc) {
        const auto pInfo = phoneSrc->info();
        const auto ips = cc::PhoneCameraServer::localLanIpv4Addresses();
        QString lanIp = ips.empty() ? QString("127.0.0.1") : QString::fromStdString(ips.front());
        auto* phoneStatusLbl = new QLabel();
        auto refreshPhoneStatus = [phoneSrc, phoneStatusLbl, lanIp, this]() {
            const auto pi = phoneSrc->info();
            const QString state = pi.connected ? "<span style='color:#34D399'><b>CONNECTED (LIVE)</b></span>"
                                               : "<span style='color:#FBBF24'><b>OFFLINE / WAITING</b></span>";
            const QString batt = (pi.batteryPct >= 0) ? QString("  •  Battery %1%").arg(pi.batteryPct) : QString();
            phoneStatusLbl->setText(
                QString("%1  |  %2×%3 @ %4 fps (%5 kbps)%6<br>"
                        "Phone IP: <code>%7</code>  •  Studio IP: <code>%8:%9</code>")
                    .arg(state)
                    .arg(pi.width).arg(pi.height)
                    .arg(pi.measuredFps, 0, 'f', 1)
                    .arg(pi.bitrateKbps, 0, 'f', 0)
                    .arg(batt)
                    .arg(pi.remoteIp.empty() ? QString("--") : QString::fromStdString(pi.remoteIp))
                    .arg(lanIp)
                    .arg(m_engine.phoneCameras().streamPort()));
        };
        refreshPhoneStatus();
        phoneStatusLbl->setWordWrap(true);
        phoneStatusLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow("Phone Connection:", phoneStatusLbl);

        auto* phoneNetRow = new QHBoxLayout();
        auto* pIpEdit = new QComboBox();
        pIpEdit->setEditable(true);
        for (const auto& ip : ips) pIpEdit->addItem(QString::fromStdString(ip));
        pIpEdit->addItem("0.0.0.0");
        const QString curBind = QString::fromStdString(m_engine.phoneCameras().bindIp());
        pIpEdit->setCurrentText((!curBind.isEmpty() && curBind != "0.0.0.0") ? curBind : lanIp);
        auto* pPortSpin = new QSpinBox();
        pPortSpin->setRange(1024, 65535);
        pPortSpin->setValue(m_engine.phoneCameras().streamPort());
        phoneNetRow->addWidget(pIpEdit, 1);
        phoneNetRow->addWidget(new QLabel("Port:"));
        phoneNetRow->addWidget(pPortSpin);
        form->addRow("Studio IP / Port:", phoneNetRow);

        auto* phoneBtnRow = new QHBoxLayout();
        auto* recheckBtn = new QPushButton("Recheck");
        auto* restartRxBtn = new QPushButton("Apply && Restart");
        restartRxBtn->setStyleSheet("QPushButton { background: #D97706; color: white; font-weight: 700; padding: 3px 8px; border-radius: 4px; }");
        auto* mgrBtn = new QPushButton("Wi-Fi / USB Setup...");
        mgrBtn->setStyleSheet("QPushButton { background: #0284C7; color: white; font-weight: 700; padding: 3px 8px; border-radius: 4px; }");
        phoneBtnRow->addWidget(recheckBtn);
        phoneBtnRow->addWidget(restartRxBtn);
        phoneBtnRow->addWidget(mgrBtn);
        form->addRow("Controls:", phoneBtnRow);

        auto* liveStatusTimer = new QTimer(&dlg);
        liveStatusTimer->setInterval(500);
        connect(liveStatusTimer, &QTimer::timeout, &dlg, refreshPhoneStatus);
        liveStatusTimer->start();

        connect(recheckBtn, &QPushButton::clicked, &dlg, refreshPhoneStatus);
        connect(restartRxBtn, &QPushButton::clicked, &dlg, [this, pIpEdit, pPortSpin, refreshPhoneStatus]() {
            const QString ip = pIpEdit->currentText().trimmed().isEmpty() ? QString("0.0.0.0") : pIpEdit->currentText().trimmed();
            const uint16_t port = static_cast<uint16_t>(pPortSpin->value());
            const uint16_t discPort = static_cast<uint16_t>(port < 65535 ? port + 1 : port - 1);
            const bool ok = m_engine.phoneCameras().start(port, discPort, ip.toStdString());
            refreshPhoneStatus();
            statusBar()->showMessage(ok ? QString("Phone receiver listening on %1:%2 — phone will auto-reconnect.").arg(ip).arg(port)
                                        : QString("Failed to bind %1:%2 (another process may be holding it).").arg(ip).arg(port), 4000);
        });
        connect(mgrBtn, &QPushButton::clicked, &dlg, [this, refreshPhoneStatus]() {
            openAddPhoneCameraDialog();
            refreshPhoneStatus();
        });
    }

    // If this is a Browser Source, show editable URL + Interact & Reload buttons
    QLineEdit* browserUrlEdit = nullptr;
    auto webSrc = std::dynamic_pointer_cast<WebBrowserVideoSource>(src);
    if (webSrc) {
        auto* urlRow = new QHBoxLayout();
        browserUrlEdit = new QLineEdit(QString::fromStdString(webSrc->url()));
        auto* reloadBtn = new QPushButton("Reload");
        auto* interactBtn = new QPushButton("Interact...");
        interactBtn->setStyleSheet("QPushButton { background: #2563EB; color: white; font-weight: 700; padding: 3px 8px; border-radius: 4px; }");
        urlRow->addWidget(browserUrlEdit, 1);
        urlRow->addWidget(reloadBtn);
        urlRow->addWidget(interactBtn);
        form->addRow("Browser URL:", urlRow);
        connect(reloadBtn, &QPushButton::clicked, &dlg, [webSrc]() { webSrc->reload(); });
        connect(interactBtn, &QPushButton::clicked, &dlg, [&dlg, webSrc, browserUrlEdit]() {
            webSrc->openInteractWindow(&dlg);
            browserUrlEdit->setText(QString::fromStdString(webSrc->url()));
        });
    }

    // If this is an Image Slideshow (e.g. Sponsor Slideshow), show Interval, Order (Sequential / Random), and Loop
    QSpinBox* slideSecSpin = nullptr;
    QComboBox* slideOrderCombo = nullptr;
    QCheckBox* mediaLoopCheck = nullptr;
    QCheckBox* restartOnActCheck = nullptr;
    QCheckBox* startAfterPrevCheck = nullptr;
    QCheckBox* randomChainCheck = nullptr;

    auto slideSrc = std::dynamic_pointer_cast<ImageSlideshowSource>(src);
    auto mediaSrc = std::dynamic_pointer_cast<cc::FFmpegMediaSource>(src);
    if (slideSrc) {
        slideSecSpin = new QSpinBox();
        slideSecSpin->setRange(1, 120);
        slideSecSpin->setSuffix(" sec / slide");
        slideSecSpin->setValue(slideSrc->intervalSeconds());
        form->addRow("Slideshow Interval:", slideSecSpin);

        slideOrderCombo = new QComboBox();
        slideOrderCombo->addItems({"Sequential (In Order)", "Random (Shuffle)"});
        slideOrderCombo->setCurrentIndex(slideSrc->randomOrder() ? 1 : 0);
        form->addRow("Slideshow Order:", slideOrderCombo);

        mediaLoopCheck = new QCheckBox("Loop slideshow continuously");
        mediaLoopCheck->setChecked(slideSrc->loop());
        form->addRow("Playback Loop:", mediaLoopCheck);
    } else if (mediaSrc) {
        mediaLoopCheck = new QCheckBox("Loop video / media file");
        mediaLoopCheck->setChecked(mediaSrc->loop());
        form->addRow("Playback Loop:", mediaLoopCheck);
    }

    if (slideSrc || mediaSrc) {
        restartOnActCheck = new QCheckBox("Restart from beginning when scene becomes active");
        restartOnActCheck->setChecked(itemOpt->restartOnActivate);
        form->addRow("Scene Activation:", restartOnActCheck);

        startAfterPrevCheck = new QCheckBox("Start after previous media/slideshow finishes (Sequential)");
        startAfterPrevCheck->setChecked(itemOpt->startAfterPrevious);
        form->addRow("Queue / Chain:", startAfterPrevCheck);

        randomChainCheck = new QCheckBox("Pick next clip in this scene at random (Shuffle)");
        randomChainCheck->setChecked(itemOpt->randomOrder);
        form->addRow("Random Chain:", randomChainCheck);
    }

    auto* xSpin = new QDoubleSpinBox(); xSpin->setRange(-0.5, 1.0); xSpin->setSingleStep(0.02); xSpin->setValue(itemOpt->x);
    auto* ySpin = new QDoubleSpinBox(); ySpin->setRange(-0.5, 1.0); ySpin->setSingleStep(0.02); ySpin->setValue(itemOpt->y);
    auto* wSpin = new QDoubleSpinBox(); wSpin->setRange(0.08, 1.0); wSpin->setSingleStep(0.02); wSpin->setValue(itemOpt->width);
    auto* hSpin = new QDoubleSpinBox(); hSpin->setRange(0.08, 1.0); hSpin->setSingleStep(0.02); hSpin->setValue(itemOpt->height);
    auto* opSpin = new QDoubleSpinBox(); opSpin->setRange(0.0, 1.0); opSpin->setSingleStep(0.05); opSpin->setValue(itemOpt->opacity);

    form->addRow("Position X (0..1):", xSpin);
    form->addRow("Position Y (0..1):", ySpin);
    form->addRow("Width (0.08..1):", wSpin);
    form->addRow("Height (0.08..1):", hSpin);
    form->addRow("Opacity (0..1):", opSpin);
    root->addLayout(form);

    auto* btnRow = new QHBoxLayout();
    auto* fitBtn = new QPushButton("Fit to Screen");
    auto* centerBtn = new QPushButton("Center");
    auto* okBtn = new QPushButton("Apply");
    okBtn->setStyleSheet("background: #10B981; color: #022C22; font-weight: 700; padding: 6px 14px;");
    btnRow->addWidget(fitBtn);
    btnRow->addWidget(centerBtn);
    btnRow->addStretch();
    btnRow->addWidget(okBtn);
    root->addLayout(btnRow);

    connect(fitBtn, &QPushButton::clicked, &dlg, [&]() {
        xSpin->setValue(0.0); ySpin->setValue(0.0); wSpin->setValue(1.0); hSpin->setValue(1.0);
    });
    connect(centerBtn, &QPushButton::clicked, &dlg, [&]() {
        xSpin->setValue((1.0 - wSpin->value()) * 0.5);
        ySpin->setValue((1.0 - hSpin->value()) * 0.5);
    });
    connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        if (reuseCombo && reuseCombo->count() > 0) {
            const std::string pickedId = reuseCombo->currentData().toString().toStdString();
            const std::string pickedName = reuseCombo->currentText().toStdString();
            if (!pickedId.empty() && pickedId != itemOpt->sourceId) {
                m_engine.sceneGraph().updateItemSource(sceneId, itemId, pickedId, pickedName);
                refreshSourcesList();
            }
        }
        m_engine.sceneGraph().updateItemTransform(
            sceneId, itemId,
            static_cast<float>(xSpin->value()), static_cast<float>(ySpin->value()),
            static_cast<float>(wSpin->value()), static_cast<float>(hSpin->value()),
            static_cast<float>(opSpin->value()));

        if (webSrc && browserUrlEdit && !browserUrlEdit->text().trimmed().isEmpty()) {
            webSrc->setUrl(browserUrlEdit->text().trimmed().toStdString());
        }
        if (slideSrc && slideSecSpin) {
            slideSrc->setIntervalSeconds(slideSecSpin->value());
            if (slideOrderCombo) slideSrc->setRandomOrder(slideOrderCombo->currentIndex() == 1);
            if (mediaLoopCheck) slideSrc->setLoop(mediaLoopCheck->isChecked());
        } else if (mediaSrc && mediaLoopCheck) {
            mediaSrc->setLoop(mediaLoopCheck->isChecked());
        }
        if (restartOnActCheck && startAfterPrevCheck && randomChainCheck) {
            m_engine.sceneGraph().updateItemPlayback(
                sceneId, itemId,
                restartOnActCheck->isChecked(),
                startAfterPrevCheck->isChecked(),
                randomChainCheck->isChecked());
        }
        if (camSrc && resCombo && fpsCombo) {
            const int ri = resCombo->currentIndex();
            uint32_t w = 0, h = 0;
            if (ri == 0)      { w = 1920; h = 1080; }
            else if (ri == 1) { w = 1280; h = 720; }
            else if (ri == 2) { w = 854;  h = 480; }
            else if (ri == 3) { w = 640;  h = 360; }
            const int fi = fpsCombo->currentIndex();
            const uint32_t fps = (fi == 0) ? 60 : (fi == 1 ? 30 : 24);
            camSrc->setCaptureProperties(w, h, fps);
            statusBar()->showMessage(QString("Updated camera properties (%1, %2 FPS)").arg(resCombo->currentText()).arg(fps), 4000);
        }
        scheduleProfileSave();
    }
}

void MainWindow::openSettingsDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("Settings — Cricket Core Desktop Pro");
    dlg.setMinimumSize(620, 480);
    auto* root = new QVBoxLayout(&dlg);
    auto* tabs = new QTabWidget(&dlg);

    // ------------------------------------------------------------------
    // TAB 1: Stream (YouTube / Facebook / Multi-RTMP Destinations)
    // ------------------------------------------------------------------
    auto* streamTab = new QWidget();
    auto* stLayout = new QVBoxLayout(streamTab);
    auto* destList = new QListWidget();
    auto dests = m_engine.destinations();
    auto refillDests = [&]() {
        destList->clear();
        for (const auto& d : dests) {
            const QString masked = d.streamKey.empty() ? "(no stream key)" : "••••••••";
            destList->addItem(QString("%1 — %2  [%3] %4")
                                  .arg(QString::fromStdString(d.name))
                                  .arg(QString::fromStdString(d.rtmpUrl))
                                  .arg(masked)
                                  .arg(d.enabled ? "ON" : "OFF"));
        }
    };
    refillDests();
    stLayout->addWidget(destList);

    auto* destForm = new QFormLayout();
    auto* nameEdit = new QLineEdit("YouTube Live");
    auto* urlEdit = new QLineEdit("rtmps://a.rtmps.youtube.com/live2");
    auto* keyEdit = new QLineEdit();
    keyEdit->setEchoMode(QLineEdit::Password);
    keyEdit->setPlaceholderText("Paste RTMP stream key (stored encrypted via Windows DPAPI)");
    destForm->addRow("Target Name:", nameEdit);
    destForm->addRow("RTMP URL:", urlEdit);
    destForm->addRow("Stream Key:", keyEdit);
    stLayout->addLayout(destForm);

    QString selectedYouTubeId;
    auto* youtubeBtn = new QPushButton("Select scheduled YouTube stream...");
    stLayout->addWidget(youtubeBtn);
    auto* youtubeHint = new QLabel("Select a broadcast to add its encoder target and open its YouTube chat when you Save & Apply.");
    youtubeHint->setWordWrap(true);
    stLayout->addWidget(youtubeHint);
    connect(youtubeBtn, &QPushButton::clicked, &dlg, [&]() {
        YouTubeBroadcastDialog picker(&dlg);
        if (picker.exec() != QDialog::Accepted) return;
        cc::StreamDestination target;
        target.id = "dest_youtube_scheduled";
        target.name = ("YouTube: " + picker.broadcastTitle).toStdString();
        target.rtmpUrl = picker.ingestionUrl.toStdString();
        target.streamKey = picker.streamKey.toStdString();
        target.enabled = true;
        auto existing = std::find_if(dests.begin(), dests.end(), [](const auto& d) {
            return d.id == "dest_youtube_scheduled";
        });
        if (existing == dests.end()) dests.push_back(target);
        else *existing = target;
        selectedYouTubeId = picker.broadcastId;
        youtubeHint->setText("Selected: " + picker.broadcastTitle + " — Save & Apply to use this stream and chat.");
        refillDests();
    });

    auto* destBtns = new QHBoxLayout();
    auto* addDestBtn = new QPushButton("+ Add Target");
    auto* delDestBtn = new QPushButton("Remove Selected");
    destBtns->addWidget(addDestBtn);
    destBtns->addWidget(delDestBtn);
    destBtns->addStretch();
    stLayout->addLayout(destBtns);

    // OBS-style Stream Delay cushion (checked by default)
    auto* delayRow = new QHBoxLayout();
    auto* streamDelayCheck = new QCheckBox("Enable Stream Delay (smoother YouTube upload & disconnect cushion)");
    streamDelayCheck->setChecked(m_streamDelayEnabled);
    auto* streamDelaySpin = new QSpinBox();
    streamDelaySpin->setRange(1, 60);
    streamDelaySpin->setSuffix(" sec");
    streamDelaySpin->setValue(m_streamDelaySec);
    streamDelaySpin->setEnabled(m_streamDelayEnabled);
    streamDelaySpin->setToolTip("Duration to buffer encoded packets in RAM before sending to YouTube/RTMP (5-10s recommended for Wi-Fi/4G)");
    connect(streamDelayCheck, &QCheckBox::toggled, streamDelaySpin, &QSpinBox::setEnabled);
    delayRow->addWidget(streamDelayCheck, 1);
    delayRow->addWidget(new QLabel("Delay:"));
    delayRow->addWidget(streamDelaySpin);
    stLayout->addLayout(delayRow);

    connect(addDestBtn, &QPushButton::clicked, &dlg, [&]() {
        if (urlEdit->text().trimmed().isEmpty()) return;
        cc::StreamDestination d;
        d.id = "dest_" + std::to_string(dests.size() + 1);
        d.name = nameEdit->text().trimmed().toStdString();
        d.rtmpUrl = urlEdit->text().trimmed().toStdString();
        d.streamKey = keyEdit->text().trimmed().toStdString();
        d.enabled = true;
        dests.push_back(d);
        keyEdit->clear();
        refillDests();
    });
    connect(delDestBtn, &QPushButton::clicked, &dlg, [&]() {
        const int r = destList->currentRow();
        if (r >= 0 && r < static_cast<int>(dests.size())) {
            dests.erase(dests.begin() + r);
            refillDests();
        }
    });
    tabs->addTab(streamTab, "Stream (YouTube / RTMP)");

    // ------------------------------------------------------------------
    // TAB 2: Video & Output Quality (Separate Resolution, FPS, Custom Bitrate, Replay)
    // ------------------------------------------------------------------
    auto* videoTab = new QWidget();
    auto* vidForm = new QFormLayout(videoTab);

    auto* resCombo = new QComboBox();
    resCombo->addItem("1920 × 1080 (1080p Full HD)", QSize(1920, 1080));
    resCombo->addItem("1280 × 720 (720p HD)", QSize(1280, 720));
    resCombo->addItem("854 × 480 (480p SD)", QSize(854, 480));
    if (m_outputWidth >= 1920) resCombo->setCurrentIndex(0);
    else if (m_outputWidth >= 1280) resCombo->setCurrentIndex(1);
    else resCombo->setCurrentIndex(2);

    auto* fpsCombo = new QComboBox();
    fpsCombo->addItem("60 FPS (Smooth Sports)", 60);
    fpsCombo->addItem("30 FPS (Standard)", 30);
    fpsCombo->addItem("24 FPS (Cinematic)", 24);
    if (m_outputFps >= 50) fpsCombo->setCurrentIndex(0);
    else if (m_outputFps >= 28) fpsCombo->setCurrentIndex(1);
    else fpsCombo->setCurrentIndex(2);

    auto* browserHzCombo = new QComboBox();
    browserHzCombo->addItem("60 Hz (Optimal — Lowest Latency)", 60);
    browserHzCombo->addItem("30 Hz (Balanced)", 30);
    browserHzCombo->addItem("24 Hz (Low CPU)", 24);
    browserHzCombo->addItem("15 Hz (Power Saver)", 15);
    if (m_browserCaptureFps >= 45) browserHzCombo->setCurrentIndex(0);
    else if (m_browserCaptureFps >= 28) browserHzCombo->setCurrentIndex(1);
    else if (m_browserCaptureFps >= 20) browserHzCombo->setCurrentIndex(2);
    else browserHzCombo->setCurrentIndex(3);
    browserHzCombo->setToolTip("Capture refresh rate for Browser Sources (VDO.Ninja, YouTube, web widgets). Higher Hz lowers delay; lower Hz reduces CPU usage.");

    auto* bitrateSpin = new QSpinBox();
    bitrateSpin->setRange(800, 20000);
    bitrateSpin->setSingleStep(250);
    bitrateSpin->setSuffix(" kbps");
    bitrateSpin->setValue(m_videoBitrateKbps);
    bitrateSpin->setToolTip("Type your exact desired YouTube / RTMP bitrate (e.g. 6000–9000 kbps for 1080p60)");

    auto* bitrateHint = new QLabel("YouTube recommended: 1080p60 = 6000–9000 kbps  •  1080p30 = 4500–6000 kbps  •  720p60 = 4500–6000 kbps");
    bitrateHint->setWordWrap(true);
    bitrateHint->setStyleSheet("color: #94A3B8; font-size: 10px;");

    auto* replaySpin = new QSpinBox();
    replaySpin->setRange(5, 60);
    replaySpin->setSuffix(" seconds");
    replaySpin->setValue(m_replayDurationSec);

    auto* dirRow = new QHBoxLayout();
    auto* dirEdit = new QLineEdit(QString::fromStdString(m_engine.recordingsDirectory()));
    auto* browseDirBtn = new QPushButton("Browse...");
    auto* openDirBtn = new QPushButton("Open");
    dirRow->addWidget(dirEdit, 1);
    dirRow->addWidget(browseDirBtn);
    dirRow->addWidget(openDirBtn);
    connect(browseDirBtn, &QPushButton::clicked, &dlg, [&dlg, dirEdit]() {
        const QString picked = QFileDialog::getExistingDirectory(
            &dlg, "Select Recordings & Replays Folder", dirEdit->text());
        if (!picked.isEmpty()) dirEdit->setText(picked);
    });
    connect(openDirBtn, &QPushButton::clicked, &dlg, [dirEdit]() {
        if (!dirEdit->text().trimmed().isEmpty()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(dirEdit->text().trimmed()));
        }
    });

    auto* encInfo = new QLabel(QString::fromStdString(m_engine.stats().activeVideoEncoder));
    encInfo->setStyleSheet("color: #10B981; font-weight: 700;");

    auto* appThemeCombo = new QComboBox();
    appThemeCombo->addItems({"Dark Mode (Studio)", "Light Mode"});
    appThemeCombo->setCurrentIndex(m_lightMode ? 1 : 0);

    vidForm->addRow("Output Resolution:", resCombo);
    vidForm->addRow("Frame Rate (FPS):", fpsCombo);
    vidForm->addRow("Browser Capture Rate:", browserHzCombo);
    vidForm->addRow("Video Bitrate (CBR):", bitrateSpin);
    vidForm->addRow("", bitrateHint);
    vidForm->addRow("Instant Replay Buffer:", replaySpin);
    vidForm->addRow("Recordings & Replays Folder:", dirRow);
    vidForm->addRow("App Appearance:", appThemeCombo);
    vidForm->addRow("Active Hardware Encoder:", encInfo);
    tabs->addTab(videoTab, "Video & Output");

    // ------------------------------------------------------------------
    // TAB 3: Audio (Mic Device, Headphone Monitor, DSP, Desktop Loopback)
    // ------------------------------------------------------------------
    auto* audioTab = new QWidget();
    auto* audForm = new QFormLayout(audioTab);

    auto* setMicCombo = new QComboBox();
    const auto inputDevs = cc::AudioEngine::enumerateInputDevices();
    const std::string curMicId = m_engine.audio().primaryInputDeviceId();
    int micIdx = 0;
    for (size_t i = 0; i < inputDevs.size(); ++i) {
        setMicCombo->addItem(QString::fromStdString(inputDevs[i].friendlyName), QString::fromStdString(inputDevs[i].id));
        if (!curMicId.empty() && inputDevs[i].id == curMicId) micIdx = static_cast<int>(i);
    }
    if (inputDevs.empty()) setMicCombo->addItem("Default Microphone", "");
    setMicCombo->setCurrentIndex(micIdx);

    auto* setMonCombo = new QComboBox();
    setMonCombo->addItem("System Default Speakers / Headphones", "");
    const auto outputDevs = cc::AudioEngine::enumerateOutputDevices();
    const std::string curMonId = m_engine.audio().monitorDeviceId();
    int monIdx = 0;
    for (size_t i = 0; i < outputDevs.size(); ++i) {
        setMonCombo->addItem(QString::fromStdString(outputDevs[i].friendlyName), QString::fromStdString(outputDevs[i].id));
        if (!curMonId.empty() && outputDevs[i].id == curMonId) monIdx = static_cast<int>(i) + 1;
    }
    setMonCombo->setCurrentIndex(monIdx);

    auto* setMonCheck = new QCheckBox("Hear microphone live in headphones / monitor device");
    setMonCheck->setChecked(m_monitorBtn ? m_monitorBtn->isChecked() : false);

    auto* setDelaySpin = new QSpinBox();
    setDelaySpin->setRange(0, 500);
    setDelaySpin->setSuffix(" ms");
    setDelaySpin->setValue(m_delaySpin ? m_delaySpin->value() : 0);

    auto* setHpfCheck = new QCheckBox("Wind High-Pass Filter (80 Hz)");
    setHpfCheck->setChecked(m_hpfCheck ? m_hpfCheck->isChecked() : true);
    auto* setGateCheck = new QCheckBox("Noise Gate (-42 dB)");
    setGateCheck->setChecked(m_gateCheck ? m_gateCheck->isChecked() : false);
    auto* setLimCheck = new QCheckBox("Compressor / Brickwall Limiter");
    setLimCheck->setChecked(m_limiterCheck ? m_limiterCheck->isChecked() : true);

    auto* setDeskCheck = new QCheckBox("Capture Desktop / Browser / Media Loopback Audio");
    setDeskCheck->setChecked(m_engine.audio().isDesktopAudioEnabled());

    auto* multiMicNote = new QLabel("Tip: For multiple microphones, connect a USB audio mixer and select it as your Primary Microphone.");
    multiMicNote->setWordWrap(true);
    multiMicNote->setStyleSheet("color: #94A3B8; font-size: 11px;");

    audForm->addRow("Primary Microphone / Mixer:", setMicCombo);
    audForm->addRow("Monitor Output Device:", setMonCombo);
    audForm->addRow("Live Monitoring:", setMonCheck);
    audForm->addRow("Audio Sync Delay:", setDelaySpin);
    audForm->addRow("DSP Filters:", setHpfCheck);
    audForm->addRow("", setGateCheck);
    audForm->addRow("", setLimCheck);
    audForm->addRow("Desktop Audio:", setDeskCheck);
    audForm->addRow("", multiMicNote);

    // Broadcast Stinger Sound Effects (SFX) Configuration
    auto* sfxSep = new QFrame();
    sfxSep->setFrameShape(QFrame::HLine);
    sfxSep->setStyleSheet("color: #334155;");
    audForm->addRow(sfxSep);

    auto* sfxEnableCheck = new QCheckBox("Enable Stinger & Event Sound Effects (mixed into stream + speakers)");
    sfxEnableCheck->setChecked(m_stingerSfxEnabled);
    audForm->addRow("Stinger SFX:", sfxEnableCheck);

    auto* sfxVolRow = new QHBoxLayout();
    auto* sfxVolSlider = new QSlider(Qt::Horizontal);
    sfxVolSlider->setRange(0, 150);
    sfxVolSlider->setValue(m_stingerSfxVolumePct);
    auto* sfxVolLbl = new QLabel(QString("%1%").arg(m_stingerSfxVolumePct));
    sfxVolLbl->setFixedWidth(40);
    connect(sfxVolSlider, &QSlider::valueChanged, &dlg, [sfxVolLbl](int v) {
        sfxVolLbl->setText(QString("%1%").arg(v));
    });
    sfxVolRow->addWidget(sfxVolSlider, 1);
    sfxVolRow->addWidget(sfxVolLbl);
    audForm->addRow("SFX Volume:", sfxVolRow);

    const QStringList sfxNames = {
        "None (Muted)",
        "Whoosh Sweep",
        "Electric Thunder",
        "Broadcast Chime",
        "Dramatic Drum Hit",
        "Laser Zip"
    };
    auto makeSfxRow = [&](const QString& label, int currentIdx) -> QComboBox* {
        auto* row = new QHBoxLayout();
        auto* combo = new QComboBox();
        combo->addItems(sfxNames);
        combo->setCurrentIndex(std::clamp(currentIdx, 0, 5));
        auto* testBtn = new QPushButton("▶ Test");
        testBtn->setFixedWidth(64);
        connect(testBtn, &QPushButton::clicked, &dlg, [this, combo, sfxVolSlider]() {
            const bool prevEn = m_engine.audio().isStingerSfxEnabled();
            const float prevVol = m_engine.audio().stingerSfxVolume();
            m_engine.audio().setStingerSfxEnabled(true);
            m_engine.audio().setStingerSfxVolume(static_cast<float>(sfxVolSlider->value()) / 100.0f);
            m_engine.audio().playStingerSfx(static_cast<cc::StingerSfx>(combo->currentIndex()));
            m_engine.audio().setStingerSfxEnabled(prevEn);
            m_engine.audio().setStingerSfxVolume(prevVol);
        });
        row->addWidget(combo, 1);
        row->addWidget(testBtn);
        audForm->addRow(label, row);
        return combo;
    };

    auto* sfxReplayCombo = makeSfxRow("Replay Splash SFX:", m_sfxReplay);
    auto* sfxLiveCombo   = makeSfxRow("Back to Live SFX:", m_sfxLive);
    auto* sfxReviewCombo = makeSfxRow("Review / DRS SFX:", m_sfxReview);
    auto* sfxFormatCombo = makeSfxRow("Format Stingers SFX:", m_sfxFormat);
    auto* sfxEventCombo  = makeSfxRow("SIX / Boundary SFX:", m_sfxEvent);

    tabs->addTab(audioTab, "Audio & SFX");

    // ------------------------------------------------------------------
    // TAB 3: Hotkeys (System-Wide Dynamic Keyboard Shortcuts)
    // ------------------------------------------------------------------
    auto* hkScroll = new QScrollArea();
    hkScroll->setWidgetResizable(true);
    hkScroll->setFrameShape(QFrame::NoFrame);
    auto* hkTab = new QWidget();
    auto* hkForm = new QFormLayout(hkTab);
    struct HkRow { QString key; QString label; QKeySequenceEdit* edit; };
    std::vector<HkRow> hkRows;

    auto addHkHeader = [&](const QString& title) {
        auto* hdr = new QLabel("<b>" + title + "</b>");
        hdr->setStyleSheet("color: #38BDF8; margin-top: 6px;");
        hkForm->addRow(hdr);
    };
    auto addHkRow = [&](const QString& key, const QString& label) {
        auto* row = new QHBoxLayout();
        auto* edit = new QKeySequenceEdit(QKeySequence(m_hotkeys.value(key)));
        auto* clrBtn = new QPushButton("✕");
        clrBtn->setFixedWidth(26);
        clrBtn->setToolTip("Clear shortcut");
        connect(clrBtn, &QPushButton::clicked, &dlg, [edit]() { edit->clear(); });
        row->addWidget(edit, 1);
        row->addWidget(clrBtn);
        hkForm->addRow(label + ":", row);
        hkRows.push_back({key, label, edit});
    };

    addHkHeader("Broadcast & Transitions");
    addHkRow("cut", "Cut Transition (Preview → Program)");
    addHkRow("fade", "Transition (Preview → Program)");
    addHkRow("studio_mode", "Toggle Studio Mode");
    addHkRow("stream", "Start / Stop Live Stream");
    addHkRow("record", "Start / Stop MKV Recording");
    addHkRow("save_replay", "Save Instant Replay Clip");
    addHkRow("play_replay", "Play / Stop On-Air Replay");
    addHkRow("fit_screen", "Fit Selected Source to Screen");
    addHkRow("center_screen", "Center Selected Source");

    addHkHeader("Events & Overlays");
    addHkRow("event_four", "Trigger FOUR! Overlay");
    addHkRow("event_six", "Trigger SIX! Overlay");
    addHkRow("event_wicket", "Trigger WICKET! Overlay");
    addHkRow("scorebar_show", "Show Score Bar");
    addHkRow("scorebar_hide", "Hide All Overlays");

    addHkHeader("Stingers & Format Transitions");
    addHkRow("stinger_replay", "Stinger: Replay Splash");
    addHkRow("stinger_live", "Stinger: Back to Live");
    addHkRow("stinger_review", "Stinger: Umpire Review / DRS");
    addHkRow("stinger_theme", "Stinger: Theme Wipe");
    addHkRow("stinger_t10", "Format Stinger: T10");
    addHkRow("stinger_t20", "Format Stinger: T20");
    addHkRow("stinger_lo", "Format Stinger: Limited Overs");
    addHkRow("stinger_test", "Format Stinger: Test Match");

    addHkHeader("Scenes (Switch Scene)");
    for (const auto& sc : m_engine.sceneGraph().scenes()) {
        addHkRow("scene:" + QString::fromStdString(sc.id), "Scene → " + QString::fromStdString(sc.name));
    }

    addHkHeader("Sources / Video Switcher (Switch Source)");
    for (const auto& src : m_engine.listSources()) {
        if (!src) continue;
        const std::string sid = src->id();
        if (sid.rfind("src_replay_", 0) == 0) continue;
        addHkRow("source:" + QString::fromStdString(sid), "Source → " + QString::fromStdString(src->name()));
    }

    hkScroll->setWidget(hkTab);
    tabs->addTab(hkScroll, "Hotkeys");

    // TAB 5: Error Log
    auto* logTab = new QWidget();
    auto* logL = new QVBoxLayout(logTab);
    logL->setContentsMargins(10, 10, 10, 10);
    logL->setSpacing(6);
    auto* logHdr = new QLabel("Runtime Warnings & Errors (latest 500 entries)");
    logHdr->setStyleSheet("color: #94A3B8; font-size: 11px; font-weight: 700;");
    auto* logView = new QPlainTextEdit();
    logView->setReadOnly(true);
    logView->setStyleSheet("QPlainTextEdit { background: #020617; color: #FCA5A5; font-family: Consolas, monospace; font-size: 11px; border: 1px solid #334155; border-radius: 4px; }");
    auto refreshLogView = [logView]() {
        QString text;
        {
            QMutexLocker lk(&g_errorLogMutex);
            text = g_errorLogEntries.isEmpty()
                ? QString("No warnings or errors recorded in this session.")
                : g_errorLogEntries.join("\n");
        }
        logView->setPlainText(text);
        logView->moveCursor(QTextCursor::End);
    };
    refreshLogView();
    auto* logBtnRow = new QHBoxLayout();
    auto* refreshLogBtn = new QPushButton("Refresh");
    auto* copyLogBtn = new QPushButton("Copy Log");
    auto* clearLogBtn = new QPushButton("Clear");
    logBtnRow->addWidget(refreshLogBtn);
    logBtnRow->addWidget(copyLogBtn);
    logBtnRow->addWidget(clearLogBtn);
    logBtnRow->addStretch();
    QObject::connect(refreshLogBtn, &QPushButton::clicked, logView, refreshLogView);
    QObject::connect(copyLogBtn, &QPushButton::clicked, logView, [logView]() {
        if (auto* cb = QGuiApplication::clipboard()) cb->setText(logView->toPlainText());
    });
    QObject::connect(clearLogBtn, &QPushButton::clicked, logView, [refreshLogView]() {
        {
            QMutexLocker lk(&g_errorLogMutex);
            g_errorLogEntries.clear();
        }
        refreshLogView();
    });
    logL->addWidget(logHdr);
    logL->addWidget(logView, 1);
    logL->addLayout(logBtnRow);
    tabs->addTab(logTab, "Error Log");

    root->addWidget(tabs, 1);

    auto* footer = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* saveBtn = new QPushButton("Save & Apply");
    saveBtn->setStyleSheet("background: #10B981; color: #022C22; font-weight: 700; padding: 8px 18px; border-radius: 5px;");
    footer->addStretch();
    footer->addWidget(cancelBtn);
    footer->addWidget(saveBtn);
    root->addLayout(footer);

    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        m_engine.setDestinations(dests);
        const bool hasSelectedYouTube = std::any_of(dests.begin(), dests.end(), [](const auto& d) {
            return d.id == "dest_youtube_scheduled";
        });
        if (!selectedYouTubeId.isEmpty() && hasSelectedYouTube && m_socialRightWidget) {
            m_socialRightWidget->setPlatformAndUrl("YouTube Live Chat",
                "https://www.youtube.com/live_chat?v=" + selectedYouTubeId + "&is_popout=1", true);
            if (m_socialRightDock) { m_socialRightDock->show(); m_socialRightDock->raise(); }
        }
        m_streamDelayEnabled = streamDelayCheck->isChecked();
        m_streamDelaySec = streamDelaySpin->value();
        m_engine.setStreamDelay(m_streamDelayEnabled, m_streamDelaySec);

        const QSize pickedRes = resCombo->currentData().toSize();
        const uint32_t newW = static_cast<uint32_t>(pickedRes.width());
        const uint32_t newH = static_cast<uint32_t>(pickedRes.height());
        const int newFps = fpsCombo->currentData().toInt();
        const int newKbps = bitrateSpin->value();
        if (newW != m_outputWidth || newH != m_outputHeight ||
            newFps != m_outputFps || newKbps != m_videoBitrateKbps) {
            applyOutputSettings(newW, newH, newFps, newKbps);
        }

        const int newBrowserHz = browserHzCombo->currentData().toInt();
        if (newBrowserHz != m_browserCaptureFps) {
            applyBrowserCaptureFps(newBrowserHz);
        }

        m_replayDurationSec = replaySpin->value();
        m_engine.setReplayBufferEnabled(true, m_replayDurationSec);
    m_engine.setStreamDelay(m_streamDelayEnabled, m_streamDelaySec);
        m_replayBtn->setText(QString("Save %1s").arg(m_replayDurationSec));

        const QString newDir = dirEdit->text().trimmed();
        if (!newDir.isEmpty() && newDir.toStdString() != m_engine.recordingsDirectory()) {
            m_engine.setRecordingsDirectory(newDir.toStdString());
            loadClipCompilations();
            refreshHighlightsList();
            refreshCompilationsMenu();
        }

        // Apply Audio tab settings
        const QString pickedMicId = setMicCombo->currentData().toString();
        const QString pickedMicName = setMicCombo->currentText();
        m_engine.audio().setPrimaryInputDevice(pickedMicId.toStdString(), pickedMicName.toStdString());
        if (m_micDeviceCombo) {
            for (int i = 0; i < m_micDeviceCombo->count(); ++i) {
                if (m_micDeviceCombo->itemData(i).toString() == pickedMicId) {
                    m_micDeviceCombo->blockSignals(true);
                    m_micDeviceCombo->setCurrentIndex(i);
                    m_micDeviceCombo->blockSignals(false);
                    break;
                }
            }
        }
        m_engine.audio().setMonitorDeviceId(setMonCombo->currentData().toString().toStdString());
        if (m_monitorBtn) m_monitorBtn->setChecked(setMonCheck->isChecked());
        m_engine.audio().setMonitorEnabled(setMonCheck->isChecked());
        if (m_delaySpin) m_delaySpin->setValue(setDelaySpin->value());
        if (m_hpfCheck) m_hpfCheck->setChecked(setHpfCheck->isChecked());
        if (m_gateCheck) m_gateCheck->setChecked(setGateCheck->isChecked());
        if (m_limiterCheck) m_limiterCheck->setChecked(setLimCheck->isChecked());
        m_engine.audio().setDesktopAudioEnabled(setDeskCheck->isChecked());

        // Apply Stinger SFX settings
        m_stingerSfxEnabled = sfxEnableCheck->isChecked();
        m_stingerSfxVolumePct = sfxVolSlider->value();
        m_sfxReplay = sfxReplayCombo->currentIndex();
        m_sfxLive   = sfxLiveCombo->currentIndex();
        m_sfxReview = sfxReviewCombo->currentIndex();
        m_sfxFormat = sfxFormatCombo->currentIndex();
        m_sfxEvent  = sfxEventCombo->currentIndex();
        m_engine.audio().setStingerSfxEnabled(m_stingerSfxEnabled);
        m_engine.audio().setStingerSfxVolume(static_cast<float>(m_stingerSfxVolumePct) / 100.0f);
        if (m_sfxMuteBtn) {
            m_sfxMuteBtn->blockSignals(true);
            m_sfxMuteBtn->setChecked(m_stingerSfxEnabled);
            m_sfxMuteBtn->setText(m_stingerSfxEnabled ? "🔊 SFX" : "🔇 SFX");
            m_sfxMuteBtn->blockSignals(false);
        }

        // Apply Light / Dark theme
        applyAppTheme(appThemeCombo->currentIndex() == 1);

        for (const auto& r : hkRows) {
            m_hotkeys[r.key] = r.edit->keySequence().toString();
        }
        rebuildShortcuts();
        saveStudioProfile();
        statusBar()->showMessage("Saved Stream, Output Quality, Stinger SFX, and Hotkey settings.", 4000);
    }
}

void MainWindow::rebuildShortcuts() {
    for (auto* sc : m_shortcuts) {
        delete sc;
    }
    m_shortcuts.clear();

    auto bind = [this](const QString& key, std::function<void()> fn) {
        const QString seq = m_hotkeys.value(key);
        if (seq.isEmpty()) return;
        auto* sc = new QShortcut(QKeySequence(seq), this);
        connect(sc, &QShortcut::activated, this, std::move(fn));
        m_shortcuts.push_back(sc);
    };

    bind("cut", [this]() {
        m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
        refreshScenesList();
        refreshSourcesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        scheduleProfileSave();
    });
    bind("fade", [this]() {
        m_engine.sceneGraph().triggerTransition(selectedTransitionType(), selectedTransitionDurationMs());
        refreshScenesList();
        refreshSourcesList();
        if (m_switcherWidget) m_switcherWidget->refreshNow();
        scheduleProfileSave();
    });
    bind("studio_mode", [this]() { setStudioMode(!m_studioMode, true); });
    bind("stream", [this]() { if (m_streamBtn) m_streamBtn->click(); });
    bind("record", [this]() { if (m_recordBtn) m_recordBtn->click(); });
    bind("save_replay", [this]() { if (m_replayBtn) m_replayBtn->click(); });
    bind("play_replay", [this]() { if (m_playReplayBtn) m_playReplayBtn->click(); });
    bind("event_four", [this]() { triggerBroadcastEvent("FOUR!", "#2563EB"); });
    bind("event_six", [this]() { triggerBroadcastEvent("MAXIMUM SIX!", "#7C3AED"); });
    bind("event_wicket", [this]() { triggerBroadcastEvent("WICKET!", "#DC2626"); });
    bind("scorebar_show", [this]() { triggerBroadcastView("Lower Third", "Score Bar"); });
    bind("scorebar_hide", [this]() { triggerBroadcastView("Hidden", "Hidden"); });
    bind("fit_screen", [this]() { fitSelectedToScreen(); });
    bind("center_screen", [this]() { centerSelectedOnScreen(); });

    // Stingers & Format Transitions
    bind("stinger_replay", [this]() {
        const float speed = selectedReplaySpeed();
        if (m_engine.isReplayOnAir()) {
            playSplashTransition(SplashType::ReplayIn, "INSTANT REPLAY",
                                 speed < 0.99f ? QString("SLOW-MO %1x").arg(speed, 0, 'g', 3) : QString("MATCH REPLAY"));
        } else {
            startReplayWithSplash({}, speed, false);
        }
    });
    bind("stinger_live", [this]() {
        if (m_engine.isReplayOnAir()) {
            stopReplayWithSplash();
        } else {
            playSplashTransition(SplashType::BackToLive, "BACK TO LIVE", "LIVE MATCH COVERAGE", [this]() {
                if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                    m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                    refreshScenesList();
                    refreshSourcesList();
                    if (m_switcherWidget) m_switcherWidget->refreshNow();
                }
            });
        }
    });
    bind("stinger_review", [this]() {
        playSplashTransition(SplashType::ReviewDRS, "UMPIRE REVIEW", "THIRD UMPIRE  •  DRS", [this]() {
            if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                refreshScenesList();
                refreshSourcesList();
                if (m_switcherWidget) m_switcherWidget->refreshNow();
            }
        });
    });
    bind("stinger_theme", [this]() {
        const QString themeName = m_themeCombo ? m_themeCombo->currentText().toUpper() : QString("CRICKETCORE");
        playSplashTransition(SplashType::ThemeStinger, "CRICKETCORE LIVE", themeName + "  •  BROADCAST", [this]() {
            m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
            refreshScenesList();
            refreshSourcesList();
            if (m_switcherWidget) m_switcherWidget->refreshNow();
        });
    });
    auto bindFmt = [&](const QString& key, SplashType sp, const QString& title, const QString& sub) {
        bind(key, [this, sp, title, sub]() {
            playSplashTransition(sp, title, sub, [this]() {
                if (m_engine.sceneGraph().previewSceneId() != m_engine.sceneGraph().programSceneId()) {
                    m_engine.sceneGraph().triggerTransition(cc::TransitionType::Cut, 0.0);
                    refreshScenesList();
                    refreshSourcesList();
                    if (m_switcherWidget) m_switcherWidget->refreshNow();
                }
            });
        });
    };
    bindFmt("stinger_t10",  SplashType::FormatT10,  "T10 CRICKET",   "10-OVER BLITZ  •  LIVE BROADCAST");
    bindFmt("stinger_t20",  SplashType::FormatT20,  "T20 CRICKET",   "TWENTY20  •  MAXIMUM ACTION");
    bindFmt("stinger_lo",   SplashType::FormatODI,  "LIMITED OVERS", "LIMITED OVERS CRICKET  •  LIVE COVERAGE");
    bindFmt("stinger_test", SplashType::FormatTest, "TEST MATCH",    "FIVE-DAY CRICKET  •  LIVE COVERAGE");

    // Dynamic hotkeys for every Scene (scene:<sceneId>) and every Source / Switcher tile (source:<sourceId>)
    for (auto it = m_hotkeys.constBegin(); it != m_hotkeys.constEnd(); ++it) {
        const QString& k = it.key();
        if (it.value().isEmpty()) continue;
        if (k.startsWith("scene:")) {
            const std::string sid = k.mid(6).toStdString();
            bind(k, [this, sid]() {
                if (m_studioMode) {
                    m_engine.sceneGraph().setPreviewScene(sid);
                } else {
                    m_engine.sceneGraph().setProgramScene(sid);
                    m_engine.sceneGraph().setPreviewScene(sid);
                }
                onSceneActivated(sid);
                refreshScenesList();
                refreshSourcesList();
                if (m_switcherWidget) m_switcherWidget->refreshNow();
                scheduleProfileSave();
            });
        } else if (k.startsWith("source:")) {
            const QString srcId = k.mid(7);
            bind(k, [this, srcId]() {
                const bool forceLive = (!m_studioMode) ||
                    (m_switcherWidget && m_switcherWidget->clickAction() != VideoSwitcherWidget::ClickAction::AutoStudio);
                const bool useTrans = (m_switcherWidget && m_switcherWidget->clickAction() == VideoSwitcherWidget::ClickAction::TransLive);
                switchToSourceFromSwitcher(srcId, forceLive, useTrans);
            });
        }
    }
}

void MainWindow::openCustomHeroDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("Commentator / Custom Hero Card");
    dlg.setMinimumWidth(440);
    auto* root = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout();

    auto* nameEdit = new QLineEdit(m_commName);
    nameEdit->setPlaceholderText("e.g. Ian Bishop, Chief Guest, Match MVP...");
    auto* roleEdit = new QLineEdit(m_commRole);
    roleEdit->setPlaceholderText("e.g. Lead Commentator, Tournament Director...");

    auto* imgRow = new QHBoxLayout();
    auto* imgEdit = new QLineEdit(m_commImage);
    imgEdit->setPlaceholderText("Optional photo URL or browse local image...");
    auto* browseBtn = new QPushButton("Browse...");
    auto* clearImgBtn = new QPushButton("Clear");
    imgRow->addWidget(imgEdit, 1);
    imgRow->addWidget(browseBtn);
    imgRow->addWidget(clearImgBtn);

    form->addRow("Name:", nameEdit);
    form->addRow("Role / Title:", roleEdit);
    form->addRow("Photo:", imgRow);
    root->addLayout(form);

    auto* btnRow = new QHBoxLayout();
    auto* hideBtn = new QPushButton("Back to Score Bar");
    auto* cancelBtn = new QPushButton("Cancel");
    auto* showBtn = new QPushButton("Show Live");
    showBtn->setStyleSheet("background: #10B981; color: #022C22; font-weight: 800; padding: 6px 16px; border-radius: 4px;");
    btnRow->addWidget(hideBtn);
    btnRow->addStretch();
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(showBtn);
    root->addLayout(btnRow);

    connect(browseBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString file = QFileDialog::getOpenFileName(
            &dlg, "Select Portrait / Logo Image", QString(),
            "Images (*.png *.jpg *.jpeg *.webp *.bmp);;All Files (*.*)");
        if (file.isEmpty()) return;
        QImage img(file);
        if (img.isNull()) {
            QMessageBox::warning(&dlg, "Invalid Image", "Could not load the selected image file.");
            return;
        }
        if (img.width() > 256 || img.height() > 256) {
            img = img.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        imgEdit->setText("data:image/png;base64," + QString::fromLatin1(bytes.toBase64()));
    });
    connect(clearImgBtn, &QPushButton::clicked, &dlg, [&]() { imgEdit->clear(); });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(hideBtn, &QPushButton::clicked, &dlg, [&]() {
        triggerBroadcastView("Lower Third", "Score Bar");
        dlg.reject();
    });
    connect(showBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        m_commName = nameEdit->text().trimmed();
        m_commRole = roleEdit->text().trimmed();
        m_commImage = imgEdit->text().trimmed();
        scheduleProfileSave();

        const QString label = m_commName.isEmpty() ? QString("Commentator Hero") : m_commName;
        if (m_activeOverlayLabel) m_activeOverlayLabel->setText("Overlay: " + label);
        m_overlayRenderer.setScoreBarVisible(true);
        m_overlayRenderer.setLowerThird(m_commName, m_commRole);
        pushOverlayToGpu();

        if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
            QJsonObject patch;
            patch["commName"] = m_commName;
            patch["commRole"] = m_commRole;
            patch["commImage"] = m_commImage;
            patch["currentView"] = "Commentator Hero";
            patch["activeGraphic"] = QJsonValue::Null;
            m_pb.patchMatchBroadcast(m_activeMatchId, patch);
            statusBar()->showMessage("Live Hero Card → " + label, 3500);
        } else {
            statusBar()->showMessage("Saved Hero Card (" + label + ") — sync a match & sign in to push live", 4000);
        }
    }
}

void MainWindow::openCustomTickerDialog() {
    bool ok = false;
    const QString msg = QInputDialog::getText(
        this, "Custom Ticker Banner",
        "Top broadcast banner text (leave blank to clear):",
        QLineEdit::Normal, m_customMessage, &ok);
    if (!ok) return;
    m_customMessage = msg.trimmed();
    scheduleProfileSave();

    if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
        QJsonObject patch;
        patch["customMessage"] = m_customMessage;
        m_pb.patchMatchBroadcast(m_activeMatchId, patch);
        statusBar()->showMessage(m_customMessage.isEmpty() ? "Cleared Custom Ticker" : ("Live Ticker → " + m_customMessage), 3500);
    } else {
        statusBar()->showMessage("Saved Custom Ticker — sync a match & sign in to push live", 3500);
    }
}

void MainWindow::openCustomImageDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("Custom Fullscreen Image Overlay");
    dlg.setMinimumWidth(440);
    auto* root = new QVBoxLayout(&dlg);
    auto* row = new QHBoxLayout();
    auto* urlEdit = new QLineEdit(m_customImageUrl);
    urlEdit->setPlaceholderText("Paste image URL or browse local image...");
    auto* browseBtn = new QPushButton("Browse...");
    row->addWidget(urlEdit, 1);
    row->addWidget(browseBtn);
    root->addLayout(row);

    auto* btns = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* showBtn = new QPushButton("Show Live");
    showBtn->setStyleSheet("background: #10B981; color: #022C22; font-weight: 800; padding: 6px 16px; border-radius: 4px;");
    btns->addStretch();
    btns->addWidget(cancelBtn);
    btns->addWidget(showBtn);
    root->addLayout(btns);

    connect(browseBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString file = QFileDialog::getOpenFileName(
            &dlg, "Select Overlay Image", QString(),
            "Images (*.png *.jpg *.jpeg *.webp *.bmp);;All Files (*.*)");
        if (file.isEmpty()) return;
        QImage img(file);
        if (img.isNull()) return;
        if (img.width() > 1280 || img.height() > 720) {
            img = img.scaled(1280, 720, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "JPEG", 85);
        urlEdit->setText("data:image/jpeg;base64," + QString::fromLatin1(bytes.toBase64()));
    });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(showBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        m_customImageUrl = urlEdit->text().trimmed();
        scheduleProfileSave();
        if (m_activeOverlayLabel) m_activeOverlayLabel->setText("Overlay: Custom Image");
        if (!m_activeMatchId.isEmpty() && m_pb.isAuthenticated()) {
            QJsonObject patch;
            patch["customImageUrl"] = m_customImageUrl;
            patch["currentView"] = "Custom Image";
            patch["activeGraphic"] = QJsonValue::Null;
            m_pb.patchMatchBroadcast(m_activeMatchId, patch);
            statusBar()->showMessage("Live Overlay → Custom Image", 3500);
        }
    }
}

void MainWindow::loadClipCompilations() {
    m_clipPlayerTags.clear();
    const QString path = QString::fromStdString(m_engine.recordingsDirectory()) + "/clip_compilations.json";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = root.begin(); it != root.end(); ++it) {
        QStringList tags;
        for (const auto& v : it.value().toArray()) {
            const QString s = v.toString().trimmed();
            if (!s.isEmpty() && !tags.contains(s)) tags.append(s);
        }
        if (!tags.isEmpty()) m_clipPlayerTags[it.key()] = tags;
    }
}

void MainWindow::saveClipCompilations() {
    QJsonObject root;
    for (auto it = m_clipPlayerTags.begin(); it != m_clipPlayerTags.end(); ++it) {
        if (it.value().isEmpty()) continue;
        QJsonArray arr;
        for (const QString& tag : it.value()) arr.append(tag);
        root[it.key()] = arr;
    }
    const QString path = QString::fromStdString(m_engine.recordingsDirectory()) + "/clip_compilations.json";
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
}

void MainWindow::selectActiveTagPlayer(const QString& playerName) {
    m_selectedTagPlayer = playerName.trimmed();
    const QString striker = m_liveStrikerName.isEmpty() ? QString("Batter 1") : m_liveStrikerName;
    const QString nonStriker = m_liveNonStrikerName.isEmpty() ? QString("Batter 2") : m_liveNonStrikerName;
    const QString bowler = m_liveBowlerName.isEmpty() ? QString("Bowler") : m_liveBowlerName;

    if (m_strikerTagBtn) m_strikerTagBtn->setChecked(!m_selectedTagPlayer.isEmpty() && m_selectedTagPlayer == striker);
    if (m_nonStrikerTagBtn) m_nonStrikerTagBtn->setChecked(!m_selectedTagPlayer.isEmpty() && m_selectedTagPlayer == nonStriker);
    if (m_bowlerTagBtn) m_bowlerTagBtn->setChecked(!m_selectedTagPlayer.isEmpty() && m_selectedTagPlayer == bowler);

    if (m_selectedTagPlayer.isEmpty()) {
        statusBar()->showMessage("Player clip tagging off.", 2000);
    } else {
        statusBar()->showMessage("Tagging Mode: Click any replay clip to add/remove for " + m_selectedTagPlayer, 4000);
    }
}

void MainWindow::toggleClipPlayerTag(const QString& clipPath, const QString& playerName) {
    if (clipPath.isEmpty() || playerName.trimmed().isEmpty()) return;
    const QString clean = playerName.trimmed();
    QStringList tags = m_clipPlayerTags.value(clipPath);
    bool added = false;
    if (tags.contains(clean)) {
        tags.removeAll(clean);
    } else {
        tags.append(clean);
        added = true;
    }
    if (tags.isEmpty()) m_clipPlayerTags.remove(clipPath);
    else m_clipPlayerTags[clipPath] = tags;

    saveClipCompilations();
    refreshHighlightsList();
    refreshCompilationsMenu();
    statusBar()->showMessage(
        added ? ("Tagged clip to " + clean + "'s compilation")
              : ("Removed clip from " + clean + "'s compilation"),
        3000);
}

void MainWindow::refreshCompilationsMenu() {
    if (!m_compilationsMenu) return;
    m_compilationsMenu->clear();

    // Group existing clip files by player name
    QMap<QString, QStringList> byPlayer;
    for (auto it = m_clipPlayerTags.begin(); it != m_clipPlayerTags.end(); ++it) {
        if (!QFileInfo::exists(it.key())) continue;
        for (const QString& player : it.value()) {
            byPlayer[player].append(it.key());
        }
    }

    if (byPlayer.isEmpty()) {
        auto* emptyAct = m_compilationsMenu->addAction("No tagged player clips yet");
        emptyAct->setEnabled(false);
    } else {
        for (auto it = byPlayer.begin(); it != byPlayer.end(); ++it) {
            const QString player = it.key();
            const QStringList clips = it.value();
            auto* sub = m_compilationsMenu->addMenu(QString("%1  (%2 %3)")
                                                        .arg(player)
                                                        .arg(clips.size())
                                                        .arg(clips.size() == 1 ? "clip" : "clips"));
            sub->setStyleSheet(m_compilationsMenu->styleSheet());

            auto* playAct = sub->addAction("▶ Play Compilation On-Air");
            connect(playAct, &QAction::triggered, this, [this, player, clips]() {
                std::vector<std::string> paths;
                paths.reserve(clips.size());
                for (const QString& c : clips) paths.push_back(c.toStdString());
                const float speed = selectedReplaySpeed();
                playSplashTransition(SplashType::ReplayIn, player.toUpper() + " HIGHLIGHTS",
                                     QString("%1 CLIPS  •  HIGHLIGHT REEL").arg(clips.size()),
                                     [this, paths, speed, player, clips]() {
                    std::string msg;
                    if (m_engine.playClipBatchOnAir(paths, speed, msg)) {
                        refreshScenesList();
                        m_overlayRenderer.setReplayBug(true, player.toUpper());
                        if (m_playReplayBtn) m_playReplayBtn->setText("Stop Replay");
                        statusBar()->showMessage(QString("Playing %1 compilation (%2 clips)").arg(player).arg(clips.size()), 5000);
                    } else {
                        statusBar()->showMessage(QString::fromStdString(msg), 4000);
                    }
                });
            });

            auto* exportCompAct = sub->addAction("🎬 Export Compilation Video (.mkv)...");
            connect(exportCompAct, &QAction::triggered, this, [this, player, clips]() {
                QString safePlayer = player;
                safePlayer.replace(QRegularExpression("[^a-zA-Z0-9_-]"), "_");
                const QString defaultFile = QString::fromStdString(m_engine.recordingsDirectory())
                    + "/compilation_" + safePlayer + "_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".mkv";
                const QString outPath = QFileDialog::getSaveFileName(
                    this, "Export Player Compilation", defaultFile, "Matroska Video (*.mkv)");
                if (outPath.isEmpty()) return;
                std::vector<std::string> paths;
                for (const QString& c : clips) paths.push_back(c.toStdString());
                std::string msg;
                if (m_engine.exportCompilationMkv(paths, outPath.toStdString(), msg)) {
                    statusBar()->showMessage(QString::fromStdString(msg), 6000);
                    QMessageBox::information(this, "Compilation Exported", QString::fromStdString(msg));
                } else {
                    QMessageBox::warning(this, "Export Failed", QString::fromStdString(msg));
                }
            });

            auto* clearAct = sub->addAction("Clear Player Tags");
            connect(clearAct, &QAction::triggered, this, [this, player]() {
                for (auto it2 = m_clipPlayerTags.begin(); it2 != m_clipPlayerTags.end();) {
                    it2.value().removeAll(player);
                    if (it2.value().isEmpty()) it2 = m_clipPlayerTags.erase(it2);
                    else ++it2;
                }
                saveClipCompilations();
                refreshHighlightsList();
                refreshCompilationsMenu();
                statusBar()->showMessage("Cleared compilation tags for " + player, 3000);
            });
        }
    }

    m_compilationsMenu->addSeparator();
    auto* tagOtherAct = m_compilationsMenu->addAction("Tag Selected Clip to Any Player...");
    connect(tagOtherAct, &QAction::triggered, this, [this]() {
        auto* cur = m_highlightsList ? m_highlightsList->currentItem() : nullptr;
        if (!cur) {
            QMessageBox::information(this, "Tag Clip", "Select a replay clip in the list first.");
            return;
        }
        const QString clipPath = cur->data(Qt::UserRole).toString();
        if (clipPath.isEmpty()) return;

        bool ok = false;
        QString picked;
        if (!m_allMatchPlayers.isEmpty()) {
            picked = QInputDialog::getItem(this, "Tag Clip to Player", "Select or enter player name:",
                                           m_allMatchPlayers, 0, true, &ok);
        } else {
            picked = QInputDialog::getText(this, "Tag Clip to Player", "Player name:",
                                           QLineEdit::Normal, m_selectedTagPlayer, &ok);
        }
        if (ok && !picked.trimmed().isEmpty()) {
            toggleClipPlayerTag(clipPath, picked.trimmed());
        }
    });

    if (m_compilationsBtn) {
        m_compilationsBtn->setText(byPlayer.isEmpty()
                                       ? QString("Compilations  ")
                                       : QString("Compilations (%1)  ").arg(byPlayer.size()));
    }
}

void MainWindow::resetDefaultLayout() {
    auto* scenesDock = findChild<QDockWidget*>("dock_scenes");
    auto* sourcesDock = findChild<QDockWidget*>("dock_sources");
    auto* matchDock = findChild<QDockWidget*>("dock_match");
    auto* audioDock = findChild<QDockWidget*>("dock_audio");
    auto* replayDock = findChild<QDockWidget*>("dock_replay");

    for (auto* dock : findChildren<QDockWidget*>()) {
        dock->setFloating(false);
        if (dock == m_previewDock && !m_studioMode) continue;
        dock->show();
    }

    if (m_switcherDock) addDockWidget(Qt::TopDockWidgetArea, m_switcherDock);
    if (m_socialLeftDock) addDockWidget(Qt::LeftDockWidgetArea, m_socialLeftDock);
    if (m_previewDock) {
        addDockWidget(Qt::LeftDockWidgetArea, m_previewDock);
        if (m_socialLeftDock) splitDockWidget(m_socialLeftDock, m_previewDock, Qt::Horizontal);
    }
    if (m_transitionsDock) {
        addDockWidget(Qt::LeftDockWidgetArea, m_transitionsDock);
        if (m_previewDock) splitDockWidget(m_previewDock, m_transitionsDock, Qt::Horizontal);
    }
    if (m_stingersDock) {
        addDockWidget(Qt::LeftDockWidgetArea, m_stingersDock);
        if (m_transitionsDock) splitDockWidget(m_transitionsDock, m_stingersDock, Qt::Vertical);
    }
    if (m_socialRightDock) addDockWidget(Qt::RightDockWidgetArea, m_socialRightDock);

    if (scenesDock) addDockWidget(Qt::BottomDockWidgetArea, scenesDock);
    if (sourcesDock) {
        addDockWidget(Qt::BottomDockWidgetArea, sourcesDock);
        if (scenesDock) splitDockWidget(scenesDock, sourcesDock, Qt::Horizontal);
    }
    if (matchDock) {
        addDockWidget(Qt::BottomDockWidgetArea, matchDock);
        if (sourcesDock) splitDockWidget(sourcesDock, matchDock, Qt::Horizontal);
    }
    if (audioDock) {
        addDockWidget(Qt::BottomDockWidgetArea, audioDock);
        if (matchDock) splitDockWidget(matchDock, audioDock, Qt::Horizontal);
    }
    if (replayDock) {
        addDockWidget(Qt::BottomDockWidgetArea, replayDock);
        if (audioDock) splitDockWidget(audioDock, replayDock, Qt::Horizontal);
    }

    if (m_socialLeftDock && m_previewDock && m_transitionsDock) {
        resizeDocks({m_socialLeftDock, m_previewDock, m_transitionsDock}, {220, 340, 118}, Qt::Horizontal);
    }
    if (m_transitionsDock && m_stingersDock) {
        resizeDocks({m_transitionsDock, m_stingersDock}, {210, 260}, Qt::Vertical);
    }
    if (m_socialRightDock) resizeDocks({m_socialRightDock}, {220}, Qt::Horizontal);
    if (m_switcherDock) resizeDocks({m_switcherDock}, {132}, Qt::Vertical);
    if (scenesDock && sourcesDock && matchDock && audioDock && replayDock) {
        resizeDocks({scenesDock, sourcesDock, matchDock, audioDock, replayDock}, {165, 225, 340, 290, 260}, Qt::Horizontal);
    }

    scheduleProfileSave();
    statusBar()->showMessage("Restored default broadcast control-room layout.", 3000);
}

void MainWindow::showStudioTour() {
    struct TourStep {
        QString title;
        QString body;
    };
    const std::vector<TourStep> steps = {
        {
            "1. Welcome to CricketCore Desktop Pro",
            "<p>This quick tour walks you through every dock in your broadcast control room.</p>"
            "<p><b>Managing Docks:</b></p>"
            "<ul>"
            "<li><b>Close any dock:</b> Click the <b>×</b> button in the top-right corner of its title bar.</li>"
            "<li><b>Move or undock:</b> Drag a dock's title bar to snap it to another edge or float it on a second monitor.</li>"
            "<li><b>Restore closed docks:</b> Open the <b>View</b> menu and check the dock name, click <b>View → Show All Panels</b>, or click <b>View / Help → Reset Default Layout</b>.</li>"
            "</ul>"
        },
        {
            "2. Video Switcher & Preview / Program Monitors",
            "<ul>"
            "<li><b>Video Switcher (Top):</b> Click any camera or scene tile to stage it in Preview (or cut live). Toggle <b>Snaps</b> (low CPU) or <b>Live</b> previews.</li>"
            "<li><b>Preview (Staged) &amp; Program (Live):</b> Stage scenes in Preview before cutting them to Program.</li>"
            "<li><b>OBS-Style Zoom &amp; Pan:</b> Use the <b>− / Fit / +</b> buttons in each monitor header, or hold <b>Ctrl + Mouse Wheel</b> to zoom (50%–400%) and <b>Middle-Click Drag</b> to pan.</li>"
            "</ul>"
        },
        {
            "3. Transitions, Fade-to-Black (FTB) & Stingers",
            "<ul>"
            "<li><b>Transitions Dock:</b> Use <b>CUT →</b> for instant cuts, <b>TRANS →</b> for animated transitions (Fade, Slide, Zoom, Dip Black), and the <b>FTB</b> slider/button to smoothly fade Program to black.</li>"
            "<li><b>Stingers &amp; SFX Dock:</b> Trigger animated Replay, Live, Review/DRS, Theme, and Format stingers with optional sound effects (<b>SFX</b>).</li>"
            "</ul>"
        },
        {
            "4. Scenes & Sources",
            "<ul>"
            "<li><b>Scenes (Bottom Left):</b> Create and switch between broadcast layouts (Main Broadcast, Instant Replay, Be Right Back, Camera Angles).</li>"
            "<li><b>Sources:</b> Add cameras, phone cameras, screen captures, videos, images, and browser overlays. Drag sources directly on the Preview canvas to reposition or resize.</li>"
            "</ul>"
        },
        {
            "5. Match Sync & Broadcast Overlays",
            "<ul>"
            "<li>Connect a live CricketCore match to drive automated <b>Score Bars</b>, <b>4 / 6 / Wicket</b> event graphics, scorecards, analytics charts, and sponsor banners.</li>"
            "<li>Use <b>Manual</b>, <b>Auto</b>, or <b>Auto + Cards</b> modes to control how much automation runs during live play.</li>"
            "</ul>"
        },
        {
            "6. Audio Mixer & Instant Replay",
            "<ul>"
            "<li><b>Audio Mixer:</b> Control Mic, Desktop, Phone, and Media audio levels, filters (HPF, Gate, Limiter), and Mute states — <b>muted sources are remembered across restarts</b>.</li>"
            "<li><b>Instant Replay:</b> Save the last 20s clip, scrub/trim with <b>Mark In</b>, adjust slow-motion live with the <b>speed slider (0.25x–2.00x)</b>, and step frame-by-frame with <b>◀|</b> and <b>|▶</b>.</li>"
            "</ul>"
        },
        {
            "7. Social Panels, Settings & Online Docs",
            "<ul>"
            "<li><b>Social Dashboard &amp; Live Chat:</b> Embedded YouTube Studio, Facebook Live, and CricketCore Match views. CricketCore views log in automatically with your profile; YouTube Studio stays signed in per profile.</li>"
            "<li><b>Settings → Error Log:</b> View, copy, or clear runtime warnings and errors anytime.</li>"
            "<li><b>Need more help?</b> Open <b>Help → Online Documentation &amp; User Guide</b> (<a href=\"https://cricketcore.pro/docs\">cricketcore.pro/docs</a>) for full guides and release notes.</li>"
            "</ul>"
        }
    };

    QDialog dlg(this);
    dlg.setWindowTitle("CricketCore Desktop Pro — Quick Studio Tour");
    dlg.setMinimumSize(560, 360);
    dlg.setStyleSheet(
        "QDialog { background: #0F172A; color: #F8FAFC; }"
        "QLabel { color: #E2E8F0; }"
        "QPushButton { background: #1E293B; color: #F8FAFC; font-weight: 700; padding: 6px 14px; border: 1px solid #334155; border-radius: 5px; }"
        "QPushButton:hover { background: #334155; }");

    auto* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(10);

    auto* stepLbl = new QLabel();
    stepLbl->setStyleSheet("color: #38BDF8; font-size: 11px; font-weight: 800; letter-spacing: 0.8px;");
    auto* titleLbl = new QLabel();
    titleLbl->setStyleSheet("color: #F8FAFC; font-size: 16px; font-weight: 800;");
    auto* bodyLbl = new QLabel();
    bodyLbl->setWordWrap(true);
    bodyLbl->setOpenExternalLinks(true);
    bodyLbl->setTextFormat(Qt::RichText);
    bodyLbl->setStyleSheet("color: #CBD5E1; font-size: 12px; line-height: 1.45;");

    layout->addWidget(stepLbl);
    layout->addWidget(titleLbl);
    layout->addWidget(bodyLbl, 1);

    auto* navRow = new QHBoxLayout();
    auto* docsBtn = new QPushButton("Open Online Docs");
    auto* prevBtn = new QPushButton("← Previous");
    auto* nextBtn = new QPushButton("Next →");
    nextBtn->setStyleSheet("QPushButton { background: #059669; color: #FFFFFF; font-weight: 800; padding: 6px 16px; border: none; border-radius: 5px; }"
                           "QPushButton:hover { background: #10B981; }");
    navRow->addWidget(docsBtn);
    navRow->addStretch();
    navRow->addWidget(prevBtn);
    navRow->addWidget(nextBtn);
    layout->addLayout(navRow);

    int idx = 0;
    auto renderStep = [&]() {
        stepLbl->setText(QString("STEP %1 OF %2").arg(idx + 1).arg(steps.size()));
        titleLbl->setText(steps[idx].title);
        bodyLbl->setText(steps[idx].body);
        prevBtn->setEnabled(idx > 0);
        nextBtn->setText(idx + 1 >= static_cast<int>(steps.size()) ? "Finish Tour" : "Next →");
    };
    renderStep();

    connect(docsBtn, &QPushButton::clicked, &dlg, []() {
        QDesktopServices::openUrl(QUrl("https://cricketcore.pro/docs"));
    });
    connect(prevBtn, &QPushButton::clicked, &dlg, [&]() {
        if (idx > 0) { --idx; renderStep(); }
    });
    connect(nextBtn, &QPushButton::clicked, &dlg, [&]() {
        if (idx + 1 < static_cast<int>(steps.size())) {
            ++idx;
            renderStep();
        } else {
            dlg.accept();
        }
    });

    dlg.exec();
    m_hasCompletedTour = true;
    scheduleProfileSave();
}
