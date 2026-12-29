#include "StripChart.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <limits>

StripChart::StripChart(const QString& title, const QString& unit, QWidget* parent)
    : QWidget(parent)
    , m_title(title)
    , m_unit(unit)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
}

int StripChart::addSeries(const QString& name, const QColor& color)
{
    m_series.push_back({name, color, {}});
    return int(m_series.size()) - 1;
}

void StripChart::append(double t_s, const std::vector<double>& values)
{
    if (t_s < m_tNow - 1.0)
        clear(); // time went backwards (reset / new replay)
    m_tNow = t_s;
    for (size_t i = 0; i < m_series.size() && i < values.size(); ++i) {
        auto& pts = m_series[i].pts;
        pts.emplace_back(t_s, values[i]);
        while (!pts.empty() && pts.front().x() < t_s - m_window_s * 1.1)
            pts.pop_front();
    }
}

void StripChart::clear()
{
    for (auto& s : m_series)
        s.pts.clear();
    m_tNow = 0.0;
    update();
}

void StripChart::setFixedRange(double lo, double hi)
{
    m_fixed = true;
    m_lo = lo;
    m_hi = hi;
}

void StripChart::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    p.fillRect(rect(), pal.base());

    const QFontMetrics fm(font());
    const int top = fm.height() + 6;
    const int left = fm.horizontalAdvance(QStringLiteral("-0000.0")) + 8;
    const QRectF plot(left, top, width() - left - 8, height() - top - fm.height() - 6);
    if (plot.width() < 10 || plot.height() < 10)
        return;

    // Y range.
    double lo = m_lo, hi = m_hi;
    if (!m_fixed) {
        lo = std::numeric_limits<double>::infinity();
        hi = -lo;
        for (const auto& s : m_series)
            for (const auto& pt : s.pts)
                if (std::isfinite(pt.y()) && pt.x() >= m_tNow - m_window_s) {
                    lo = std::min(lo, pt.y());
                    hi = std::max(hi, pt.y());
                }
        if (!std::isfinite(lo)) {
            lo = 0.0;
            hi = 1.0;
        }
        if (hi - lo < m_minSpan) {
            const double mid = 0.5 * (hi + lo);
            lo = mid - 0.5 * m_minSpan;
            hi = mid + 0.5 * m_minSpan;
        }
        const double pad = 0.08 * (hi - lo);
        lo -= pad;
        hi += pad;
    }

    const double t0 = m_tNow - m_window_s;
    auto toPx = [&](double t, double v) {
        return QPointF(plot.left() + (t - t0) / m_window_s * plot.width(),
                       plot.bottom() - (v - lo) / (hi - lo) * plot.height());
    };

    // Grid + labels.
    QColor gridColor = pal.color(QPalette::Text);
    gridColor.setAlphaF(0.12f);
    QColor labelColor = pal.color(QPalette::Text);
    labelColor.setAlphaF(0.6f);
    p.setPen(gridColor);
    p.drawRect(plot);
    for (int i = 1; i < 4; ++i) {
        const double y = plot.top() + plot.height() * i / 4.0;
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }
    p.setPen(labelColor);
    for (int i = 0; i <= 4; ++i) {
        const double v = hi - (hi - lo) * i / 4.0;
        const double y = plot.top() + plot.height() * i / 4.0;
        p.drawText(QRectF(0, y - fm.height() / 2.0, left - 4, fm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, QString::number(v, 'f', std::abs(hi - lo) < 10 ? 2 : 0));
    }
    p.drawText(QRectF(plot.left(), plot.bottom() + 2, plot.width(), fm.height()),
               Qt::AlignLeft, QStringLiteral("-%1 s").arg(m_window_s, 0, 'f', 0));
    p.drawText(QRectF(plot.left(), plot.bottom() + 2, plot.width(), fm.height()),
               Qt::AlignRight, QStringLiteral("now"));

    // Title + legend with latest values.
    p.setPen(pal.color(QPalette::Text));
    QString header = m_title + (m_unit.isEmpty() ? QString() : QStringLiteral(" [%1]").arg(m_unit));
    p.drawText(QPointF(4, fm.ascent() + 2), header);
    double x = 4 + fm.horizontalAdvance(header) + 14;
    for (const auto& s : m_series) {
        // Only list series that have data on screen (e.g. unfitted sensors are hidden).
        const bool any = std::any_of(s.pts.begin(), s.pts.end(), [](const QPointF& q) { return std::isfinite(q.y()); });
        if (!any)
            continue;
        const double last = s.pts.empty() ? NAN : s.pts.back().y();
        const QString txt = s.name + QStringLiteral(" ")
            + (std::isfinite(last) ? QString::number(last, 'f', 2) : QStringLiteral("--"));
        p.fillRect(QRectF(x, fm.ascent() - 7, 10, 4), s.color);
        p.drawText(QPointF(x + 14, fm.ascent() + 2), txt);
        x += 14 + fm.horizontalAdvance(txt) + 14;
    }

    // Traces. NaN breaks the line.
    p.setClipRect(plot);
    for (const auto& s : m_series) {
        QPainterPath path;
        bool pen = false;
        for (const auto& pt : s.pts) {
            if (!std::isfinite(pt.y())) {
                pen = false;
                continue;
            }
            const QPointF px = toPx(pt.x(), pt.y());
            if (pen)
                path.lineTo(px);
            else
                path.moveTo(px);
            pen = true;
        }
        p.setPen(QPen(s.color, 1.6));
        p.drawPath(path);
    }
}
