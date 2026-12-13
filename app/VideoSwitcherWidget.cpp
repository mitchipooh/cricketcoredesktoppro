#include "VideoSwitcherWidget.h"

#include "cc/SceneGraph.h"
#include "cc/VideoSource.h"

#include <QFont>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QShowEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <unordered_set>

namespace {

constexpr int kDefaultThumbW = 160;
constexpr int kDefaultThumbH = 90;
constexpr int kLiveModeIntervalMs = 125; // ~8 FPS low-res preview (minimal CPU)

QString kindTagForSource(cc::SourceKind kind, const std::string& id) {
    if (id.rfind("phone_", 0) == 0) return "PHONE";
    if (id.rfind("slate_", 0) == 0) return "SLATE";
    if (id.rfind("web_", 0) == 0 || id.rfind("browser_", 0) == 0) return "WEB";
    switch (kind) {
    case cc::SourceKind::CameraMediaFoundation: return "CAM";
    case cc::SourceKind::MobileWebRTC: return "WEB";
    case cc::SourceKind::NetworkStream: return "NET";
    case cc::SourceKind::ScreenCapture: return "SCR";
    case cc::SourceKind::ImageFile: return "MEDIA";
    case cc::SourceKind::ColorBars:
    case cc::SourceKind::SolidColor: return "TEST";
    default: return "SRC";
    }
}

} // namespace

SwitcherTile::SwitcherTile(const QString& sourceId, const QString& title, const QString& kindTag, QWidget* parent)
    : QWidget(parent), m_sourceId(sourceId), m_title(title), m_kindTag(kindTag) {
    setThumbSize(kDefaultThumbW, kDefaultThumbH);
    setCursor(Qt::PointingHandCursor);
    setToolTip(title + " — Click to switch");
}

void SwitcherTile::setThumbSize(int thumbW, int thumbH) {
    m_thumbW = std::clamp(thumbW, 96, 224);
    m_thumbH = std::clamp(thumbH, 54, 126);
    setFixedSize(m_thumbW + 8, m_thumbH + 24);
    update();
}

void SwitcherTile::setTitle(const QString& title) {
    if (m_title != title) {
        m_title = title;
        setToolTip(title + " — Click to switch");
        update();
    }
}

void SwitcherTile::setThumbnail(const QPixmap& pix) {
    m_thumb = pix;
    update();
}

void SwitcherTile::setTallyState(bool isLive, bool isPreview) {
    if (m_isLive != isLive || m_isPreview != isPreview) {
        m_isLive = isLive;
        m_isPreview = isPreview;
        update();
    }
}

void SwitcherTile::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRect outer = rect().adjusted(1, 1, -1, -1);
    const QRect thumbRect(4, 4, m_thumbW, m_thumbH);

    // Card background
    QPainterPath cardPath;
    cardPath.addRoundedRect(outer, 6, 6);
    p.fillPath(cardPath, QColor("#0F172A"));

    // Thumbnail area
    p.save();
    QPainterPath thumbClip;
    thumbClip.addRoundedRect(thumbRect, 4, 4);
    p.setClipPath(thumbClip);
    if (!m_thumb.isNull()) {
        p.drawPixmap(thumbRect, m_thumb);
    } else {
        p.fillRect(thumbRect, QColor("#0B1120"));
        p.setPen(QColor("#64748B"));
        p.setFont(QFont("Segoe UI", 8, QFont::Bold));
        p.drawText(thumbRect, Qt::AlignCenter, "WAITING");
    }

    // Top-left kind pill
    const QRect kindRect(thumbRect.left() + 3, thumbRect.top() + 3, 40, 14);
    QPainterPath kp;
    kp.addRoundedRect(kindRect, 3, 3);
    p.fillPath(kp, QColor(2, 6, 23, 195));
    p.setPen(QColor("#CBD5E1"));
    p.setFont(QFont("Segoe UI", 7, QFont::Bold));
    p.drawText(kindRect, Qt::AlignCenter, m_kindTag);

    // Top-right LIVE / PVW tally pill
    if (m_isLive || m_isPreview) {
        const QRect tallyRect(thumbRect.right() - 38, thumbRect.top() + 3, 35, 14);
        QPainterPath tp;
        tp.addRoundedRect(tallyRect, 3, 3);
        p.fillPath(tp, m_isLive ? QColor("#DC2626") : QColor("#0284C7"));
        p.setPen(Qt::white);
        p.setFont(QFont("Segoe UI", 7, QFont::Black));
        p.drawText(tallyRect, Qt::AlignCenter, m_isLive ? "LIVE" : "PVW");
    }
    p.restore();

    // Bottom title bar
    const QRect labelRect(6, thumbRect.bottom() + 2, width() - 12, 16);
    p.setPen(m_isLive ? QColor("#FCA5A5") : (m_isPreview ? QColor("#7DD3FC") : QColor("#E2E8F0")));
    p.setFont(QFont("Segoe UI", 8, m_isLive ? QFont::Bold : QFont::DemiBold));
    const QString elided = p.fontMetrics().elidedText(m_title, Qt::ElideRight, labelRect.width());
    p.drawText(labelRect, Qt::AlignVCenter | Qt::AlignLeft, elided);

    // Tally / hover border
    QColor borderCol("#334155");
    qreal borderW = 1.2;
    if (m_isLive) {
        borderCol = QColor("#EF4444");
        borderW = 2.4;
    } else if (m_isPreview) {
        borderCol = QColor("#38BDF8");
        borderW = 2.0;
    } else if (m_hovered) {
        borderCol = QColor("#10B981");
        borderW = 1.8;
    }
    p.setPen(QPen(borderCol, borderW));
    p.setBrush(Qt::NoBrush);
    p.drawPath(cardPath);
}

void SwitcherTile::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit clicked(m_sourceId);
    }
    QWidget::mousePressEvent(event);
}

void SwitcherTile::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit doubleClicked(m_sourceId);
    }
    QWidget::mouseDoubleClickEvent(event);
}

void SwitcherTile::enterEvent(QEnterEvent* event) {
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void SwitcherTile::leaveEvent(QEvent* event) {
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

// ============================================================================
// VideoSwitcherWidget
// ============================================================================

VideoSwitcherWidget::VideoSwitcherWidget(cc::BroadcastEngine* engine, QWidget* parent)
    : QWidget(parent), m_engine(engine) {
    setMinimumSize(132, 92);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(4);

    // Responsive control bar: single row when horizontal, stacked 2 compact rows when vertical
    m_controlsOuter = new QBoxLayout(QBoxLayout::LeftToRight);
    m_controlsOuter->setContentsMargins(0, 0, 0, 0);
    m_controlsOuter->setSpacing(4);

    auto* row1 = new QHBoxLayout();
    row1->setContentsMargins(0, 0, 0, 0);
    row1->setSpacing(4);

    const QString modeBtnStyle =
        "QPushButton { background: #1E293B; color: #CBD5E1; font-weight: 700; font-size: 10px; "
        "padding: 2px 6px; border-radius: 4px; border: 1px solid #334155; }"
        "QPushButton:checked { background: #0F766E; color: #FFFFFF; border-color: #14B8A6; }"
        "QPushButton:hover { background: #334155; }";

    m_snapsBtn = new QPushButton("Snaps");
    m_snapsBtn->setCheckable(true);
    m_snapsBtn->setChecked(true);
    m_snapsBtn->setStyleSheet(modeBtnStyle);
    m_snapsBtn->setToolTip("Low-overhead periodic snapshots (recommended for zero performance impact)");

    m_liveBtn = new QPushButton("Live");
    m_liveBtn->setCheckable(true);
    m_liveBtn->setChecked(false);
    m_liveBtn->setStyleSheet(modeBtnStyle);
    m_liveBtn->setToolTip("Smooth low-resolution (~8 FPS) live multiview preview");

    m_intervalSpin = new QDoubleSpinBox();
    m_intervalSpin->setRange(0.2, 10.0);
    m_intervalSpin->setSingleStep(0.2);
    m_intervalSpin->setDecimals(1);
    m_intervalSpin->setValue(m_snapIntervalSec);
    m_intervalSpin->setSuffix("s");
    m_intervalSpin->setMaximumWidth(58);
    m_intervalSpin->setToolTip("Time between snapshots in Snaps mode (0.2s – 10.0s)");

    auto* snapNowBtn = new QPushButton("↻");
    snapNowBtn->setFixedWidth(24);
    snapNowBtn->setToolTip("Refresh thumbnails now");
    snapNowBtn->setStyleSheet("QPushButton { background: #1E293B; color: #E2E8F0; font-weight: 700; border-radius: 4px; border: 1px solid #334155; }"
                              "QPushButton:hover { background: #334155; }");

    row1->addWidget(m_snapsBtn);
    row1->addWidget(m_liveBtn);
    row1->addWidget(m_intervalSpin);
    row1->addWidget(snapNowBtn);

    auto* row2 = new QHBoxLayout();
    row2->setContentsMargins(0, 0, 0, 0);
    row2->setSpacing(4);

    m_clickActionCombo = new QComboBox();
    m_clickActionCombo->addItems({"Auto (Studio)", "Cut Live", "Trans Live"});
    m_clickActionCombo->setMaximumWidth(124);
    m_clickActionCombo->setToolTip(
        "Auto (Studio): click stages Preview (double-click cuts Live); when Studio Mode is OFF, single-click cuts Live.\n"
        "Cut Live / Trans Live: single-click switches Live immediately.");

    m_statusLabel = new QLabel("0 src • 1.0s");
    m_statusLabel->setStyleSheet("color: #64748B; font-size: 10px;");

    row2->addWidget(m_clickActionCombo);
    row2->addWidget(m_statusLabel, 1);

    m_controlsOuter->addLayout(row1);
    m_controlsOuter->addLayout(row2, 1);
    root->addLayout(m_controlsOuter);

    // Scrollable adaptive thumbnail container (horizontal strip OR vertical stack)
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet("QScrollArea { background: transparent; }");

    m_stripContainer = new QWidget(m_scroll);
    m_stripContainer->setStyleSheet("background: transparent;");
    m_stripLayout = new QBoxLayout(QBoxLayout::LeftToRight, m_stripContainer);
    m_stripLayout->setContentsMargins(2, 2, 2, 2);
    m_stripLayout->setSpacing(6);
    m_stripLayout->addStretch();
    m_scroll->setWidget(m_stripContainer);
    root->addWidget(m_scroll, 1);

    connect(m_snapsBtn, &QPushButton::clicked, this, [this]() {
        setLiveMode(false, true);
    });
    connect(m_liveBtn, &QPushButton::clicked, this, [this]() {
        setLiveMode(true, true);
    });
    connect(m_intervalSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double val) {
        setSnapIntervalSec(val, true);
    });
    connect(snapNowBtn, &QPushButton::clicked, this, [this]() {
        m_lastRevisions.clear();
        sampleSourcesTick();
    });

    connect(&m_timer, &QTimer::timeout, this, &VideoSwitcherWidget::sampleSourcesTick);
    updateTimerInterval();
}

VideoSwitcherWidget::ClickAction VideoSwitcherWidget::clickAction() const {
    if (!m_clickActionCombo) return ClickAction::AutoStudio;
    return static_cast<ClickAction>(std::clamp(m_clickActionCombo->currentIndex(), 0, 2));
}

void VideoSwitcherWidget::setLiveMode(bool live, bool emitChange) {
    m_liveMode = live;
    if (m_snapsBtn) {
        m_snapsBtn->blockSignals(true);
        m_snapsBtn->setChecked(!live);
        m_snapsBtn->blockSignals(false);
    }
    if (m_liveBtn) {
        m_liveBtn->blockSignals(true);
        m_liveBtn->setChecked(live);
        m_liveBtn->blockSignals(false);
    }
    if (m_intervalSpin) {
        m_intervalSpin->setEnabled(!live);
    }
    updateTimerInterval();
    if (isVisible()) {
        sampleSourcesTick();
    }
    if (emitChange) emit settingsChanged();
}

void VideoSwitcherWidget::setSnapIntervalSec(double seconds, bool emitChange) {
    m_snapIntervalSec = std::clamp(seconds, 0.2, 10.0);
    if (m_intervalSpin) {
        m_intervalSpin->blockSignals(true);
        m_intervalSpin->setValue(m_snapIntervalSec);
        m_intervalSpin->blockSignals(false);
    }
    updateTimerInterval();
    if (emitChange) emit settingsChanged();
}

void VideoSwitcherWidget::setOrientationHint(Qt::Orientation orientation) {
    m_hasDockOrientationHint = true;
    m_orientation = orientation;
    updateResponsiveLayout();
}

void VideoSwitcherWidget::setSourceFilter(
    std::function<bool(const std::string& sourceId, bool usedInAnyScene)> filter) {
    m_sourceFilter = std::move(filter);
    refreshNow();
}

void VideoSwitcherWidget::refreshNow() {
    if (isVisible()) {
        sampleSourcesTick();
    }
}

void VideoSwitcherWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateResponsiveLayout();
    updateTimerInterval();
    if (!m_timer.isActive()) {
        m_timer.start();
    }
    sampleSourcesTick();
}

void VideoSwitcherWidget::hideEvent(QHideEvent* event) {
    // Pause completely when hidden/closed so zero CPU is used
    m_timer.stop();
    QWidget::hideEvent(event);
}

void VideoSwitcherWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void VideoSwitcherWidget::updateResponsiveLayout() {
    const int w = width();
    const int h = height();
    if (w < 40 || h < 40) return;

    // Determine best orientation from geometry (with dock area hint when nearly square)
    Qt::Orientation nextOrient = m_orientation;
    if (h > w * 1.10) {
        nextOrient = Qt::Vertical;
    } else if (w > h * 1.25) {
        nextOrient = Qt::Horizontal;
    } else if (!m_hasDockOrientationHint) {
        nextOrient = (h > w) ? Qt::Vertical : Qt::Horizontal;
    }

    m_orientation = nextOrient;
    const bool vertical = (m_orientation == Qt::Vertical);

    if (m_controlsOuter) {
        m_controlsOuter->setDirection((vertical || w < 380) ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    }

    if (m_stripLayout) {
        m_stripLayout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        m_stripLayout->setAlignment(vertical ? (Qt::AlignTop | Qt::AlignHCenter) : (Qt::AlignLeft | Qt::AlignVCenter));
    }

    if (m_scroll) {
        if (vertical) {
            m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        } else {
            m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
    }

    // Dynamically size 16:9 thumbnails for best fit without horizontal overflow
    int targetW = kDefaultThumbW;
    if (vertical) {
        const int availW = std::max(104, w - 34);
        targetW = std::clamp(availW, 104, 200);
    } else {
        const int availH = std::max(58, h - (w < 380 ? 86 : 60));
        const int byH = static_cast<int>(availH * 16.0 / 9.0);
        targetW = std::clamp(byH, 104, 176);
    }
    const int targetH = std::max(54, static_cast<int>(targetW * 9.0 / 16.0 + 0.5));

    if (std::abs(targetW - m_curThumbW) >= 4 || std::abs(targetH - m_curThumbH) >= 3) {
        m_curThumbW = targetW;
        m_curThumbH = targetH;
        for (auto* tile : m_tiles) {
            if (tile) tile->setThumbSize(m_curThumbW, m_curThumbH);
        }
    }
}

void VideoSwitcherWidget::updateTimerInterval() {
    const int ms = m_liveMode
        ? kLiveModeIntervalMs
        : std::clamp(static_cast<int>(m_snapIntervalSec * 1000.0 + 0.5), 200, 10000);
    m_timer.setInterval(ms);
}

void VideoSwitcherWidget::rebuildTilesIfNeeded(const std::vector<std::shared_ptr<cc::IVideoSource>>& activeSources) {
    QStringList desiredOrder;
    desiredOrder.reserve(static_cast<int>(activeSources.size()));
    for (const auto& s : activeSources) {
        desiredOrder.push_back(QString::fromStdString(s->id()));
    }

    if (desiredOrder == m_tileOrder) {
        for (const auto& s : activeSources) {
            const QString id = QString::fromStdString(s->id());
            if (auto* tile = m_tiles.value(id, nullptr)) {
                tile->setTitle(QString::fromStdString(s->name()));
            }
        }
        return;
    }

    // Remove stale tiles
    for (auto it = m_tiles.begin(); it != m_tiles.end(); ) {
        if (!desiredOrder.contains(it.key())) {
            SwitcherTile* tile = it.value();
            m_stripLayout->removeWidget(tile);
            tile->deleteLater();
            m_lastRevisions.remove(it.key());
            it = m_tiles.erase(it);
        } else {
            ++it;
        }
    }

    // Add missing tiles before the trailing stretch
    for (const auto& s : activeSources) {
        const QString id = QString::fromStdString(s->id());
        if (m_tiles.contains(id)) continue;
        auto* tile = new SwitcherTile(
            id,
            QString::fromStdString(s->name()),
            kindTagForSource(s->kind(), s->id()),
            m_stripContainer);
        tile->setThumbSize(m_curThumbW, m_curThumbH);
        connect(tile, &SwitcherTile::clicked, this, [this](const QString& srcId) {
            const auto act = clickAction();
            const bool forceLive = (act != ClickAction::AutoStudio);
            const bool useTrans = (act == ClickAction::TransLive);
            emit sourceClicked(srcId, forceLive, useTrans);
        });
        connect(tile, &SwitcherTile::doubleClicked, this, [this](const QString& srcId) {
            emit sourceClicked(srcId, true, false);
        });
        const int insertIdx = std::max(0, m_stripLayout->count() - 1);
        m_stripLayout->insertWidget(insertIdx, tile);
        m_tiles.insert(id, tile);
    }

    m_tileOrder = desiredOrder;
}

void VideoSwitcherWidget::sampleSourcesTick() {
    if (!m_engine || !isVisible()) return;

    // Gather live & preview tally sets from SceneGraph
    std::unordered_set<std::string> liveSrcIds;
    std::unordered_set<std::string> previewSrcIds;
    std::unordered_set<std::string> usedInAnyScene;

    if (auto prog = m_engine->sceneGraph().getProgramSceneCopy()) {
        for (const auto& it : prog->items) {
            if (it.visible) liveSrcIds.insert(it.sourceId);
        }
    }
    const std::string prevId = m_engine->sceneGraph().previewSceneId();
    if (auto prev = m_engine->sceneGraph().getSceneCopy(prevId)) {
        for (const auto& it : prev->items) {
            if (it.visible) previewSrcIds.insert(it.sourceId);
        }
    }
    for (const auto& sc : m_engine->sceneGraph().scenes()) {
        if (sc.name == "Instant Replay") continue;
        for (const auto& it : sc.items) {
            if (it.visible) usedInAnyScene.insert(it.sourceId);
        }
    }

    // Filter to live/usable video sources (skip internal replay temp source and unused built-in slates)
    const auto allSources = m_engine->listSources();
    std::vector<std::shared_ptr<cc::IVideoSource>> switcherSources;
    switcherSources.reserve(allSources.size());
    for (const auto& src : allSources) {
        if (!src) continue;
        const std::string id = src->id();
        if (id == "src_replay_active" || id == "src_replay_preview") continue;
        const bool isUsed = usedInAnyScene.count(id) > 0;
        if (m_sourceFilter) {
            if (!m_sourceFilter(id, isUsed)) continue;
        } else {
            if ((id.rfind("slate_", 0) == 0 || id.rfind("mg_", 0) == 0) && !isUsed) continue;
        }
        switcherSources.push_back(src);
    }

    auto priority = [](const std::shared_ptr<cc::IVideoSource>& s) -> int {
        const std::string id = s->id();
        if (id.rfind("phone_", 0) == 0) return 0;
        switch (s->kind()) {
        case cc::SourceKind::CameraMediaFoundation: return 0;
        case cc::SourceKind::ScreenCapture: return 1;
        case cc::SourceKind::MobileWebRTC:
        case cc::SourceKind::NetworkStream: return 2;
        case cc::SourceKind::ImageFile: return 3;
        default: return 4;
        }
    };
    std::stable_sort(switcherSources.begin(), switcherSources.end(),
                     [&](const auto& a, const auto& b) {
                         const int pa = priority(a);
                         const int pb = priority(b);
                         if (pa != pb) return pa < pb;
                         return a->name() < b->name();
                     });

    rebuildTilesIfNeeded(switcherSources);

    // Sample & fast-downscale ONLY sources whose frameRevision changed since last tick
    cc::VideoFrame frame;
    for (const auto& src : switcherSources) {
        const QString id = QString::fromStdString(src->id());
        auto* tile = m_tiles.value(id, nullptr);
        if (!tile) continue;

        tile->setTallyState(liveSrcIds.count(src->id()) > 0, previewSrcIds.count(src->id()) > 0);

        const uint64_t rev = src->frameRevision();
        if (rev != 0 && m_lastRevisions.value(id, 0) == rev) {
            continue; // Unchanged frame — 0.0 ms cost!
        }

        if (src->latestFrame(frame) && frame.isValid() && frame.format == cc::PixelFormat::BGRA8) {
            const QImage wrapped(frame.data.data(),
                                 static_cast<int>(frame.width),
                                 static_cast<int>(frame.height),
                                 static_cast<int>(frame.stride),
                                 QImage::Format_ARGB32);
            const QImage small = wrapped.scaled(m_curThumbW, m_curThumbH, Qt::IgnoreAspectRatio, Qt::FastTransformation);
            tile->setThumbnail(QPixmap::fromImage(small));
            m_lastRevisions.insert(id, rev);
        }
    }

    if (m_statusLabel) {
        const QString modeText = m_liveMode
            ? QString("Live")
            : QString("%1s").arg(m_snapIntervalSec, 0, 'f', 1);
        m_statusLabel->setText(QString("%1 src • %2").arg(switcherSources.size()).arg(modeText));
    }
}
