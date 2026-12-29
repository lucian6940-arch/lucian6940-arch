#pragma once

#include <QMatrix4x4>
#include <QPointF>
#include <QVector3D>
#include <QWidget>

class RoverModel;

// 3D point-cloud viewport with an orbit camera. Projection is done by hand
// (QMatrix4x4 lookAt + perspective, then the perspective divide) and drawn
// with QPainter, which is plenty for a few hundred thousand points and keeps
// the maths visible.
// Mouse: left drag = orbit, right drag (or Shift+left) = pan, wheel = zoom.
class PointView3D : public QWidget
{
    Q_OBJECT
public:
    enum class ColorMode { BySensor, ByHeight };

    explicit PointView3D(const RoverModel* model, QWidget* parent = nullptr);

    void setColorMode(ColorMode m) { m_colorMode = m; update(); }
    void setFollow(bool on) { m_follow = on; update(); }
    bool follow() const { return m_follow; }
    void resetCamera();

protected:
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;

private:
    QMatrix4x4 viewProjection() const;
    QVector3D eye() const;
    // Returns false when the point is behind the camera.
    bool project(const QMatrix4x4& vp, const QVector3D& p, QPointF& out) const;

    const RoverModel* m_model;
    ColorMode m_colorMode = ColorMode::ByHeight;
    bool m_follow = true;

    QVector3D m_target {0, 0, 0};
    float m_yaw_deg = -135.0f;
    float m_elev_deg = 35.0f;
    float m_distance_mm = 3500.0f;
    QPointF m_lastMouse;
};
