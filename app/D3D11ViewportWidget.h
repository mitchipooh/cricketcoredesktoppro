#pragma once

#include <QWidget>
#include <functional>

class D3D11ViewportWidget : public QWidget {
    Q_OBJECT
public:
    explicit D3D11ViewportWidget(QWidget* parent = nullptr);

    void setAttachCallback(std::function<void(void*, uint32_t, uint32_t)> cb);
    void setResizeCallback(std::function<void(uint32_t, uint32_t)> cb);

    QPaintEngine* paintEngine() const override { return nullptr; }

signals:
    void canvasMousePressed(float nx, float ny);
    void canvasMouseMoved(float nx, float ny);
    void canvasMouseReleased(float nx, float ny);
    void zoomWheelDelta(int delta);
    void panDelta(int dx, int dy);

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* e) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void attachNow();
    bool m_attached = false;
    bool m_panning = false;
    QPoint m_lastPanPos;
    quintptr m_attachedWinId = 0;
    std::function<void(void*, uint32_t, uint32_t)> m_attachCb;
    std::function<void(uint32_t, uint32_t)> m_resizeCb;
};

// Letterboxes/pillarboxes a child viewport to an exact aspect ratio (default 16:9 / 1920x1080)
// with OBS-style zoom (Ctrl+Wheel or buttons) and pan (Middle-click drag when zoomed).
class AspectRatioViewportBox : public QWidget {
    Q_OBJECT
public:
    explicit AspectRatioViewportBox(QWidget* child, double aspectRatio = 1920.0 / 1080.0, QWidget* parent = nullptr);

    void setZoomFactor(double zoom);
    double zoomFactor() const { return m_zoom; }
    void resetZoom();
    void panBy(int dx, int dy);

signals:
    void zoomChanged(double zoom);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void layoutChild();

    QWidget* m_child = nullptr;
    double m_aspectRatio = 1920.0 / 1080.0;
    double m_zoom = 1.0;
    int m_panX = 0;
    int m_panY = 0;
};
