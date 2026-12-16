#include "D3D11ViewportWidget.h"

#include <QMouseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

D3D11ViewportWidget::D3D11ViewportWidget(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_PaintOnScreen, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);
    setMouseTracking(true);
    setMinimumSize(160, 90);
}

void D3D11ViewportWidget::setAttachCallback(std::function<void(void*, uint32_t, uint32_t)> cb) {
    m_attachCb = std::move(cb);
}

void D3D11ViewportWidget::setResizeCallback(std::function<void(uint32_t, uint32_t)> cb) {
    m_resizeCb = std::move(cb);
}

void D3D11ViewportWidget::attachNow() {
    if (!m_attachCb || !isVisible()) return;
    const quintptr curId = static_cast<quintptr>(winId());
    if (curId == 0) return;
    if (m_attached && m_attachedWinId == curId) return;
    const qreal dpr = devicePixelRatioF();
    const uint32_t w = std::max<uint32_t>(16, static_cast<uint32_t>(width() * dpr));
    const uint32_t h = std::max<uint32_t>(16, static_cast<uint32_t>(height() * dpr));
    m_attachCb(reinterpret_cast<void*>(curId), w, h);
    m_attached = true;
    m_attachedWinId = curId;
}

void D3D11ViewportWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    attachNow();
}

bool D3D11ViewportWidget::event(QEvent* e) {
    const bool handled = QWidget::event(e);
    if (e && (e->type() == QEvent::WinIdChange || e->type() == QEvent::ParentChange)) {
        m_attached = false;
        m_attachedWinId = 0;
        if (isVisible()) {
            attachNow();
        }
    }
    return handled;
}

void D3D11ViewportWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (!m_attached) {
        attachNow();
        return;
    }
    if (m_resizeCb) {
        const qreal dpr = devicePixelRatioF();
        const uint32_t w = std::max<uint32_t>(16, static_cast<uint32_t>(width() * dpr));
        const uint32_t h = std::max<uint32_t>(16, static_cast<uint32_t>(height() * dpr));
        m_resizeCb(w, h);
    }
}

void D3D11ViewportWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_panning = true;
        m_lastPanPos = event->globalPosition().toPoint();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMousePressed(std::clamp(nx, -3.0f, 4.0f), std::clamp(ny, -3.0f, 4.0f));
    }
    QWidget::mousePressEvent(event);
}

void D3D11ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
    if (m_panning) {
        const QPoint cur = event->globalPosition().toPoint();
        const QPoint delta = cur - m_lastPanPos;
        m_lastPanPos = cur;
        emit panDelta(delta.x(), delta.y());
        event->accept();
        return;
    }
    if (width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMouseMoved(std::clamp(nx, -3.0f, 4.0f), std::clamp(ny, -3.0f, 4.0f));
    }
    QWidget::mouseMoveEvent(event);
}

void D3D11ViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && m_panning) {
        m_panning = false;
        unsetCursor();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMouseReleased(std::clamp(nx, -3.0f, 4.0f), std::clamp(ny, -3.0f, 4.0f));
    }
    QWidget::mouseReleaseEvent(event);
}

void D3D11ViewportWidget::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            emit zoomWheelDelta(delta);
            event->accept();
            return;
        }
    }
    QWidget::wheelEvent(event);
}

AspectRatioViewportBox::AspectRatioViewportBox(QWidget* child, double aspectRatio, QWidget* parent)
    : QWidget(parent), m_child(child), m_aspectRatio(aspectRatio > 0.0 ? aspectRatio : (1920.0 / 1080.0)) {
    setStyleSheet("background: #020617; border: 1px solid #1E293B; border-radius: 4px;");
    setMinimumSize(160, 90);
    if (m_child) {
        m_child->setParent(this);
        m_child->show();
        if (auto* vp = qobject_cast<D3D11ViewportWidget*>(m_child)) {
            connect(vp, &D3D11ViewportWidget::zoomWheelDelta, this, [this](int delta) {
                const double step = (delta > 0) ? 0.15 : -0.15;
                setZoomFactor(m_zoom + step);
            });
            connect(vp, &D3D11ViewportWidget::panDelta, this, &AspectRatioViewportBox::panBy);
        }
        layoutChild();
    }
}

void AspectRatioViewportBox::setZoomFactor(double zoom) {
    const double clamped = std::clamp(zoom, 0.5, 4.0);
    if (std::abs(clamped - m_zoom) < 0.001) return;
    m_zoom = clamped;
    if (m_zoom <= 1.0) {
        m_panX = 0;
        m_panY = 0;
    }
    layoutChild();
    emit zoomChanged(m_zoom);
}

void AspectRatioViewportBox::resetZoom() {
    m_panX = 0;
    m_panY = 0;
    if (std::abs(m_zoom - 1.0) < 0.001) {
        layoutChild();
        return;
    }
    m_zoom = 1.0;
    layoutChild();
    emit zoomChanged(m_zoom);
}

void AspectRatioViewportBox::panBy(int dx, int dy) {
    if (m_zoom <= 1.0) return;
    m_panX += dx;
    m_panY += dy;
    layoutChild();
}

void AspectRatioViewportBox::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutChild();
}

void AspectRatioViewportBox::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            setZoomFactor(m_zoom + (delta > 0 ? 0.15 : -0.15));
            event->accept();
            return;
        }
    }
    QWidget::wheelEvent(event);
}

void AspectRatioViewportBox::layoutChild() {
    if (!m_child) return;
    const int availW = std::max(1, width() - 2);
    const int availH = std::max(1, height() - 2);
    int fitW = availW;
    int fitH = static_cast<int>(fitW / m_aspectRatio + 0.5);
    if (fitH > availH) {
        fitH = availH;
        fitW = static_cast<int>(fitH * m_aspectRatio + 0.5);
    }
    const int targetW = std::max(16, static_cast<int>(fitW * m_zoom + 0.5));
    const int targetH = std::max(9, static_cast<int>(fitH * m_zoom + 0.5));
    const int maxPanX = std::max(0, (targetW - width()) / 2 + 40);
    const int maxPanY = std::max(0, (targetH - height()) / 2 + 40);
    m_panX = std::clamp(m_panX, -maxPanX, maxPanX);
    m_panY = std::clamp(m_panY, -maxPanY, maxPanY);
    const int x = (width() - targetW) / 2 + m_panX;
    const int y = (height() - targetH) / 2 + m_panY;
    m_child->setGeometry(x, y, targetW, targetH);
}
