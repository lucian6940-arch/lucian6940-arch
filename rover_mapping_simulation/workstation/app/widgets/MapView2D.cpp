#include "MapView2D.h"

#include "RoverModel.h"
#include "SensorColors.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>

MapView2D::MapView2D(const RoverModel* model, QWidget* parent)
    : QWidget(parent)
    , m_model(model)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMouseTracking(false);
    setMinimumSize(300, 240);
}

void MapView2D::setFollow(bool on)
{
    if (m_follow == on)
        return;
    m_follow = on;
    emit followChanged(on);
    update();
}

QPointF MapView2D::toScreen(double x_mm, double y_mm) const
{
    return {width() / 2.0 + (x_mm - m_center_mm.x()) * m_pxPerMm,
            height() / 2.0 - (y_mm - m_center_mm.y()) * m_pxPerMm};
}

QPointF MapView2D::toWorld(const QPointF& px) const
{
    return {m_center_mm.x() + (px.x() - width() / 2.0) / m_pxPerMm,
            m_center_mm.y() - (px.y() - height() / 2.0) / m_pxPerMm};
}

void MapView2D::paintEvent(QPaintEvent*)
{
    const auto& st = m_model->state();
    const auto& cfg = m_model->config();
    if (m_follow)
        m_center_mm = {st.pose.x_mm, st.pose.y_mm};

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    p.fillRect(rect(), pal.base());

    // Grid: 100 mm minor (only when zoomed in), 1 m major.
    const QPointF w0 = toWorld({0, double(height())});
    const QPointF w1 = toWorld({double(width()), 0});
    QColor minor = pal.color(QPalette::Text);
    minor.setAlphaF(0.06f);
    QColor major = pal.color(QPalette::Text);
    major.setAlphaF(0.18f);
    for (const double step : {100.0, 1000.0}) {
        if (step * m_pxPerMm < 6.0)
            continue;
        p.setPen(QPen(step < 500 ? minor : major, 1));
        for (double x = std::floor(w0.x() / step) * step; x <= w1.x(); x += step)
            p.drawLine(toScreen(x, w0.y()), toScreen(x, w1.y()));
        for (double y = std::floor(w0.y() / step) * step; y <= w1.y(); y += step)
            p.drawLine(toScreen(w0.x(), y), toScreen(w1.x(), y));
    }

    // Origin marker.
    p.setPen(QPen(QColor(220, 60, 60, 160), 1.5));
    p.drawLine(toScreen(0, 0), toScreen(300, 0));
    p.setPen(QPen(QColor(60, 180, 60, 160), 1.5));
    p.drawLine(toScreen(0, 0), toScreen(0, 300));

    // Points, batched per sensor colour.
    {
        std::vector<QPointF> buckets[rover::proto::kNumRangeSensors];
        const QRectF vis = rect().adjusted(-4, -4, 4, 4);
        for (const auto& mp : m_model->points()) {
            const QPointF s = toScreen(mp.p.x(), mp.p.y());
            if (vis.contains(s))
                buckets[mp.sensor].push_back(s);
        }
        const double dot = std::clamp(m_pxPerMm * 12.0, 2.0, 5.0);
        for (int i = 0; i < rover::proto::kNumRangeSensors; ++i) {
            if (buckets[i].empty())
                continue;
            p.setPen(QPen(sensorColor(i), dot, Qt::SolidLine, Qt::RoundCap));
            p.drawPoints(buckets[i].data(), int(buckets[i].size()));
        }
    }

    // Driven path.
    const auto& path = m_model->path();
    if (path.size() > 1) {
        QPainterPath pp;
        pp.moveTo(toScreen(path[0].x(), path[0].y()));
        for (size_t i = 1; i < path.size(); ++i)
            pp.lineTo(toScreen(path[i].x(), path[i].y()));
        QColor c = pal.color(QPalette::Text);
        c.setAlphaF(0.45f);
        p.setPen(QPen(c, 1.5, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawPath(pp);
    }

    if (!st.valid) {
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter, tr("No telemetry yet — connect to the rover or replay a log"));
        return;
    }

    // Beams as cones (projected onto the floor plane).
    const double half = qDegreesToRadians(double(cfg.beam_half_angle_deg));
    for (int i = 0; i < rover::proto::kNumRangeSensors; ++i) {
        const auto& b = m_model->beams()[size_t(i)];
        if (!b.fitted)
            continue;
        const double horiz = std::hypot(b.dir.x(), b.dir.y());
        if (horiz < 1e-3)
            continue;
        const double heading = std::atan2(b.dir.y(), b.dir.x());
        const double r = b.range_mm * horiz;
        QPainterPath cone;
        cone.moveTo(toScreen(b.origin.x(), b.origin.y()));
        for (int k = 0; k <= 12; ++k) {
            const double a = heading - half + 2.0 * half * k / 12.0;
            cone.lineTo(toScreen(b.origin.x() + r * std::cos(a), b.origin.y() + r * std::sin(a)));
        }
        cone.closeSubpath();
        QColor c = sensorColor(i);
        c.setAlphaF(b.hit ? 0.18f : 0.05f);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(cone);
        if (b.hit) {
            c.setAlphaF(0.9f);
            p.setPen(QPen(c, 1.2));
            p.drawLine(toScreen(b.origin.x(), b.origin.y()),
                       toScreen(b.origin.x() + r * std::cos(heading), b.origin.y() + r * std::sin(heading)));
        }
    }

    // Rover footprint + heading arrow + wheels.
    p.save();
    p.translate(toScreen(st.pose.x_mm, st.pose.y_mm));
    p.rotate(-qRadiansToDegrees(st.pose.theta_rad)); // screen Y is flipped
    p.scale(m_pxPerMm, -m_pxPerMm);                  // now in robot mm, +Y left
    const double L = cfg.footprint_mm.width(), W = cfg.footprint_mm.height();
    QColor body = pal.color(QPalette::Highlight);
    body.setAlphaF(0.35f);
    p.setPen(QPen(pal.color(QPalette::Highlight), 0));
    p.setBrush(body);
    p.drawRect(QRectF(-L / 2, -W / 2, L, W));
    p.setBrush(pal.color(QPalette::Text));
    const double wr = cfg.wheel_diameter_mm / 2, tw = cfg.track_width_mm / 2;
    p.drawRect(QRectF(-wr, tw - 12, 2 * wr, 24));
    p.drawRect(QRectF(-wr, -tw - 12, 2 * wr, 24));
    QPainterPath arrow;
    arrow.moveTo(L / 2 + 60, 0);
    arrow.lineTo(L / 2 - 10, 40);
    arrow.lineTo(L / 2 - 10, -40);
    arrow.closeSubpath();
    p.setBrush(pal.color(QPalette::Highlight));
    p.drawPath(arrow);
    p.restore();

    // Scale bar.
    const double barMm = m_pxPerMm > 0.4 ? 100 : (m_pxPerMm > 0.04 ? 1000 : 5000);
    const QPointF a(12, height() - 14), b(12 + barMm * m_pxPerMm, height() - 14);
    p.setPen(QPen(pal.color(QPalette::Text), 2));
    p.drawLine(a, b);
    p.drawText(QPointF(b.x() + 6, b.y() + 4),
               barMm >= 1000 ? QStringLiteral("%1 m").arg(barMm / 1000) : QStringLiteral("%1 mm").arg(barMm));
    if (!m_follow)
        p.drawText(rect().adjusted(0, 0, -10, -8), Qt::AlignRight | Qt::AlignBottom,
                   tr("double-click to follow rover"));
}

void MapView2D::wheelEvent(QWheelEvent* e)
{
    const QPointF anchor = toWorld(e->position());
    const double f = std::pow(1.0015, e->angleDelta().y());
    m_pxPerMm = std::clamp(m_pxPerMm * f, 0.01, 4.0);
    if (!m_follow) // keep the point under the cursor fixed
        m_center_mm += anchor - toWorld(e->position());
    update();
}

void MapView2D::mousePressEvent(QMouseEvent* e)
{
    m_lastMouse = e->position();
}

void MapView2D::mouseMoveEvent(QMouseEvent* e)
{
    if (!(e->buttons() & Qt::LeftButton))
        return;
    const QPointF d = e->position() - m_lastMouse;
    m_lastMouse = e->position();
    setFollow(false);
    m_center_mm += QPointF(-d.x() / m_pxPerMm, d.y() / m_pxPerMm);
    update();
}

void MapView2D::mouseDoubleClickEvent(QMouseEvent*)
{
    setFollow(true);
}
