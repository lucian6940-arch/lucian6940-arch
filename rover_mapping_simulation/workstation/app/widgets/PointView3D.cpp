#include "PointView3D.h"

#include "RoverModel.h"
#include "SensorColors.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr float kNear_mm = 20.0f;
constexpr int kHeightBins = 16;
constexpr float kHeightMax_mm = 1500.0f;

QColor heightColor(int bin)
{
    // Blue (floor) -> cyan -> green -> yellow -> red (high).
    const float t = float(bin) / float(kHeightBins - 1);
    return QColor::fromHsvF((1.0f - t) * 0.66f, 0.85f, 0.95f);
}
} // namespace

PointView3D::PointView3D(const RoverModel* model, QWidget* parent)
    : QWidget(parent)
    , m_model(model)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(300, 240);
}

void PointView3D::resetCamera()
{
    m_yaw_deg = -135.0f;
    m_elev_deg = 35.0f;
    m_distance_mm = 3500.0f;
    m_follow = true;
    update();
}

QVector3D PointView3D::eye() const
{
    const float yaw = qDegreesToRadians(m_yaw_deg);
    const float el = qDegreesToRadians(m_elev_deg);
    return m_target + m_distance_mm * QVector3D(std::cos(el) * std::cos(yaw),
                                                std::cos(el) * std::sin(yaw),
                                                std::sin(el));
}

QMatrix4x4 PointView3D::viewProjection() const
{
    QMatrix4x4 proj;
    proj.perspective(45.0f, float(width()) / float(std::max(1, height())), kNear_mm, 200000.0f);
    QMatrix4x4 view;
    view.lookAt(eye(), m_target, QVector3D(0, 0, 1));
    return proj * view;
}

bool PointView3D::project(const QMatrix4x4& vp, const QVector3D& p, QPointF& out) const
{
    const QVector4D c = vp.map(QVector4D(p, 1.0f));
    if (c.w() < kNear_mm)
        return false;
    // Perspective divide -> normalised device coords -> pixels.
    out.setX((c.x() / c.w() + 1.0f) * 0.5f * float(width()));
    out.setY((1.0f - c.y() / c.w()) * 0.5f * float(height()));
    return true;
}

void PointView3D::paintEvent(QPaintEvent*)
{
    const auto& st = m_model->state();
    const auto& cfg = m_model->config();
    if (m_follow && st.valid)
        m_target = QVector3D(float(st.pose.x_mm), float(st.pose.y_mm), 0.0f);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(24, 26, 30));
    const QMatrix4x4 vp = viewProjection();

    auto line = [&](const QVector3D& a, const QVector3D& b) {
        QPointF pa, pb;
        if (project(vp, a, pa) && project(vp, b, pb))
            p.drawLine(pa, pb);
    };

    // Floor grid, 1 m, snapped around the target.
    p.setPen(QPen(QColor(255, 255, 255, 28), 1));
    const float gx = std::round(m_target.x() / 1000.0f) * 1000.0f;
    const float gy = std::round(m_target.y() / 1000.0f) * 1000.0f;
    constexpr int N = 10;
    for (int i = -N; i <= N; ++i) {
        line({gx + i * 1000.0f, gy - N * 1000.0f, 0}, {gx + i * 1000.0f, gy + N * 1000.0f, 0});
        line({gx - N * 1000.0f, gy + i * 1000.0f, 0}, {gx + N * 1000.0f, gy + i * 1000.0f, 0});
    }
    // World axes at the origin.
    p.setPen(QPen(QColor(230, 70, 70), 2)); line({0, 0, 0}, {500, 0, 0});
    p.setPen(QPen(QColor(70, 200, 90), 2)); line({0, 0, 0}, {0, 500, 0});
    p.setPen(QPen(QColor(80, 140, 240), 2)); line({0, 0, 0}, {0, 0, 500});

    // Points, batched by colour bin.
    const int bins = m_colorMode == ColorMode::ByHeight ? kHeightBins : rover::proto::kNumRangeSensors;
    std::vector<std::vector<QPointF>> buckets(static_cast<size_t>(bins));
    const QRectF vis = rect().adjusted(-4, -4, 4, 4);
    for (const auto& mp : m_model->points()) {
        QPointF s;
        if (!project(vp, mp.p, s) || !vis.contains(s))
            continue;
        int b = mp.sensor;
        if (m_colorMode == ColorMode::ByHeight)
            b = std::clamp(int(mp.p.z() / kHeightMax_mm * (kHeightBins - 1)), 0, kHeightBins - 1);
        buckets[size_t(b)].push_back(s);
    }
    const float dot = std::clamp(9000.0f / m_distance_mm, 1.5f, 5.0f);
    for (int b = 0; b < bins; ++b) {
        if (buckets[size_t(b)].empty())
            continue;
        const QColor c = m_colorMode == ColorMode::ByHeight ? heightColor(b) : sensorColor(b);
        p.setPen(QPen(c, dot, Qt::SolidLine, Qt::RoundCap));
        p.drawPoints(buckets[size_t(b)].data(), int(buckets[size_t(b)].size()));
    }

    // Path on the floor.
    const auto& path = m_model->path();
    p.setPen(QPen(QColor(255, 255, 255, 110), 1.5));
    for (size_t i = 1; i < path.size(); ++i)
        line(path[i - 1], path[i]);

    if (st.valid) {
        // Rover body as a wireframe box, transformed with the same robot->world
        // matrix the model uses for the sensor points.
        const QMatrix4x4 T = m_model->robotToWorld();
        const float L = float(cfg.footprint_mm.width()) / 2, W = float(cfg.footprint_mm.height()) / 2;
        constexpr float H = 200.0f;
        std::array<QVector3D, 8> c;
        for (int i = 0; i < 8; ++i)
            c[size_t(i)] = T.map(QVector3D((i & 1) ? L : -L, (i & 2) ? W : -W, (i & 4) ? H : 0.0f));
        p.setPen(QPen(QColor(120, 180, 255), 1.5));
        static constexpr int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                             {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& e : edges)
            line(c[size_t(e[0])], c[size_t(e[1])]);
        p.setPen(QPen(QColor(120, 180, 255), 2.5));
        line(T.map(QVector3D(0, 0, H)), T.map(QVector3D(L + 120, 0, H)));

        // Beams.
        for (int i = 0; i < rover::proto::kNumRangeSensors; ++i) {
            const auto& b = m_model->beams()[size_t(i)];
            if (!b.fitted)
                continue;
            QColor col = sensorColor(i);
            col.setAlpha(b.hit ? 200 : 50);
            p.setPen(QPen(col, b.hit ? 1.5 : 1.0, b.hit ? Qt::SolidLine : Qt::DotLine));
            line(b.origin, b.origin + b.range_mm * b.dir);
        }
    }

    p.setPen(QColor(255, 255, 255, 150));
    p.drawText(rect().adjusted(10, 8, -10, -8), Qt::AlignLeft | Qt::AlignTop,
               tr("%1 points   ·   drag: orbit   right-drag: pan   wheel: zoom   double-click: follow")
                   .arg(m_model->points().size()));
}

void PointView3D::wheelEvent(QWheelEvent* e)
{
    m_distance_mm = std::clamp(m_distance_mm * std::pow(0.9985f, float(e->angleDelta().y())), 200.0f, 60000.0f);
    update();
}

void PointView3D::mousePressEvent(QMouseEvent* e)
{
    m_lastMouse = e->position();
}

void PointView3D::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF d = e->position() - m_lastMouse;
    m_lastMouse = e->position();
    const bool pan = (e->buttons() & Qt::RightButton)
        || ((e->buttons() & Qt::LeftButton) && (e->modifiers() & Qt::ShiftModifier));
    if (pan) {
        // Move the target in the camera's ground-plane right/forward directions.
        m_follow = false;
        const float yaw = qDegreesToRadians(m_yaw_deg);
        const QVector3D fwd(-std::cos(yaw), -std::sin(yaw), 0);
        const QVector3D right(-std::sin(yaw), std::cos(yaw), 0); // fwd x up
        const float k = m_distance_mm / 800.0f;
        m_target += (-float(d.x()) * right + float(d.y()) * fwd) * k;
    } else if (e->buttons() & Qt::LeftButton) {
        m_yaw_deg -= float(d.x()) * 0.4f;
        m_elev_deg = std::clamp(m_elev_deg + float(d.y()) * 0.4f, -5.0f, 89.0f);
    }
    update();
}

void PointView3D::mouseDoubleClickEvent(QMouseEvent*)
{
    m_follow = true;
    update();
}
