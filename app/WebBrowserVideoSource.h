#pragma once

#include "WebOverlayHost.h"
#include "cc/VideoSource.h"

#include <QObject>
#include <QString>
#include <atomic>
#include <mutex>

class WebBrowserVideoSource final : public cc::IVideoSource {
public:
    WebBrowserVideoSource(std::string id, std::string name, std::string url,
                          std::string pbAuthJson, QObject* qtParent,
                          int width = 1280, int height = 720, int targetFps = 60)
        : m_id(std::move(id)),
          m_name(std::move(name)),
          m_url(std::move(url)),
          m_authJson(std::move(pbAuthJson)),
          m_width(width),
          m_height(height),
          m_targetFps(std::clamp(targetFps, 15, 60)) {
        m_host = new WebOverlayHost(qtParent);
        QObject::connect(m_host, &WebOverlayHost::overlayFrameReady, qtParent,
                         [this](const cc::VideoFrame& frame) {
                             std::lock_guard<std::mutex> lock(m_frameMutex);
                             m_latest = frame;
                             ++m_revision;
                         });
        QObject::connect(m_host, &WebOverlayHost::urlChanged, qtParent,
                         [this](const QString& newUrl) {
                             std::lock_guard<std::mutex> lock(m_urlMutex);
                             m_url = newUrl.toStdString();
                         });
    }

    ~WebBrowserVideoSource() override {
        stop();
        if (m_host) {
            m_host->shutdown();
            m_host->deleteLater();
            m_host = nullptr;
        }
    }

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    cc::SourceKind kind() const override { return cc::SourceKind::NetworkStream; }

    std::string url() const {
        std::lock_guard<std::mutex> lock(m_urlMutex);
        return m_url;
    }
    int width() const { return m_width; }
    int height() const { return m_height; }

    void setUrl(const std::string& newUrl) {
        {
            std::lock_guard<std::mutex> lock(m_urlMutex);
            m_url = newUrl;
        }
        if (m_host) {
            const QString qUrl = QString::fromStdString(newUrl);
            m_host->setTransparentMode(urlNeedsTransparency(qUrl));
            m_host->loadOverlayUrl(qUrl);
        }
    }

    void reload() {
        if (m_host) m_host->reload();
    }

    void setTargetFps(int fps) {
        m_targetFps = std::clamp(fps, 15, 60);
        if (m_host) m_host->setTargetFps(m_targetFps);
    }

    int targetFps() const { return m_targetFps; }

    void openInteractWindow(QWidget* parent) {
        if (m_host) {
            m_host->openInteractDialog(parent, QString::fromStdString(m_name));
        }
    }

    bool start() override {
        if (m_running.load()) return true;
        m_running.store(true);
        if (m_host) {
            const QString qUrl = QString::fromStdString(url());
            if (!m_authJson.empty()) {
                m_host->setPocketBaseAuthJson(QString::fromStdString(m_authJson));
            }
            m_host->setTransparentMode(urlNeedsTransparency(qUrl));
            m_host->setTargetFps(m_targetFps);
            m_host->initialize(m_width, m_height);
            m_host->loadOverlayUrl(qUrl);
        }
        return true;
    }

    void stop() override {
        m_running.store(false);
        if (m_host) {
            m_host->setActive(false);
        }
    }

    bool isRunning() const override { return m_running.load(); }

    uint64_t frameRevision() const override { return m_revision.load(); }

    bool latestFrame(cc::VideoFrame& outFrame) override {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        if (!m_latest.isValid()) return false;
        outFrame = m_latest;
        return true;
    }

private:
    static bool urlNeedsTransparency(const QString& url) {
        const QString low = url.toLower();
        return low.contains("/broadcast") || low.contains("/overlay") ||
               low.contains("transparent=1") || low.contains("scorebar");
    }

    std::string m_id;
    std::string m_name;
    mutable std::mutex m_urlMutex;
    std::string m_url;
    std::string m_authJson;
    int m_width = 1280;
    int m_height = 720;
    int m_targetFps = 60;
    WebOverlayHost* m_host = nullptr;
    std::atomic<bool> m_running{false};
    std::mutex m_frameMutex;
    cc::VideoFrame m_latest;
    std::atomic<uint64_t> m_revision{0};
};
