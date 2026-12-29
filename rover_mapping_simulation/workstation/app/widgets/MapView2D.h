#pragma once

#include <QPointF>
#include <QWidget>

class RoverModel;

// Top-down map: grid, measured points, driven path, rover footprint and the
// current ultrasonic beams drawn as cones.
// Mouse: wheel = zoom at cursor, drag = pan (turns off follow), double-click = follow.
class MapView2D : public QWidget
{
    Q_OBJECT
public:
    explicit MapView2D(const RoverModel* model, QWidget* parent = nullptr);

    void setFollow(bool on);
    bool follow() const { return m_follow; }

signals:
    void followChanged(bool on);

protected:
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;

private:
    QPointF toScreen(double x_mm, double y_mm) const;
    QPointF toWorld(const QPointF& px) const;

    const RoverModel* m_model;
    QPointF m_center_mm {0, 0};
    double m_pxPerMm = 0.15;
    bool m_follow = true;
    QPointF m_lastMouse;
};
