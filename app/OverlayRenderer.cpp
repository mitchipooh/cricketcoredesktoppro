#include "OverlayRenderer.h"

#include <QColor>
#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct ThemePalette {
    QColor bgColor;
    QColor bgDeep;
    QColor accent;
    QColor accent2;
    QColor textPrimary;
    QColor textMuted;
    QColor textAccent;
    int radius = 12;
    bool isLight = false;
};

ThemePalette paletteForTheme(OverlayTheme theme) {
    ThemePalette p;
    p.bgColor = QColor(12, 18, 32, 236);
    p.bgDeep = QColor(6, 10, 20, 250);
    p.accent = QColor("#10B981");
    p.accent2 = QColor("#34D399");
    p.textPrimary = QColor("#FFFFFF");
    p.textMuted = QColor("#94A3B8");
    p.textAccent = QColor("#34D399");
    p.radius = 12;
    p.isLight = false;

    switch (theme) {
    case OverlayTheme::WorldCupT20:
        p.bgColor = QColor(18, 12, 54, 242);
        p.bgDeep = QColor(12, 6, 38, 252);
        p.accent = QColor("#EC4899");
        p.accent2 = QColor("#FACC15");
        p.textAccent = QColor("#F472B6");
        p.radius = 16;
        break;
    case OverlayTheme::Sleek:
        p.bgColor = QColor(9, 13, 22, 244);
        p.bgDeep = QColor(4, 7, 14, 252);
        p.accent = QColor("#38BDF8");
        p.accent2 = QColor("#0EA5E9");
        p.textAccent = QColor("#7DD3FC");
        p.radius = 6;
        break;
    case OverlayTheme::Glass:
        p.bgColor = QColor(15, 23, 42, 185);
        p.bgDeep = QColor(10, 18, 36, 220);
        p.accent = QColor("#22D3EE");
        p.accent2 = QColor("#A5F3FC");
        p.textAccent = QColor("#67E8F9");
        p.radius = 16;
        break;
    case OverlayTheme::PrismPro:
        p.bgColor = QColor(24, 16, 48, 242);
        p.bgDeep = QColor(15, 8, 34, 252);
        p.accent = QColor("#F59E0B");
        p.accent2 = QColor("#A855F7");
        p.textAccent = QColor("#FCD34D");
        p.radius = 10;
        break;
    case OverlayTheme::Hd720p:
        p.bgColor = QColor(248, 250, 252, 244);
        p.bgDeep = QColor(226, 232, 240, 250);
        p.accent = QColor("#15803D");
        p.accent2 = QColor("#EAB308");
        p.textPrimary = QColor("#0F172A");
        p.textMuted = QColor("#475569");
        p.textAccent = QColor("#15803D");
        p.radius = 4;
        p.isLight = true;
        break;
    case OverlayTheme::Floating:
        p.bgColor = QColor(15, 23, 42, 234);
        p.bgDeep = QColor(12, 10, 34, 248);
        p.accent = QColor("#8B5CF6");
        p.accent2 = QColor("#38BDF8");
        p.textAccent = QColor("#C4B5FD");
        p.radius = 22;
        break;
    case OverlayTheme::Compact:
        p.bgColor = QColor(12, 18, 32, 238);
        p.bgDeep = QColor(8, 12, 24, 250);
        p.accent = QColor("#10B981");
        p.accent2 = QColor("#FBBF24");
        p.textAccent = QColor("#34D399");
        p.radius = 10;
        break;
    case OverlayTheme::CricketCore:
    default:
        break;
    }
    return p;
}

float clamp01(float v) {
    return std::clamp(v, 0.0f, 1.0f);
}

float easeOutCubic(float t) {
    t = clamp01(t);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

float easeInCubic(float t) {
    t = clamp01(t);
    return t * t * t;
}

float easeOutBack(float t) {
    t = clamp01(t);
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.0f;
    const float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

QColor withAlpha(QColor c, int a) {
    c.setAlpha(std::clamp(a, 0, 255));
    return c;
}

// Draw a jagged glowing lightning bolt from (x0,y0) down to (x1,y1)
void drawLightningBolt(QPainter& p, qreal x0, qreal y0, qreal x1, qreal y1,
                       qreal spread, const QColor& glowColor, float reveal01, float alpha01, int seed) {
    if (reveal01 <= 0.01f || alpha01 <= 0.01f) return;
    constexpr int kSegments = 10;
    QPolygonF pts;
    pts << QPointF(x0, y0);
    for (int i = 1; i < kSegments; ++i) {
        const qreal frac = static_cast<qreal>(i) / static_cast<qreal>(kSegments);
        if (frac > reveal01) break;
        const qreal bx = x0 + (x1 - x0) * frac;
        const qreal by = y0 + (y1 - y0) * frac;
        const qreal jitter = std::sin(static_cast<qreal>(i * 7 + seed * 13) * 1.9) * spread * (1.0 - std::abs(frac - 0.5));
        pts << QPointF(bx + jitter, by);
    }
    if (reveal01 >= 0.98f) {
        pts << QPointF(x1, y1);
    }

    p.save();
    p.setBrush(Qt::NoBrush);
    // Outer glow
    QPen outerPen(withAlpha(glowColor, static_cast<int>(110 * alpha01)), 18.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(outerPen);
    p.drawPolyline(pts);

    // Mid electric glow
    QPen midPen(withAlpha(glowColor.lighter(135), static_cast<int>(210 * alpha01)), 8.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(midPen);
    p.drawPolyline(pts);

    // Hot white core
    QPen corePen(withAlpha(QColor(255, 255, 255), static_cast<int>(255 * alpha01)), 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(corePen);
    p.drawPolyline(pts);
    p.restore();
}

} // namespace

OverlayRenderer::OverlayRenderer(int width, int height)
    : m_width(width), m_height(height) {}

void OverlayRenderer::setTheme(OverlayTheme theme) {
    m_theme = theme;
}

void OverlayRenderer::setScoreBarStyleByName(const QString& styleName) {
    const QString s = styleName.trimmed().toLower();
    if (s == "cricket core") m_theme = OverlayTheme::CricketCore;
    else if (s == "world cup t20") m_theme = OverlayTheme::WorldCupT20;
    else if (s == "sleek") m_theme = OverlayTheme::Sleek;
    else if (s == "glass") m_theme = OverlayTheme::Glass;
    else if (s == "compact") m_theme = OverlayTheme::Compact;
    else if (s == "prism pro") m_theme = OverlayTheme::PrismPro;
    else if (s == "hd 720p") m_theme = OverlayTheme::Hd720p;
    else if (s == "floating") m_theme = OverlayTheme::Floating;
}

void OverlayRenderer::setScoreBarVisible(bool visible) {
    m_scoreBarVisible = visible;
}

void OverlayRenderer::setMatchHeader(const QString& teamA, const QString& teamB,
                                     const QString& scoreLine, const QString& subLine,
                                     const QString& detailLine) {
    m_teamA = teamA;
    m_teamB = teamB;
    m_scoreLine = scoreLine;
    m_subLine = subLine;
    if (!detailLine.isEmpty()) m_detailLine = detailLine;
}

void OverlayRenderer::setLowerThird(const QString& title, const QString& subtitle) {
    m_lowerThirdTitle = title;
    m_lowerThirdSub = subtitle;
}

void OverlayRenderer::clearLowerThird() {
    m_lowerThirdTitle.clear();
    m_lowerThirdSub.clear();
}

void OverlayRenderer::triggerEventBanner(const QString& bannerText, const QString& accentHex) {
    m_eventBanner = bannerText;
    m_eventAccent = accentHex;
}

void OverlayRenderer::clearEventBanner() {
    m_eventBanner.clear();
}

void OverlayRenderer::setOfflineIndicator(bool offline) {
    m_offline = offline;
}

void OverlayRenderer::startAnimatedEvent(const QString& eventCode, const QString& title, const QString& subtitle) {
    m_eventAnimActive = true;
    m_eventCode = eventCode.trimmed().toUpper();
    m_eventTitle = title.trimmed().isEmpty() ? m_eventCode : title.trimmed();
    m_eventSub = subtitle.trimmed();
    m_eventProgress = 0.0f;
}

void OverlayRenderer::setEventProgress(float progress01) {
    m_eventProgress = clamp01(progress01);
}

void OverlayRenderer::clearAnimatedEvent() {
    m_eventAnimActive = false;
    m_eventCode.clear();
    m_eventTitle.clear();
    m_eventSub.clear();
    m_eventProgress = 0.0f;
}

void OverlayRenderer::startSplashStinger(SplashType type, const QString& title, const QString& subtitle) {
    m_splashType = type;
    m_splashTitle = title;
    m_splashSub = subtitle;
    m_splashProgress = 0.0f;
}

void OverlayRenderer::setSplashProgress(float progress01) {
    m_splashProgress = clamp01(progress01);
}

void OverlayRenderer::clearSplashStinger() {
    m_splashType = SplashType::None;
    m_splashTitle.clear();
    m_splashSub.clear();
    m_splashProgress = 0.0f;
}

void OverlayRenderer::setReplayBug(bool active, const QString& label) {
    m_replayBugActive = active;
    m_replayBugLabel = label.trimmed().isEmpty() ? QString("REPLAY") : label.trimmed();
}

cc::VideoFrame OverlayRenderer::renderFrame() const {
    QImage img(m_width, m_height, QImage::Format_ARGB32);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const ThemePalette pal = paletteForTheme(m_theme);
    const QColor bgColor = pal.bgColor;
    const QColor accentColor = pal.accent;
    const QColor textPrimary = pal.textPrimary;
    const QColor textMuted = pal.textMuted;
    const QColor textAccent = pal.textAccent;
    const int radius = pal.radius;

    if (m_scoreBarVisible) {
        // Top-right broadcast bug (only shown when score bar is active)
        const QRect bugRect(m_width - 254, 22, 230, 36);
        QPainterPath bugPath;
        bugPath.addRoundedRect(bugRect, 8, 8);
        p.fillPath(bugPath, bgColor);
        p.setPen(accentColor);
        p.drawPath(bugPath);

        p.setBrush(m_offline ? QColor("#F59E0B") : QColor("#EF4444"));
        p.setPen(Qt::NoPen);
        p.drawEllipse(bugRect.left() + 14, bugRect.top() + 12, 12, 12);

        p.setPen(textPrimary);
        p.setFont(QFont("Segoe UI", 10, QFont::Bold));
        p.drawText(bugRect.adjusted(34, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   m_offline ? "LOCAL CACHE • LIVE" : "CRICKETCORE PRO");

        if (m_theme == OverlayTheme::Compact) {
            const QRect cornerRect(36, m_height - 108, 430, 76);
            QPainterPath cp;
            cp.addRoundedRect(cornerRect, 10, 10);
            p.fillPath(cp, bgColor);
            QPainterPath stripe;
            stripe.addRoundedRect(QRect(cornerRect.left(), cornerRect.top(), 7, cornerRect.height()), 3, 3);
            p.fillPath(stripe, accentColor);

            p.setPen(textMuted);
            p.setFont(QFont("Segoe UI", 9, QFont::Bold));
            p.drawText(cornerRect.adjusted(20, 8, -14, -44), Qt::AlignVCenter | Qt::AlignLeft,
                       m_teamA.toUpper() + " vs " + m_teamB.toUpper());

            p.setPen(textPrimary);
            p.setFont(QFont("Segoe UI", 19, QFont::Bold));
            p.drawText(cornerRect.adjusted(20, 26, -14, -18), Qt::AlignVCenter | Qt::AlignLeft, m_scoreLine);

            p.setPen(textAccent);
            p.setFont(QFont("Segoe UI", 9, QFont::DemiBold));
            p.drawText(cornerRect.adjusted(20, 52, -14, -4), Qt::AlignVCenter | Qt::AlignLeft, m_detailLine);
        } else {
            const int marginX = (m_theme == OverlayTheme::Floating) ? 110 : 56;
            const int barW = m_width - marginX * 2;
            const int barH = (m_theme == OverlayTheme::Sleek) ? 68 : 80;
            const int bottomGap = (m_theme == OverlayTheme::Floating) ? 34 : 24;
            const QRect barRect(marginX, m_height - barH - bottomGap, barW, barH);

            QPainterPath barPath;
            barPath.addRoundedRect(barRect, radius, radius);
            p.fillPath(barPath, bgColor);

            if (m_theme == OverlayTheme::Glass) {
                p.setPen(QColor(255, 255, 255, 70));
                p.drawPath(barPath);
            }

            QPainterPath accentPath;
            accentPath.addRoundedRect(QRect(barRect.left(), barRect.top(), 8, barH), 4, 4);
            p.fillPath(accentPath, accentColor);

            p.setPen(textMuted);
            p.setFont(QFont("Segoe UI", 10, QFont::DemiBold));
            p.drawText(barRect.adjusted(24, 6, -380, -barH + 26), Qt::AlignVCenter | Qt::AlignLeft,
                       m_teamA.toUpper() + "  vs  " + m_teamB.toUpper());

            p.setPen(textPrimary);
            p.setFont(QFont("Segoe UI", 21, QFont::Bold));
            p.drawText(barRect.adjusted(24, 22, -380, -20), Qt::AlignVCenter | Qt::AlignLeft, m_scoreLine);

            p.setPen(textMuted);
            p.setFont(QFont("Segoe UI", 9, QFont::DemiBold));
            p.drawText(barRect.adjusted(24, barH - 24, -380, -4), Qt::AlignVCenter | Qt::AlignLeft, m_detailLine);

            p.setPen(textAccent);
            p.setFont(QFont("Segoe UI", 11, QFont::Bold));
            p.drawText(barRect.adjusted(barW - 380, 0, -24, 0), Qt::AlignVCenter | Qt::AlignRight, m_subLine);
        }
    }

    // Lower-Third Banner (synced from Scoring Console Commentator / Custom Message or manual)
    if (!m_lowerThirdTitle.isEmpty()) {
        const QRect ltRect(60, m_height - 190, 540, 68);
        QPainterPath ltPath;
        ltPath.addRoundedRect(ltRect, 10, 10);
        p.fillPath(ltPath, bgColor);
        p.fillRect(QRect(ltRect.left(), ltRect.top(), 6, ltRect.height()), accentColor);

        p.setPen(textPrimary);
        p.setFont(QFont("Segoe UI", 15, QFont::Bold));
        p.drawText(ltRect.adjusted(20, 8, -16, -32), Qt::AlignVCenter | Qt::AlignLeft, m_lowerThirdTitle);

        p.setPen(textAccent);
        p.setFont(QFont("Segoe UI", 10, QFont::DemiBold));
        p.drawText(ltRect.adjusted(20, 36, -16, -8), Qt::AlignVCenter | Qt::AlignLeft, m_lowerThirdSub);
    }

    // Legacy static banner fallback (only when animated stinger layer is not active)
    if (!m_eventBanner.isEmpty() && !m_eventAnimActive) {
        const QRect bannerRect((m_width - 480) / 2, m_height - 196, 480, 66);
        QPainterPath bPath;
        bPath.addRoundedRect(bannerRect, 14, 14);
        p.fillPath(bPath, QColor(m_eventAccent));
        p.setPen(Qt::white);
        p.setFont(QFont("Segoe UI", 24, QFont::Black));
        p.drawText(bannerRect, Qt::AlignCenter, m_eventBanner);
    }

    p.end();

    cc::VideoFrame frame;
    frame.width = static_cast<uint32_t>(m_width);
    frame.height = static_cast<uint32_t>(m_height);
    frame.stride = static_cast<uint32_t>(img.bytesPerLine());
    frame.format = cc::PixelFormat::BGRA8;
    frame.data.resize(static_cast<size_t>(img.sizeInBytes()));
    std::memcpy(frame.data.data(), img.constBits(), frame.data.size());
    return frame;
}

cc::VideoFrame OverlayRenderer::renderStingerFrame() const {
    QImage img(m_width, m_height, QImage::Format_ARGB32);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const ThemePalette pal = paletteForTheme(m_theme);
    const qreal W = static_cast<qreal>(m_width);
    const qreal H = static_cast<qreal>(m_height);

    // -------------------------------------------------------------------------
    // 1. Persistent Theme-Matched Replay Corner Bug (while replay is on-air)
    // -------------------------------------------------------------------------
    if (m_replayBugActive) {
        const QRectF bugRect(28.0, 24.0, 215.0, 40.0);
        QPainterPath bugPath;
        bugPath.addRoundedRect(bugRect, std::min(pal.radius, 12), std::min(pal.radius, 12));
        p.fillPath(bugPath, withAlpha(pal.bgColor, 232));

        // Left accent ribbon
        QPainterPath ribbon;
        ribbon.addRoundedRect(QRectF(bugRect.left(), bugRect.top(), 7.0, bugRect.height()), 3.0, 3.0);
        p.fillPath(ribbon, pal.accent);

        p.setPen(QPen(withAlpha(pal.accent, 190), 1.5));
        p.drawPath(bugPath);

        // Pulsing dot
        p.setPen(Qt::NoPen);
        p.setBrush(pal.accent2);
        p.drawEllipse(QPointF(bugRect.left() + 24.0, bugRect.center().y()), 5.5, 5.5);

        p.setPen(pal.textPrimary);
        p.setFont(QFont("Segoe UI", 11, QFont::Black));
        p.drawText(bugRect.adjusted(38, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, m_replayBugLabel.toUpper());
    }

    // -------------------------------------------------------------------------
    // 2. Theme-Matched Animated Event Overlay (SIX / FOUR / WICKET)
    // -------------------------------------------------------------------------
    if (m_eventAnimActive) {
        const float t = m_eventProgress;
        const float enter = easeOutCubic(t / 0.18f);
        const float exit = (t > 0.80f) ? easeInCubic((t - 0.80f) / 0.20f) : 0.0f;
        const float vis = clamp01(enter * (1.0f - exit));

        const bool isSix = m_eventCode.contains("SIX") || m_eventTitle.contains("SIX", Qt::CaseInsensitive);
        const bool isWicket = m_eventCode.contains("WICKET") || m_eventTitle.contains("WICKET", Qt::CaseInsensitive);
        const bool isFour = m_eventCode.contains("FOUR") || m_eventTitle.contains("FOUR", Qt::CaseInsensitive);

        const QString badgeChar = isSix ? "6" : (isWicket ? "W" : (isFour ? "4" : "!"));
        const QString subText = m_eventSub.isEmpty()
            ? (isSix ? "MAXIMUM  •  OVER THE ROPE" : (isWicket ? "OUT  •  BREAKTHROUGH" : (isFour ? "BOUNDARY  •  CRACKING SHOT" : "LIVE MATCH EVENT")))
            : m_eventSub;

        // Event accent tint harmonized with the active scoreboard theme
        QColor evPrimary = pal.accent;
        QColor evSecondary = pal.accent2;
        if (isWicket) {
            evPrimary = QColor("#EF4444");
            evSecondary = pal.accent;
        } else if (isFour && !pal.isLight) {
            evSecondary = QColor("#38BDF8");
        }

        // Choose distinct theme-matched animation choreography based on selected Scoreboard Theme:
        //  - CricketCore, PrismPro, Hd720p -> DIAGONAL SLASH across the screen
        //  - WorldCupT20, Floating         -> LIGHTNING BOLT striking down from top
        //  - Sleek, Compact                -> SIDE POWER SLIDE-IN with kinetic speed lines
        //  - Glass                         -> FROSTED GLASS SWEEP with specular sheen
        if (m_theme == OverlayTheme::WorldCupT20 || m_theme == OverlayTheme::Floating) {
            // === LIGHTNING BOLT STRIKE CHOREOGRAPHY ===
            const float strikeReveal = clamp01(t / 0.14f);
            const float strikeAlpha = (t < 0.35f)
                ? (1.0f - clamp01((t - 0.14f) / 0.21f))
                : (t > 0.48f && t < 0.62f ? 0.55f * (1.0f - std::abs(t - 0.55f) / 0.07f) : 0.0f);

            // Screen impact flash at bolt touchdown
            if (t >= 0.09f && t <= 0.24f) {
                const float flash = 1.0f - std::abs(t - 0.14f) / 0.10f;
                if (flash > 0.0f) {
                    QRadialGradient flashGrad(W * 0.5, H * 0.52, W * 0.55);
                    flashGrad.setColorAt(0.0, withAlpha(evSecondary, static_cast<int>(130 * flash)));
                    flashGrad.setColorAt(0.5, withAlpha(evPrimary, static_cast<int>(65 * flash)));
                    flashGrad.setColorAt(1.0, Qt::transparent);
                    p.fillRect(QRectF(0, 0, W, H), flashGrad);
                }
            }

            // Primary + twin flanking lightning bolts coming down from top of screen
            const qreal targetY = H * 0.50;
            drawLightningBolt(p, W * 0.50, 0.0, W * 0.50, targetY, 46.0, evSecondary, strikeReveal, strikeAlpha, 1);
            if (isSix) {
                drawLightningBolt(p, W * 0.34, 0.0, W * 0.45, targetY, 34.0, evPrimary, strikeReveal, strikeAlpha * 0.85f, 3);
                drawLightningBolt(p, W * 0.66, 0.0, W * 0.55, targetY, 34.0, evPrimary, strikeReveal, strikeAlpha * 0.85f, 5);
            }

            // Expanding electric shockwave rings from impact point
            if (t >= 0.11f && t <= 0.52f) {
                const float ringT = clamp01((t - 0.11f) / 0.41f);
                const qreal r1 = 60.0 + easeOutCubic(ringT) * 340.0;
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(withAlpha(evSecondary, static_cast<int>(210 * (1.0f - ringT))), 5.0));
                p.drawEllipse(QPointF(W * 0.5, targetY), r1, r1 * 0.55);
                p.setPen(QPen(withAlpha(evPrimary, static_cast<int>(170 * (1.0f - ringT))), 3.0));
                p.drawEllipse(QPointF(W * 0.5, targetY), r1 * 0.72, r1 * 0.40);
            }

            // Centerpiece card pops out of the lightning strike
            const float popScale = (t < 0.22f) ? easeOutBack(t / 0.22f) : (1.0f - 0.15f * exit);
            p.save();
            p.translate(W * 0.5, targetY);
            p.scale(popScale, popScale);
            p.setOpacity(vis);

            const qreal cardW = (m_theme == OverlayTheme::Floating) ? 620.0 : 660.0;
            const qreal cardH = 148.0;
            const QRectF cardRect(-cardW * 0.5, -cardH * 0.5, cardW, cardH);

            // Outer neon halo
            QPainterPath haloPath;
            haloPath.addRoundedRect(cardRect.adjusted(-8, -8, 8, 8), pal.radius + 6, pal.radius + 6);
            p.fillPath(haloPath, withAlpha(evPrimary, 95));

            // Main card fill
            QLinearGradient cardGrad(cardRect.topLeft(), cardRect.bottomRight());
            cardGrad.setColorAt(0.0, pal.bgDeep);
            cardGrad.setColorAt(0.55, pal.bgColor);
            cardGrad.setColorAt(1.0, withAlpha(evPrimary.darker(160), 245));
            QPainterPath cardPath;
            cardPath.addRoundedRect(cardRect, pal.radius, pal.radius);
            p.fillPath(cardPath, cardGrad);
            p.setPen(QPen(evSecondary, 3.0));
            p.drawPath(cardPath);

            // Glowing emblem medallion on left
            const QRectF emblemRect(cardRect.left() + 24, cardRect.top() + 22, 104, 104);
            QRadialGradient embGrad(emblemRect.center(), 58.0);
            embGrad.setColorAt(0.0, evSecondary);
            embGrad.setColorAt(0.65, evPrimary);
            embGrad.setColorAt(1.0, evPrimary.darker(140));
            p.setPen(QPen(Qt::white, 2.5));
            p.setBrush(embGrad);
            p.drawEllipse(emblemRect);

            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 44, QFont::Black));
            p.drawText(emblemRect, Qt::AlignCenter, badgeChar);

            // Title & Subtitle
            const QRectF textArea(emblemRect.right() + 24, cardRect.top() + 18, cardW - 170, cardH - 36);
            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 36, QFont::Black));
            p.drawText(textArea.adjusted(0, 0, 0, -34), Qt::AlignVCenter | Qt::AlignLeft, m_eventTitle.toUpper());

            p.setPen(evSecondary);
            p.setFont(QFont("Segoe UI", 12, QFont::Bold));
            p.drawText(textArea.adjusted(2, 68, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, subText.toUpper());

            p.restore();
        } else if (m_theme == OverlayTheme::Sleek || m_theme == OverlayTheme::Compact) {
            // === SIDE POWER SLIDE-IN CHOREOGRAPHY ===
            const float slideIn = easeOutCubic(t / 0.18f);
            const float slideOut = (t > 0.80f) ? easeInCubic((t - 0.80f) / 0.20f) : 0.0f;
            const qreal offsetX = -W * 0.65 * (1.0 - slideIn) - W * 0.65 * slideOut;

            p.save();
            p.setOpacity(vis);

            // High-speed kinetic streaks shooting in from the left edge
            const qreal cy = (m_theme == OverlayTheme::Compact) ? (H * 0.66) : (H * 0.56);
            for (int i = 0; i < 6; ++i) {
                const qreal sy = cy - 72.0 + i * 28.0;
                const qreal len = 180.0 + ((i * 97) % 240);
                const qreal sx = offsetX + 20.0 + i * 45.0 + t * 220.0;
                p.setPen(Qt::NoPen);
                p.setBrush(withAlpha((i % 2 == 0) ? evPrimary : evSecondary, 130));
                p.drawRoundedRect(QRectF(sx, sy, len, (i % 2 == 0) ? 4.0 : 2.5), 2.0, 2.0);
            }

            // Angled broadcast blade entering from the left side
            const qreal bladeW = (m_theme == OverlayTheme::Compact) ? 540.0 : 680.0;
            const qreal bladeH = (m_theme == OverlayTheme::Compact) ? 104.0 : 124.0;
            const qreal bx = 36.0 + offsetX;
            const qreal by = cy - bladeH * 0.5;
            const qreal slant = 32.0;

            QPolygonF blade;
            blade << QPointF(bx, by)
                  << QPointF(bx + bladeW, by)
                  << QPointF(bx + bladeW - slant, by + bladeH)
                  << QPointF(bx, by + bladeH);

            QLinearGradient bladeGrad(bx, by, bx + bladeW, by);
            bladeGrad.setColorAt(0.0, pal.bgDeep);
            bladeGrad.setColorAt(0.75, pal.bgColor);
            bladeGrad.setColorAt(1.0, withAlpha(evPrimary, 235));
            p.setPen(Qt::NoPen);
            p.setBrush(bladeGrad);
            p.drawPolygon(blade);

            // Glowing top & bottom trim lines
            p.setPen(QPen(evPrimary, 3.0));
            p.drawLine(QPointF(bx, by), QPointF(bx + bladeW, by));
            p.setPen(QPen(evSecondary, 2.0));
            p.drawLine(QPointF(bx, by + bladeH), QPointF(bx + bladeW - slant, by + bladeH));

            // Leading angled accent chevron block on left
            QPolygonF leadBlock;
            leadBlock << QPointF(bx, by)
                      << QPointF(bx + 110.0, by)
                      << QPointF(bx + 86.0, by + bladeH)
                      << QPointF(bx, by + bladeH);
            p.setPen(Qt::NoPen);
            p.setBrush(evPrimary);
            p.drawPolygon(leadBlock);

            // Secondary trailing chevron slices on right
            for (int c = 0; c < 2; ++c) {
                const qreal cx = bx + bladeW + 10.0 + c * 20.0;
                QPolygonF chev;
                chev << QPointF(cx, by)
                     << QPointF(cx + 12.0, by)
                     << QPointF(cx + 12.0 - slant, by + bladeH)
                     << QPointF(cx - slant, by + bladeH);
                p.setBrush(withAlpha((c == 0) ? evSecondary : evPrimary, 210 - c * 60));
                p.drawPolygon(chev);
            }

            // Big badge character
            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 46, QFont::Black));
            p.drawText(QRectF(bx, by, 96.0, bladeH), Qt::AlignCenter, badgeChar);

            // Title & Subtitle
            p.setPen(pal.textPrimary);
            p.setFont(QFont("Segoe UI", (m_theme == OverlayTheme::Compact) ? 28 : 34, QFont::Black));
            p.drawText(QRectF(bx + 124.0, by + 10.0, bladeW - 155.0, bladeH * 0.56),
                       Qt::AlignVCenter | Qt::AlignLeft, m_eventTitle.toUpper());

            p.setPen(evSecondary);
            p.setFont(QFont("Segoe UI", 11, QFont::Bold));
            p.drawText(QRectF(bx + 126.0, by + bladeH * 0.58, bladeW - 165.0, bladeH * 0.34),
                       Qt::AlignVCenter | Qt::AlignLeft, subText.toUpper());

            p.restore();
        } else if (m_theme == OverlayTheme::Glass) {
            // === FROSTED GLASS SWEEP CHOREOGRAPHY ===
            const float scale = (t < 0.20f) ? easeOutBack(t / 0.20f) : 1.0f;
            p.save();
            p.setOpacity(vis);

            // Translucent floating glass shards flanking the centerpiece
            const qreal cy = H * 0.50;
            for (int i = -2; i <= 2; ++i) {
                if (i == 0) continue;
                const qreal drift = (t - 0.5) * 35.0 * i;
                const qreal sx = W * 0.5 + i * 240.0 + drift;
                const qreal sy = cy + (i % 2 == 0 ? -70.0 : 65.0);
                QPolygonF shard;
                shard << QPointF(sx - 44, sy - 16)
                      << QPointF(sx + 54, sy - 28)
                      << QPointF(sx + 34, sy + 24)
                      << QPointF(sx - 58, sy + 18);
                p.setBrush(withAlpha(evPrimary, 45));
                p.setPen(QPen(withAlpha(QColor(255, 255, 255), 110), 1.5));
                p.drawPolygon(shard);
            }

            p.translate(W * 0.5, cy);
            p.scale(scale, scale);

            const QRectF glassRect(-330.0, -72.0, 660.0, 144.0);
            QPainterPath glassPath;
            glassPath.addRoundedRect(glassRect, 20.0, 20.0);

            QLinearGradient gFill(glassRect.topLeft(), glassRect.bottomRight());
            gFill.setColorAt(0.0, QColor(15, 23, 42, 205));
            gFill.setColorAt(0.5, QColor(30, 41, 59, 185));
            gFill.setColorAt(1.0, withAlpha(evPrimary, 120));
            p.fillPath(glassPath, gFill);

            // Diagonal specular reflection sheen sweeping across the glass card
            p.save();
            p.setClipPath(glassPath);
            const qreal sheenX = -460.0 + t * 1120.0;
            QPolygonF sheen;
            sheen << QPointF(sheenX, -90.0) << QPointF(sheenX + 90.0, -90.0)
                  << QPointF(sheenX + 20.0, 90.0) << QPointF(sheenX - 70.0, 90.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 65));
            p.drawPolygon(sheen);
            p.restore();

            p.setPen(QPen(QColor(255, 255, 255, 165), 2.0));
            p.drawPath(glassPath);

            // Cyan frosted emblem
            const QRectF emb(glassRect.left() + 24, glassRect.top() + 22, 100, 100);
            QPainterPath embPath;
            embPath.addRoundedRect(emb, 18.0, 18.0);
            p.fillPath(embPath, withAlpha(evPrimary, 220));
            p.setPen(QPen(Qt::white, 2.0));
            p.drawPath(embPath);

            p.setPen(QColor("#0F172A"));
            p.setFont(QFont("Segoe UI", 46, QFont::Black));
            p.drawText(emb, Qt::AlignCenter, badgeChar);

            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 35, QFont::Black));
            p.drawText(QRectF(emb.right() + 24, glassRect.top() + 20, 480, 68),
                       Qt::AlignVCenter | Qt::AlignLeft, m_eventTitle.toUpper());

            p.setPen(pal.textAccent);
            p.setFont(QFont("Segoe UI", 12, QFont::Bold));
            p.drawText(QRectF(emb.right() + 26, glassRect.top() + 86, 480, 34),
                       Qt::AlignVCenter | Qt::AlignLeft, subText.toUpper());

            p.restore();
        } else {
            // === DIAGONAL SLASH ACROSS THE SCREEN CHOREOGRAPHY (CricketCore, PrismPro, Hd720p) ===
            const float slashIn = easeOutCubic(t / 0.16f);
            const float slashOut = (t > 0.80f) ? easeInCubic((t - 0.80f) / 0.20f) : 0.0f;

            p.save();
            p.setOpacity(vis);

            // Full-screen twin diagonal slash ribbons slicing across 16:9 canvas
            const qreal slashProgress = slashIn - slashOut * 0.6;
            const qreal sweepShift = (1.0 - slashProgress) * W * 1.15;

            auto drawDiagonalRibbon = [&](qreal yOffset, qreal thickness, const QColor& col) {
                QPolygonF poly;
                poly << QPointF(-160.0 - sweepShift, H * 0.78 + yOffset)
                     << QPointF(W + 160.0 - sweepShift, H * 0.22 + yOffset)
                     << QPointF(W + 160.0 - sweepShift, H * 0.22 + yOffset + thickness)
                     << QPointF(-160.0 - sweepShift, H * 0.78 + yOffset + thickness);
                p.setPen(Qt::NoPen);
                p.setBrush(col);
                p.drawPolygon(poly);
            };

            // Wide background slash + razor bright accent slashes
            drawDiagonalRibbon(-95.0, 190.0, withAlpha(pal.bgDeep, pal.isLight ? 215 : 210));
            drawDiagonalRibbon(-112.0, 14.0, evPrimary);
            drawDiagonalRibbon(98.0, 10.0, evSecondary);

            // Extra prism burst rays for PrismPro
            if (m_theme == OverlayTheme::PrismPro && isSix) {
                for (int r = 0; r < 5; ++r) {
                    const qreal ry = -160.0 + r * 80.0;
                    drawDiagonalRibbon(ry, 4.0, withAlpha(pal.accent2, 135));
                }
            }

            // Skewed central broadcast crest
            const qreal cardW = 680.0;
            const qreal cardH = 140.0;
            const qreal cx = W * 0.5 + (1.0 - slashIn) * -280.0 + slashOut * 320.0;
            const qreal cy = H * 0.50;
            const qreal skew = 34.0;

            QPolygonF crest;
            crest << QPointF(cx - cardW * 0.5 + skew, cy - cardH * 0.5)
                  << QPointF(cx + cardW * 0.5 + skew, cy - cardH * 0.5)
                  << QPointF(cx + cardW * 0.5 - skew, cy + cardH * 0.5)
                  << QPointF(cx - cardW * 0.5 - skew, cy + cardH * 0.5);

            QLinearGradient crestGrad(cx - cardW * 0.5, cy, cx + cardW * 0.5, cy);
            crestGrad.setColorAt(0.0, pal.bgColor);
            crestGrad.setColorAt(0.75, pal.bgDeep);
            crestGrad.setColorAt(1.0, withAlpha(evPrimary, 230));
            p.setBrush(crestGrad);
            p.setPen(QPen(evPrimary, 3.0));
            p.drawPolygon(crest);

            // Left skewed emblem block
            QPolygonF embPoly;
            embPoly << QPointF(cx - cardW * 0.5 + skew, cy - cardH * 0.5)
                    << QPointF(cx - cardW * 0.5 + 148.0 + skew, cy - cardH * 0.5)
                    << QPointF(cx - cardW * 0.5 + 148.0 - skew, cy + cardH * 0.5)
                    << QPointF(cx - cardW * 0.5 - skew, cy + cardH * 0.5);
            p.setPen(Qt::NoPen);
            p.setBrush(evPrimary);
            p.drawPolygon(embPoly);

            // Emblem number/letter
            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 52, QFont::Black));
            p.drawText(QRectF(cx - cardW * 0.5 + 8.0, cy - cardH * 0.5, 134.0, cardH), Qt::AlignCenter, badgeChar);

            // Main Title + Sub-caption
            p.setPen(pal.textPrimary);
            p.setFont(QFont("Segoe UI", 36, QFont::Black));
            p.drawText(QRectF(cx - cardW * 0.5 + 168.0, cy - cardH * 0.5 + 16.0, cardW - 190.0, 68.0),
                       Qt::AlignVCenter | Qt::AlignLeft, m_eventTitle.toUpper());

            p.setPen(pal.isLight ? pal.accent : evSecondary);
            p.setFont(QFont("Segoe UI", 12, QFont::Bold));
            p.drawText(QRectF(cx - cardW * 0.5 + 160.0, cy + 20.0, cardW - 190.0, 34.0),
                       Qt::AlignVCenter | Qt::AlignLeft, subText.toUpper());

            p.restore();
        }
    }

    // -------------------------------------------------------------------------
    // 3. Full-Screen Theme-Matched Broadcast Splash Stinger
    //    (Replay In / Replay Out / Back to Live / Umpire Review DRS / Stinger)
    // -------------------------------------------------------------------------
    if (m_splashType != SplashType::None) {
        const float t = m_splashProgress;
        // Wipe In: 0.00 -> 0.36 | Full Cover Hold: 0.36 -> 0.64 | Wipe Out: 0.64 -> 1.00
        const float inT = easeOutCubic(t / 0.36f);
        const float outT = (t > 0.64f) ? easeInCubic((t - 0.64f) / 0.36f) : 0.0f;

        QColor spAccent = pal.accent;
        QColor spAccent2 = pal.accent2;
        QString defaultTitle = "INSTANT REPLAY";
        QString defaultSub = "CRICKETCORE BROADCAST STUDIO";

        switch (m_splashType) {
        case SplashType::ReplayIn:
            defaultTitle = "INSTANT REPLAY";
            defaultSub = "MATCH REPLAY  •  CRICKETCORE PRO";
            break;
        case SplashType::ReplayOut:
        case SplashType::BackToLive:
            defaultTitle = "BACK TO LIVE";
            defaultSub = "LIVE MATCH COVERAGE";
            break;
        case SplashType::ReviewDRS:
            defaultTitle = "UMPIRE REVIEW";
            defaultSub = "THIRD UMPIRE  •  DECISION PENDING";
            spAccent2 = QColor("#F59E0B");
            break;
        case SplashType::ThemeStinger:
            defaultTitle = "CRICKETCORE LIVE";
            defaultSub = "BROADCAST TRANSITION";
            break;
        case SplashType::FormatT10:
            defaultTitle = "T10 CRICKET";
            defaultSub = "10-OVER BLITZ  •  LIVE BROADCAST";
            spAccent2 = QColor("#FACC15");
            break;
        case SplashType::FormatT20:
            defaultTitle = "T20 CRICKET";
            defaultSub = "TWENTY20  •  MAXIMUM ACTION";
            spAccent2 = QColor("#EC4899");
            break;
        case SplashType::FormatODI:
            defaultTitle = "LIMITED OVERS";
            defaultSub = "LIMITED OVERS CRICKET  •  LIVE COVERAGE";
            spAccent2 = QColor("#38BDF8");
            break;
        case SplashType::FormatTest:
            defaultTitle = "TEST MATCH";
            defaultSub = "FIVE-DAY CRICKET  •  LIVE COVERAGE";
            spAccent2 = QColor("#EAB308");
            break;
        case SplashType::None:
        default:
            break;
        }

        const QString title = m_splashTitle.trimmed().isEmpty() ? defaultTitle : m_splashTitle.trimmed();
        const QString sub = m_splashSub.trimmed().isEmpty() ? defaultSub : m_splashSub.trimmed();

        // Compute leading/trailing wipe bounds across the 16:9 frame (diagonal skewed wipe)
        // At t=0.0 -> off left; at t=0.36..0.64 -> covers entire frame (0..W); at t=1.0 -> off right
        const qreal slant = (m_theme == OverlayTheme::Sleek || m_theme == OverlayTheme::Compact) ? 90.0 : 210.0;
        const qreal leadX = -slant + inT * (W + slant * 2.0);
        const qreal trailX = -slant + outT * (W + slant * 2.0);

        // Layer A: Outer accent wipe bar (slightly wider than main body)
        auto drawSlantedBand = [&](qreal xLeft, qreal xRight, const QBrush& brush) {
            if (xRight <= xLeft) return;
            QPolygonF poly;
            poly << QPointF(xLeft + slant, 0.0)
                 << QPointF(xRight + slant, 0.0)
                 << QPointF(xRight - slant, H)
                 << QPointF(xLeft - slant, H);
            p.setPen(Qt::NoPen);
            p.setBrush(brush);
            p.drawPolygon(poly);
        };

        // Accent leading/trailing edges
        drawSlantedBand(trailX - 28.0, leadX + 34.0, spAccent2);
        drawSlantedBand(trailX - 14.0, leadX + 18.0, spAccent);

        // Main opaque theme body
        QLinearGradient bodyGrad(0, 0, W, H);
        bodyGrad.setColorAt(0.0, withAlpha(pal.bgDeep, 255));
        bodyGrad.setColorAt(0.5, withAlpha(pal.bgColor, 255));
        bodyGrad.setColorAt(1.0, withAlpha(pal.isLight ? pal.bgDeep : spAccent.darker(260), 255));
        drawSlantedBand(trailX, leadX, bodyGrad);

        // Clip decorative internal motifs & typography to the active wipe body
        QPolygonF clipPoly;
        clipPoly << QPointF(trailX + slant, 0.0)
                 << QPointF(leadX + slant, 0.0)
                 << QPointF(leadX - slant, H)
                 << QPointF(trailX - slant, H);
        QPainterPath clipPath;
        clipPath.addPolygon(clipPoly);

        p.save();
        p.setClipPath(clipPath);

        // Subtle animated diagonal broadcast texture stripes inside the splash
        const qreal stripeShift = t * 180.0;
        p.setPen(Qt::NoPen);
        for (int i = -4; i < 12; ++i) {
            const qreal sx = i * 160.0 + stripeShift;
            QPolygonF st;
            st << QPointF(sx + 160.0, 0.0) << QPointF(sx + 205.0, 0.0)
               << QPointF(sx - 45.0, H) << QPointF(sx - 90.0, H);
            p.setBrush(withAlpha(spAccent, pal.isLight ? 18 : 24));
            p.drawPolygon(st);
        }

        // Theme-specific signature accent inside the splash
        if (m_theme == OverlayTheme::WorldCupT20 || m_theme == OverlayTheme::Floating ||
            m_splashType == SplashType::FormatT10 || m_splashType == SplashType::FormatT20) {
            drawLightningBolt(p, W * 0.16, 0.0, W * 0.24, H, 38.0, spAccent2, 1.0f, 0.55f, 7);
            drawLightningBolt(p, W * 0.84, 0.0, W * 0.76, H, 38.0, spAccent, 1.0f, 0.55f, 11);
        }

        // Extra horizontal speed lines for ultra-fast T10 blitz
        if (m_splashType == SplashType::FormatT10) {
            for (int i = 0; i < 8; ++i) {
                const qreal sy = 75.0 + i * 82.0;
                const qreal sx = -240.0 + std::fmod(t * 1650.0 + i * 210.0, W + 420.0);
                p.setPen(Qt::NoPen);
                p.setBrush(withAlpha((i % 2 == 0) ? spAccent2 : spAccent, 140));
                p.drawRoundedRect(QRectF(sx, sy, 260.0, 4.0), 2.0, 2.0);
            }
        }

        // Top & bottom bold horizontal framing bars
        p.setBrush(spAccent);
        p.drawRect(QRectF(0.0, 0.0, W, 10.0));
        p.drawRect(QRectF(0.0, H - 10.0, W, 10.0));

        // Central Splash Graphic & Typography
        const float textAlpha = clamp01(easeOutCubic((t - 0.12f) / 0.18f) * (1.0f - easeInCubic((t - 0.68f) / 0.18f)));
        p.setOpacity(textAlpha);

        const qreal cx = W * 0.5;
        const qreal cy = H * 0.5;

        // Top icon / indicator above title
        if (m_splashType == SplashType::ReplayIn || m_splashType == SplashType::ReplayOut) {
            // Rotating broadcast replay ring icon
            p.save();
            p.translate(cx, cy - 108.0);
            p.rotate(t * 220.0);
            p.setPen(QPen(spAccent, 6.0, Qt::SolidLine, Qt::RoundCap));
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(-34, -34, 68, 68), 30 * 16, 290 * 16);
            p.setPen(QPen(spAccent2, 3.5, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(-22, -22, 44, 44), 190 * 16, 240 * 16);
            p.restore();
        } else if (m_splashType == SplashType::BackToLive) {
            // Pulsing LIVE pill
            const QRectF livePill(cx - 72, cy - 134, 144, 38);
            QPainterPath lp;
            lp.addRoundedRect(livePill, 19, 19);
            p.fillPath(lp, QColor("#DC2626"));
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(livePill.left() + 26, livePill.center().y()), 6.5, 6.5);
            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 14, QFont::Black));
            p.drawText(livePill.adjusted(36, 0, -10, 0), Qt::AlignVCenter | Qt::AlignLeft, "ON AIR");
        } else if (m_splashType == SplashType::ReviewDRS) {
            // DRS Target Reticle
            p.save();
            p.translate(cx, cy - 108.0);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(spAccent2, 3.5));
            p.drawEllipse(QPointF(0, 0), 32, 32);
            p.setPen(QPen(spAccent, 2.5));
            p.drawEllipse(QPointF(0, 0), 18, 18);
            p.drawLine(-44, 0, -14, 0);
            p.drawLine(14, 0, 44, 0);
            p.drawLine(0, -44, 0, -14);
            p.drawLine(0, 14, 0, 44);
            p.restore();
        } else if (m_splashType == SplashType::FormatT10 || m_splashType == SplashType::FormatT20 ||
                   m_splashType == SplashType::FormatODI || m_splashType == SplashType::FormatTest) {
            // Format Emblem Badge (T10 / T20 / ODI / TEST with cricket ball motif)
            const QString badgeTxt = (m_splashType == SplashType::FormatT10) ? "T10"
                                   : (m_splashType == SplashType::FormatT20) ? "T20"
                                   : (m_splashType == SplashType::FormatODI) ? "LO"
                                                                             : "TEST";
            const QRectF pill(cx - 86, cy - 144, 172, 54);
            QPainterPath pp;
            pp.addRoundedRect(pill, 27, 27);
            QLinearGradient pg(pill.topLeft(), pill.bottomRight());
            pg.setColorAt(0.0, (m_splashType == SplashType::FormatTest) ? QColor("#991B1B") : spAccent);
            pg.setColorAt(1.0, (m_splashType == SplashType::FormatTest) ? QColor("#DC2626") : spAccent2);
            p.fillPath(pp, pg);
            p.setPen(QPen(Qt::white, 2.5));
            p.drawPath(pp);

            // Subtle stitched cricket ball seam arcs on Test / ODI badges
            if (m_splashType == SplashType::FormatTest || m_splashType == SplashType::FormatODI) {
                p.setPen(QPen(QColor(255, 255, 255, 140), 1.6, Qt::DashLine));
                p.drawArc(pill.adjusted(8, 6, -124, -6), -60 * 16, 120 * 16);
                p.drawArc(pill.adjusted(124, 6, -8, -6), 120 * 16, 120 * 16);
            }

            p.setPen(Qt::white);
            p.setFont(QFont("Segoe UI", 22, QFont::Black));
            p.drawText(pill, Qt::AlignCenter, badgeTxt);
        }

        // Bold broadcast title with accent drop-shadow
        p.setFont(QFont("Segoe UI", 56, QFont::Black));
        p.setPen(withAlpha(spAccent, 130));
        p.drawText(QRectF(40, cy - 52, W - 80, 96).translated(4, 4), Qt::AlignCenter, title.toUpper());
        p.setPen(pal.textPrimary);
        p.drawText(QRectF(40, cy - 52, W - 80, 96), Qt::AlignCenter, title.toUpper());

        // Accent divider bar under title
        const qreal divW = 360.0 * clamp01(textAlpha * 1.2f);
        p.setPen(Qt::NoPen);
        p.setBrush(spAccent);
        p.drawRoundedRect(QRectF(cx - divW * 0.5, cy + 52, divW, 6.0), 3.0, 3.0);

        // Subtitle
        p.setPen(pal.isLight ? pal.accent : spAccent2);
        p.setFont(QFont("Segoe UI", 16, QFont::Bold));
        p.drawText(QRectF(40, cy + 70, W - 80, 40), Qt::AlignCenter, sub.toUpper());

        p.restore();
    }

    p.end();

    cc::VideoFrame frame;
    frame.width = static_cast<uint32_t>(m_width);
    frame.height = static_cast<uint32_t>(m_height);
    frame.stride = static_cast<uint32_t>(img.bytesPerLine());
    frame.format = cc::PixelFormat::BGRA8;
    frame.data.resize(static_cast<size_t>(img.sizeInBytes()));
    std::memcpy(frame.data.data(), img.constBits(), frame.data.size());
    return frame;
}
