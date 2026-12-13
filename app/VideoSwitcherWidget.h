#pragma once

#include "cc/Engine.h"

#include <QBoxLayout>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHash>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <string>

class SwitcherTile : public QWidget {
    Q_OBJECT
public:
    explicit SwitcherTile(const QString& sourceId, const QString& title, const QString& kindTag, QWidget* parent = nullptr);

    QString sourceId() const { return m_sourceId; }
    void setTitle(const QString& title);
    void setThumbnail(const QPixmap& pix);
    void setTallyState(bool isLive, bool isPreview);
    void setThumbSize(int thumbW, int thumbH);

signals:
    void clicked(const QString& sourceId);
    void doubleClicked(const QString& sourceId);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QString m_sourceId;
    QString m_title;
    QString m_kindTag;
    QPixmap m_thumb;
    int m_thumbW = 160;
    int m_thumbH = 90;
    bool m_isLive = false;
    bool m_isPreview = false;
    bool m_hovered = false;
};

class VideoSwitcherWidget : public QWidget {
    Q_OBJECT
public:
    enum class ClickAction {
        AutoStudio = 0, // Studio ON: click -> Preview, double-click -> Cut Live; Studio OFF: click -> Cut Live
        CutLive = 1,    // Single-click always cuts straight to Live
        TransLive = 2   // Single-click always transitions straight to Live
    };

    explicit VideoSwitcherWidget(cc::BroadcastEngine* engine, QWidget* parent = nullptr);

    bool isLiveMode() const { return m_liveMode; }
    double snapIntervalSec() const { return m_snapIntervalSec; }
    ClickAction clickAction() const;

    void setLiveMode(bool live, bool emitChange = false);
    void setSnapIntervalSec(double seconds, bool emitChange = false);
    void setOrientationHint(Qt::Orientation orientation);
    void setSourceFilter(std::function<bool(const std::string& sourceId, bool usedInAnyScene)> filter);
    void refreshNow();

signals:
    void sourceClicked(const QString& sourceId, bool forceLive, bool useTransition);
    void settingsChanged();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateTimerInterval();
    void updateResponsiveLayout();
    void sampleSourcesTick();
    void rebuildTilesIfNeeded(const std::vector<std::shared_ptr<cc::IVideoSource>>& activeSources);

    cc::BroadcastEngine* m_engine = nullptr;
    bool m_liveMode = false; // false = Snaps (default, near-zero CPU), true = Live (low-res ~8 FPS)
    double m_snapIntervalSec = 1.0;
    Qt::Orientation m_orientation = Qt::Horizontal;
    bool m_hasDockOrientationHint = false;
    int m_curThumbW = 160;
    int m_curThumbH = 90;

    QBoxLayout* m_controlsOuter = nullptr;
    QPushButton* m_snapsBtn = nullptr;
    QPushButton* m_liveBtn = nullptr;
    QDoubleSpinBox* m_intervalSpin = nullptr;
    QComboBox* m_clickActionCombo = nullptr;
    QLabel* m_statusLabel = nullptr;

    QScrollArea* m_scroll = nullptr;
    QWidget* m_stripContainer = nullptr;
    QBoxLayout* m_stripLayout = nullptr;

    QHash<QString, SwitcherTile*> m_tiles;
    QHash<QString, uint64_t> m_lastRevisions;
    QStringList m_tileOrder;
    std::function<bool(const std::string& sourceId, bool usedInAnyScene)> m_sourceFilter;

    QTimer m_timer;
};
