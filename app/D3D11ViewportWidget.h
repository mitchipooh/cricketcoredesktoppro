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

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* e) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void attachNow();
    bool m_attached = false;
    quintptr m_attachedWinId = 0;
    std::function<void(void*, uint32_t, uint32_t)> m_attachCb;
    std::function<void(uint32_t, uint32_t)> m_resizeCb;
};

// Letterboxes/pillarboxes a child viewport to an exact aspect ratio (default 16:9 / 1920x1080)
class AspectRatioViewportBox : public QWidget {
public:
    explicit AspectRatioViewportBox(QWidget* child, double aspectRatio = 1920.0 / 1080.0, QWidget* parent = nullptr);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void layoutChild();

    QWidget* m_child = nullptr;
    double m_aspectRatio = 1920.0 / 1080.0;
};
