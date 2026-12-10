#pragma once

#include "cc/Types.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <memory>

class QWidget;

class WebOverlayHost : public QObject {
    Q_OBJECT
public:
    explicit WebOverlayHost(QObject* parent = nullptr);
    ~WebOverlayHost() override;

    bool initialize(int width = 1280, int height = 720);
    void shutdown();

    void setPocketBaseAuthJson(const QString& authJson);
    void loadOverlayUrl(const QString& url);
    void reload();
    void openInteractDialog(QWidget* parent, const QString& title);
    void setActive(bool active);
    void setTransparentMode(bool transparent);
    void setTargetFps(int fps);
    bool isReady() const;

signals:
    void overlayFrameReady(const cc::VideoFrame& frame);
    void statusChanged(const QString& status);
    void urlChanged(const QString& newUrl);

private:
    void requestCapture();

    struct Impl;
    std::unique_ptr<Impl> m_impl;
    QTimer m_captureTimer;
    bool m_active = false;
    bool m_captureInFlight = false;
    int m_width = 1280;
    int m_height = 720;
};
