#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QSlider;

// Hold-to-move drive buttons, speed slider, motor enable and E-stop.
// Releasing a button (or the window losing focus) stops the rover.
class DrivePad : public QWidget
{
    Q_OBJECT
public:
    explicit DrivePad(QWidget* parent = nullptr);

    double speedMmPerS() const;
    void setSpeedMmPerS(double v);
    void setMaxSpeedMmPerS(double v);
    bool motorsEnabled() const;
    void setMotorsEnabled(bool on);

    // Highlight buttons to mirror keyboard driving.
    void showActive(int forward, int turn);

signals:
    void buttonDriveChanged(int forward, int turn); // each -1, 0 or +1; turn +1 = left
    void speedChanged(double mmPerS);
    void motorsEnabledToggled(bool on);
    void emergencyStopClicked();

private:
    QPushButton* makeDriveButton(const QString& text, int forward, int turn);

    QSlider* m_speed;
    QLabel* m_speedLabel;
    QCheckBox* m_enable;
    QPushButton* m_up;
    QPushButton* m_down;
    QPushButton* m_left;
    QPushButton* m_right;
};
