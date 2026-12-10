#pragma once

#include "cc/VideoSource.h"

#include <QColor>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QString>
#include <atomic>
#include <cstring>
#include <vector>

struct BroadcastSlateSpec {
    std::string id;
    std::string presetKey;
    std::string displayName;
    QString headline;
    QString subtitle;
    QString badgeText;
    QColor bgTop;
    QColor bgBottom;
    QColor accent;
    QColor accentSecondary;
    int layoutStyle = 0; // 0=Centered Glow, 1=Gold Frame, 2=Split Left, 3=Frosted Glass
};

inline const std::vector<BroadcastSlateSpec>& builtInBroadcastSlates() {
    static const std::vector<BroadcastSlateSpec> kSlates = {
        {
            "slate_brb_emerald", "brb_emerald", "BRB — Emerald Night",
            "BE RIGHT BACK", "COVERAGE RESUMES SHORTLY  •  CRICKETCORE PRO", "LIVE BROADCAST",
            QColor("#040B14"), QColor("#09222C"), QColor("#10B981"), QColor("#34D399"), 0
        },
        {
            "slate_brb_gold", "brb_gold", "BRB — Royal Stadium Gold",
            "BE RIGHT BACK", "STAY TUNED FOR LIVE MATCH ACTION", "CHAMPIONSHIP FEED",
            QColor("#0B0E24"), QColor("#1D1F4A"), QColor("#F59E0B"), QColor("#FDE68A"), 1
        },
        {
            "slate_brb_crimson", "brb_crimson", "BRB — Crimson Broadcast",
            "BE RIGHT BACK", "LIVE COVERAGE CONTINUES MOMENTARILY", "ON AIR",
            QColor("#0E090D"), QColor("#2B0B17"), QColor("#EF4444"), QColor("#FB7185"), 2
        },
        {
            "slate_brb_cyan", "brb_cyan", "BRB — Arctic Cyan Glass",
            "BE RIGHT BACK", "WE WILL RETURN SHORTLY", "HD BROADCAST",
            QColor("#04111F"), QColor("#0C2C47"), QColor("#06B6D4"), QColor("#67E8F9"), 3
        },
        {
            "slate_break_emerald", "break_emerald", "Innings Break — Pitch Emerald",
            "INNINGS BREAK", "SECOND INNINGS COMING UP NEXT", "HALF-TIME",
            QColor("#03130D"), QColor("#0A3020"), QColor("#22C55E"), QColor("#86EFAC"), 0
        },
        {
            "slate_break_violet", "break_violet", "Innings Break — World Cup Violet",
            "INNINGS BREAK", "STAY WITH US FOR THE RUN CHASE", "T20 LIVE",
            QColor("#0F0624"), QColor("#291052"), QColor("#EC4899"), QColor("#A855F7"), 1
        },
        {
            "slate_break_amber", "break_amber", "Innings Break — Sunset Amber",
            "INNINGS BREAK", "MATCH BREAK  •  BACK SHORTLY", "INTERVAL",
            QColor("#160E08"), QColor("#331B0B"), QColor("#F97316"), QColor("#FBBF24"), 2
        },
        {
            "slate_delay_storm", "delay_storm", "Match Delay — Storm Blue",
            "MATCH DELAY", "AWAITING PLAY TO RESUME  •  STAY TUNED", "WEATHER / DELAY",
            QColor("#09111F"), QColor("#182942"), QColor("#38BDF8"), QColor("#93C5FD"), 3
        },
    };
    return kSlates;
}

inline const BroadcastSlateSpec* findBroadcastSlateByKey(const std::string& key) {
    for (const auto& s : builtInBroadcastSlates()) {
        if (s.presetKey == key) return &s;
    }
    return nullptr;
}

class BroadcastSlateSource final : public cc::IVideoSource {
public:
    BroadcastSlateSource(std::string id, std::string name, std::string presetKey,
                         uint32_t width = 1280, uint32_t height = 720)
        : m_id(std::move(id)),
          m_name(std::move(name)),
          m_presetKey(std::move(presetKey)),
          m_width(width),
          m_height(height) {
        renderSlate();
    }

    ~BroadcastSlateSource() override = default;

    std::string id() const override { return m_id; }
    std::string name() const override { return m_name; }
    cc::SourceKind kind() const override { return cc::SourceKind::ImageFile; }
    std::string presetKey() const { return m_presetKey; }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }

    bool start() override {
        m_running.store(true);
        return true;
    }

    void stop() override {
        m_running.store(false);
    }

    bool isRunning() const override { return m_running.load(); }

    uint64_t frameRevision() const override { return 1; }

    bool latestFrame(cc::VideoFrame& outFrame) override {
        if (!m_running.load() || !m_frame.isValid()) return false;
        outFrame = m_frame;
        return true;
    }

private:
    static QImage loadBrandLogo() {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            appDir + "/assets/cricket_core_pro_transparent.png",
            appDir + "/cricket_core_pro_transparent.png",
            appDir + "/../assets/cricket_core_pro_transparent.png",
            appDir + "/../../app/assets/cricket_core_pro_transparent.png",
        };
        for (const QString& path : candidates) {
            if (QFileInfo::exists(path)) {
                QImage img(path);
                if (!img.isNull()) return img;
            }
        }
        return {};
    }

    void renderSlate() {
        const BroadcastSlateSpec* specPtr = findBroadcastSlateByKey(m_presetKey);
        const BroadcastSlateSpec& spec = specPtr ? *specPtr : builtInBroadcastSlates().front();

        const int w = static_cast<int>(m_width);
        const int h = static_cast<int>(m_height);
        QImage img(w, h, QImage::Format_ARGB32);
        img.fill(spec.bgTop);

        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        // 1. Sleek diagonal gradient backdrop
        QLinearGradient bgGrad(0, 0, w, h);
        bgGrad.setColorAt(0.0, spec.bgTop);
        bgGrad.setColorAt(0.55, spec.bgBottom);
        bgGrad.setColorAt(1.0, spec.bgTop.darker(120));
        p.fillRect(0, 0, w, h, bgGrad);

        // 2. Ambient stadium radial glow
        QRadialGradient glow(w * 0.5, h * 0.42, w * 0.48);
        QColor glowCenter = spec.accent;
        glowCenter.setAlpha(64);
        QColor glowEdge = spec.accent;
        glowEdge.setAlpha(0);
        glow.setColorAt(0.0, glowCenter);
        glow.setColorAt(1.0, glowEdge);
        p.fillRect(0, 0, w, h, glow);

        // 3. Subtle geometric broadcast lines & layout accents
        QPen gridPen(QColor(255, 255, 255, 14), 1.0);
        p.setPen(gridPen);
        for (int x = 0; x < w; x += 64) {
            p.drawLine(x, 0, x, h);
        }
        for (int y = 0; y < h; y += 64) {
            p.drawLine(0, y, w, y);
        }

        // Diagonal broadcast speed ribbons
        p.save();
        p.setPen(Qt::NoPen);
        QColor ribbon1 = spec.accent;
        ribbon1.setAlpha(28);
        p.setBrush(ribbon1);
        QPolygonF poly1;
        poly1 << QPointF(w * 0.72, 0) << QPointF(w * 0.88, 0) << QPointF(w * 0.64, h) << QPointF(w * 0.48, h);
        p.drawPolygon(poly1);

        QColor ribbon2 = spec.accentSecondary;
        ribbon2.setAlpha(18);
        p.setBrush(ribbon2);
        QPolygonF poly2;
        poly2 << QPointF(w * 0.90, 0) << QPointF(w * 0.96, 0) << QPointF(w * 0.72, h) << QPointF(w * 0.66, h);
        p.drawPolygon(poly2);
        p.restore();

        // Top & bottom glowing edge accent bars
        QLinearGradient barGrad(0, 0, w, 0);
        barGrad.setColorAt(0.0, QColor(spec.accent.red(), spec.accent.green(), spec.accent.blue(), 0));
        barGrad.setColorAt(0.25, spec.accent);
        barGrad.setColorAt(0.75, spec.accentSecondary);
        barGrad.setColorAt(1.0, QColor(spec.accentSecondary.red(), spec.accentSecondary.green(), spec.accentSecondary.blue(), 0));
        p.fillRect(0, 0, w, 5, barGrad);
        p.fillRect(0, h - 5, w, 5, barGrad);

        // 4. Layout-specific sleek container card
        const QRect cardRect(w / 2 - 430, h / 2 - 215, 860, 430);
        if (spec.layoutStyle == 1 || spec.layoutStyle == 3) {
            QPainterPath cardPath;
            cardPath.addRoundedRect(cardRect, 24, 24);
            QColor cardBg = (spec.layoutStyle == 3) ? QColor(255, 255, 255, 16) : QColor(6, 12, 24, 175);
            p.fillPath(cardPath, cardBg);
            QColor borderCol = spec.accent;
            borderCol.setAlpha(spec.layoutStyle == 3 ? 110 : 160);
            p.setPen(QPen(borderCol, 2.0));
            p.drawPath(cardPath);
        } else if (spec.layoutStyle == 2) {
            // Bold left broadcast stripe + dark sleek plate
            QPainterPath cardPath;
            cardPath.addRoundedRect(cardRect, 16, 16);
            p.fillPath(cardPath, QColor(8, 12, 22, 185));
            p.setPen(QPen(QColor(255, 255, 255, 28), 1.5));
            p.drawPath(cardPath);
            QPainterPath leftBar;
            leftBar.addRoundedRect(QRect(cardRect.left(), cardRect.top(), 10, cardRect.height()), 5, 5);
            p.fillPath(leftBar, spec.accent);
        }

        // 5. CricketCore Pro Logo
        const QImage logo = loadBrandLogo();
        int textTopY = h / 2 - 20;
        if (!logo.isNull()) {
            const QImage scaledLogo = logo.scaled(210, 210, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const int lx = (w - scaledLogo.width()) / 2;
            const int ly = cardRect.top() + 34;
            p.drawImage(lx, ly, scaledLogo);
            textTopY = ly + scaledLogo.height() + 14;
        } else {
            textTopY = cardRect.top() + 115;
        }

        // 6. Status Badge Pill
        const QRect badgeRect(w / 2 - 125, textTopY, 250, 30);
        QPainterPath badgePath;
        badgePath.addRoundedRect(badgeRect, 15, 15);
        QColor badgeBg = spec.accent;
        badgeBg.setAlpha(45);
        p.fillPath(badgePath, badgeBg);
        p.setPen(QPen(spec.accent, 1.5));
        p.drawPath(badgePath);

        p.setPen(spec.accentSecondary);
        p.setFont(QFont("Segoe UI", 10, QFont::Bold));
        p.drawText(badgeRect, Qt::AlignCenter, "•  " + spec.badgeText + "  •");

        // 7. Headline ("BE RIGHT BACK" / "INNINGS BREAK" / "MATCH DELAY")
        p.setPen(QColor("#FFFFFF"));
        QFont titleFont("Segoe UI", 46, QFont::Black);
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 4.0);
        p.setFont(titleFont);
        const QRect titleRect(60, badgeRect.bottom() + 12, w - 120, 74);
        p.drawText(titleRect, Qt::AlignCenter, spec.headline);

        // Sleek accent underline
        p.fillRect(w / 2 - 90, titleRect.bottom() + 4, 180, 4, spec.accent);

        // 8. Subtitle
        p.setPen(QColor("#CBD5E1"));
        QFont subFont("Segoe UI", 13, QFont::DemiBold);
        subFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.2);
        p.setFont(subFont);
        p.drawText(QRect(60, titleRect.bottom() + 18, w - 120, 36), Qt::AlignCenter, spec.subtitle);

        // 9. Bottom-center subtle branding footer
        p.setPen(QColor(255, 255, 255, 110));
        QFont footFont("Segoe UI", 9, QFont::Bold);
        footFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
        p.setFont(footFont);
        p.drawText(QRect(0, h - 38, w, 24), Qt::AlignCenter, "CRICKETCORE.PRO  •  NATIVE BROADCAST STUDIO");

        p.end();

        m_frame.width = m_width;
        m_frame.height = m_height;
        m_frame.stride = static_cast<uint32_t>(img.bytesPerLine());
        m_frame.format = cc::PixelFormat::BGRA8;
        m_frame.data.resize(static_cast<size_t>(img.sizeInBytes()));
        std::memcpy(m_frame.data.data(), img.constBits(), m_frame.data.size());
    }

    std::string m_id;
    std::string m_name;
    std::string m_presetKey;
    uint32_t m_width;
    uint32_t m_height;
    std::atomic<bool> m_running{false};
    cc::VideoFrame m_frame;
};
