#include "DrivePad.h"

#include <QCheckBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

DrivePad::DrivePad(QWidget* parent)
    : QWidget(parent)
{
    auto* grid = new QGridLayout;
    grid->setSpacing(4);
    m_up = makeDriveButton(QStringLiteral("▲"), 1, 0);
    m_down = makeDriveButton(QStringLiteral("▼"), -1, 0);
    m_left = makeDriveButton(QStringLiteral("◀"), 0, 1);
    m_right = makeDriveButton(QStringLiteral("▶"), 0, -1);
    grid->addWidget(m_up, 0, 1);
    grid->addWidget(m_left, 1, 0);
    grid->addWidget(m_right, 1, 2);
    grid->addWidget(m_down, 2, 1);

    auto* hint = new QLabel(tr("WASD / arrows\nhold to move\nSpace = stop"));
    hint->setAlignment(Qt::AlignCenter);
    hint->setStyleSheet(QStringLiteral("color: palette(placeholder-text); font-size: 10px;"));
    grid->addWidget(hint, 1, 1);

    m_speed = new QSlider(Qt::Horizontal);
    m_speed->setRange(5, 60);
    m_speed->setValue(20);
    m_speedLabel = new QLabel;
    m_speedLabel->setMinimumWidth(70);
    auto updateLabel = [this](int v) { m_speedLabel->setText(tr("%1 mm/s").arg(v)); };
    updateLabel(m_speed->value());
    connect(m_speed, &QSlider::valueChanged, this, [this, updateLabel](int v) {
        updateLabel(v);
        emit speedChanged(v);
    });
    auto* speedRow = new QHBoxLayout;
    speedRow->addWidget(new QLabel(tr("Speed")));
    speedRow->addWidget(m_speed, 1);
    speedRow->addWidget(m_speedLabel);

    m_enable = new QCheckBox(tr("Motors enabled"));
    connect(m_enable, &QCheckBox::toggled, this, &DrivePad::motorsEnabledToggled);

    auto* estop = new QPushButton(tr("EMERGENCY STOP"));
    estop->setMinimumHeight(40);
    estop->setFocusPolicy(Qt::NoFocus);
    estop->setStyleSheet(QStringLiteral(
        "QPushButton { background: #c62828; color: white; font-weight: bold; border-radius: 6px; }"
        "QPushButton:pressed { background: #8e1c1c; }"));
    connect(estop, &QPushButton::clicked, this, [this] {
        m_enable->setChecked(false);
        emit emergencyStopClicked();
    });

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->addLayout(grid);
    v->addLayout(speedRow);
    v->addWidget(m_enable);
    v->addWidget(estop);
}

QPushButton* DrivePad::makeDriveButton(const QString& text, int forward, int turn)
{
    auto* b = new QPushButton(text);
    b->setMinimumSize(54, 44);
    b->setFocusPolicy(Qt::NoFocus); // keep keyboard focus for WASD
    b->setCheckable(false);
    connect(b, &QPushButton::pressed, this, [this, forward, turn] { emit buttonDriveChanged(forward, turn); });
    connect(b, &QPushButton::released, this, [this] { emit buttonDriveChanged(0, 0); });
    return b;
}

double DrivePad::speedMmPerS() const { return m_speed->value(); }
void DrivePad::setSpeedMmPerS(double v) { m_speed->setValue(int(v)); }
void DrivePad::setMaxSpeedMmPerS(double v) { m_speed->setMaximum(int(v)); }
bool DrivePad::motorsEnabled() const { return m_enable->isChecked(); }
void DrivePad::setMotorsEnabled(bool on) { m_enable->setChecked(on); }

void DrivePad::showActive(int forward, int turn)
{
    m_up->setDown(forward > 0);
    m_down->setDown(forward < 0);
    m_left->setDown(turn > 0);
    m_right->setDown(turn < 0);
}
