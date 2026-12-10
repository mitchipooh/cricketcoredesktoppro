#include "D3D11ViewportWidget.h"

#include <QMouseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <algorithm>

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
    if (event->button() == Qt::LeftButton && width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMousePressed(std::clamp(nx, 0.0f, 1.0f), std::clamp(ny, 0.0f, 1.0f));
    }
    QWidget::mousePressEvent(event);
}

void D3D11ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
    if (width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMouseMoved(std::clamp(nx, 0.0f, 1.0f), std::clamp(ny, 0.0f, 1.0f));
    }
    QWidget::mouseMoveEvent(event);
}

void D3D11ViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && width() > 0 && height() > 0) {
        const float nx = static_cast<float>(event->position().x()) / static_cast<float>(width());
        const float ny = static_cast<float>(event->position().y()) / static_cast<float>(height());
        emit canvasMouseReleased(std::clamp(nx, 0.0f, 1.0f), std::clamp(ny, 0.0f, 1.0f));
    }
    QWidget::mouseReleaseEvent(event);
}

AspectRatioViewportBox::AspectRatioViewportBox(QWidget* child, double aspectRatio, QWidget* parent)
    : QWidget(parent), m_child(child), m_aspectRatio(aspectRatio > 0.0 ? aspectRatio : (1920.0 / 1080.0)) {
    setStyleSheet("background: #020617; border: 1px solid #1E293B; border-radius: 4px;");
    setMinimumSize(160, 90);
    if (m_child) {
        m_child->setParent(this);
        m_child->show();
        layoutChild();
    }
}

void AspectRatioViewportBox::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutChild();
}

void AspectRatioViewportBox::layoutChild() {
    if (!m_child) return;
    const int availW = std::max(1, width() - 2);
    const int availH = std::max(1, height() - 2);
    int targetW = availW;
    int targetH = static_cast<int>(targetW / m_aspectRatio + 0.5);
    if (targetH > availH) {
        targetH = availH;
        targetW = static_cast<int>(targetH * m_aspectRatio + 0.5);
    }
    targetW = std::max(16, targetW);
    targetH = std::max(9, targetH);
    const int x = (width() - targetW) / 2;
    const int y = (height() - targetH) / 2;
    m_child->setGeometry(x, y, targetW, targetH);
}
