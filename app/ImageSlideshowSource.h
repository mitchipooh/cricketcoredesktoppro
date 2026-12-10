#pragma once

#include "cc/VideoSource.h"

#include <QImage>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <mutex>
#include <numeric>
#include <random>
#include <vector>

class ImageSlideshowSource final : public cc::IVideoSource {
public:
    ImageSlideshowSource(std::string id, std::string name, const QStringList& imagePaths,
                         int intervalSeconds = 5, bool loop = true, bool randomOrder = false)
        : m_id(std::move(id)),
          m_name(std::move(name)),
          m_imagePaths(imagePaths),
          m_intervalSec(std::clamp(intervalSeconds, 1, 120)),
          m_loop(loop),
          m_randomOrder(randomOrder) {
        loadImages(imagePaths);
        rebuildOrderLocked();
    }

    ~ImageSlideshowSource() override = default;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    cc::SourceKind kind() const override { return cc::SourceKind::ImageFile; }

    int intervalSeconds() const { return m_intervalSec.load(); }
    void setIntervalSeconds(int sec) { m_intervalSec.store(std::clamp(sec, 1, 120)); }

    bool loop() const { return m_loop.load(); }
    void setLoop(bool loop) { m_loop.store(loop); }

    bool randomOrder() const { return m_randomOrder.load(); }
    void setRandomOrder(bool random) {
        if (m_randomOrder.exchange(random) != random) {
            std::lock_guard<std::mutex> lock(m_mutex);
            rebuildOrderLocked();
            ++m_revision;
        }
    }

    void setPlaybackFinishedCallback(std::function<void()> cb) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_onFinished = std::move(cb);
    }

    QStringList imagePaths() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_imagePaths;
    }
    size_t slideCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_slides.size();
    }

    void restart() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_startTime = std::chrono::steady_clock::now();
        m_finishedFired = false;
        m_lastServedStep = -1;
        m_lastCycle = 0;
        if (m_randomOrder.load()) {
            rebuildOrderLocked();
        }
        m_running.store(true);
        ++m_revision;
    }

    bool start() override {
        restart();
        return true;
    }

    void stop() override {
        m_running.store(false);
    }

    bool isRunning() const override { return m_running.load(); }
    uint64_t frameRevision() const override {
        if (!m_running.load()) return m_revision.load();
        const auto elapsedSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - m_startTime).count();
        const int interval = std::max(1, m_intervalSec.load());
        const uint64_t step = static_cast<uint64_t>(std::max<long long>(0, elapsedSec / interval));
        // Combine base revision (bumped on restart/shuffle) with current slide step so
        // D3D11Compositor & VideoSwitcher automatically detect every slide change!
        return (m_revision.load() << 32) ^ (step + 1);
    }

    bool latestFrame(cc::VideoFrame& outFrame) override {
        if (!m_running.load()) return false;
        std::function<void()> finishedCb;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_slides.empty()) return false;

            const auto elapsedSec = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - m_startTime).count();
            const int interval = std::max(1, m_intervalSec.load());
            const long long step = std::max<long long>(0, elapsedSec / interval);
            const long long n = static_cast<long long>(m_slides.size());

            size_t slideIdx = 0;
            if (m_loop.load()) {
                const long long cycle = step / n;
                if (m_randomOrder.load() && cycle != m_lastCycle) {
                    m_lastCycle = cycle;
                    rebuildOrderLocked();
                }
                const size_t pos = static_cast<size_t>(step % n);
                slideIdx = (pos < m_order.size()) ? m_order[pos] : (pos % m_slides.size());
            } else {
                if (step >= n) {
                    // Completed one full pass without looping — hold last slide & fire callback once
                    slideIdx = (!m_order.empty()) ? m_order.back() : (m_slides.size() - 1);
                    if (!m_finishedFired) {
                        m_finishedFired = true;
                        finishedCb = m_onFinished;
                    }
                } else {
                    const size_t pos = static_cast<size_t>(step);
                    slideIdx = (pos < m_order.size()) ? m_order[pos] : (pos % m_slides.size());
                }
            }

            if (step != m_lastServedStep) {
                m_lastServedStep = step;
            }
            outFrame = m_slides[slideIdx];
        }
        if (finishedCb) {
            finishedCb();
        }
        return true;
    }

private:
    void rebuildOrderLocked() {
        m_order.resize(m_slides.size());
        std::iota(m_order.begin(), m_order.end(), size_t{0});
        if (m_randomOrder.load() && m_order.size() > 1) {
            static thread_local std::mt19937 rng{std::random_device{}()};
            std::shuffle(m_order.begin(), m_order.end(), rng);
        }
    }

    void loadImages(const QStringList& paths) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_slides.clear();
        for (const QString& path : paths) {
            QImage img(path);
            if (img.isNull()) continue;
            if (img.width() > 1280 || img.height() > 720) {
                img = img.scaled(1280, 720, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            if (img.format() != QImage::Format_ARGB32) {
                img = img.convertToFormat(QImage::Format_ARGB32);
            }
            cc::VideoFrame frame;
            frame.width = static_cast<uint32_t>(img.width());
            frame.height = static_cast<uint32_t>(img.height());
            frame.stride = static_cast<uint32_t>(img.bytesPerLine());
            frame.format = cc::PixelFormat::BGRA8;
            frame.data.resize(static_cast<size_t>(img.sizeInBytes()));
            std::memcpy(frame.data.data(), img.constBits(), frame.data.size());
            m_slides.push_back(std::move(frame));
        }
    }

    std::string m_id;
    std::string m_name;
    QStringList m_imagePaths;
    std::atomic<int> m_intervalSec{5};
    std::atomic<bool> m_loop{true};
    std::atomic<bool> m_randomOrder{false};
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_revision{1};
    std::chrono::steady_clock::time_point m_startTime = std::chrono::steady_clock::now();
    mutable std::mutex m_mutex;
    std::vector<cc::VideoFrame> m_slides;
    std::vector<size_t> m_order;
    long long m_lastServedStep = -1;
    long long m_lastCycle = 0;
    bool m_finishedFired = false;
    std::function<void()> m_onFinished;
};
