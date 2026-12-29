#pragma once

#include <QColor>
#include <QPointF>
#include <QString>
#include <QWidget>

#include <deque>
#include <vector>

// Minimal scrolling time-series plot drawn with QPainter.
class StripChart : public QWidget
{
    Q_OBJECT
public:
    explicit StripChart(const QString& title, const QString& unit, QWidget* parent = nullptr);

    int addSeries(const QString& name, const QColor& color);
    void append(double t_s, const std::vector<double>& values); // NaN = gap
    void clear();

    void setWindowSeconds(double s) { m_window_s = s; }
    void setFixedRange(double lo, double hi); // disables autoscale
    void setMinSpan(double span) { m_minSpan = span; }

    QSize sizeHint() const override { return {360, 160}; }
    QSize minimumSizeHint() const override { return {200, 110}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    struct Series {
        QString name;
        QColor color;
        std::deque<QPointF> pts;
    };
    QString m_title;
    QString m_unit;
    std::vector<Series> m_series;
    double m_window_s = 20.0;
    double m_tNow = 0.0;
    bool m_fixed = false;
    double m_lo = 0.0, m_hi = 1.0;
    double m_minSpan = 1e-6;
};
