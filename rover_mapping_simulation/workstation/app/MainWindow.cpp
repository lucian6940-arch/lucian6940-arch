#include "MainWindow.h"

#include "widgets/DrivePad.h"
#include "widgets/MapView2D.h"
#include "widgets/PointView3D.h"
#include "widgets/SensorColors.h"
#include "widgets/StripChart.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWindow>
#include <QtMath>

#include <cmath>

using namespace rover::proto;

namespace {
QString fmtMm(float v)
{
    return std::isfinite(v) ? QStringLiteral("%1 mm").arg(v, 0, 'f', 0) : QStringLiteral("—");
}

QString logDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/RoverLogs");
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_cfg(RobotConfig::defaults())
    , m_model(m_cfg)
{
    setWindowTitle(tr("Rover Dashboard"));

    m_map2d = new MapView2D(&m_model);
    m_view3d = new PointView3D(&m_model);
    auto* views = new QTabWidget;
    views->addTab(m_view3d, tr("3D view"));
    views->addTab(m_map2d, tr("2D map"));

    auto* side = new QScrollArea;
    side->setWidget(buildSidePanel());
    side->setWidgetResizable(true);
    side->setMinimumWidth(400);
    side->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    side->setFrameShape(QFrame::NoFrame);

    auto* topSplit = new QSplitter(Qt::Horizontal);
    topSplit->addWidget(views);
    topSplit->addWidget(side);
    topSplit->setStretchFactor(0, 1);

    auto* mainSplit = new QSplitter(Qt::Vertical);
    mainSplit->addWidget(topSplit);
    mainSplit->addWidget(buildCharts());
    mainSplit->setStretchFactor(0, 3);
    mainSplit->setStretchFactor(1, 1);

    auto* central = new QWidget;
    auto* v = new QVBoxLayout(central);
    v->setContentsMargins(8, 6, 8, 0);
    v->addWidget(buildTopBar());
    v->addWidget(mainSplit, 1);
    setCentralWidget(central);

    // Live link -> model (ignored while a log is replaying).
    connect(&m_link, &RoverLink::telemetryReceived, this, [this](const Telemetry& t) {
        if (!m_replaying)
            onTelemetry(t);
    });
    connect(&m_link, &RoverLink::rawPacket, &m_recorder, &RawLogRecorder::record);
    connect(&m_link, &RoverLink::aliveChanged, this, &MainWindow::refreshLinkIndicator);
    connect(&m_link, &RoverLink::connectionChanged, this, &MainWindow::refreshLinkIndicator);
    connect(&m_link, &RoverLink::beaconReceived, this, [this](const QHostAddress& addr, const QString& name) {
        m_discovered->setText(tr("found “%1” at %2").arg(name, addr.toString()));
        if (!m_link.isConnected() && m_ipEdit->text() != addr.toString())
            m_ipEdit->setText(addr.toString());
    });

    connect(&m_player, &RawLogPlayer::telemetry, this, &MainWindow::onTelemetry);
    connect(&m_player, &RawLogPlayer::finished, this, [this] {
        m_replayPlayBtn->setText(tr("Play"));
        statusBar()->showMessage(tr("Replay finished"), 5000);
    });

    connect(&m_model, &RoverModel::updated, this, &MainWindow::onModelUpdated);
    connect(&m_model, &RoverModel::cleared, this, [this] {
        for (auto* c : {m_rangeChart, m_accelChart, m_gyroChart, m_linkChart})
            c->clear();
    });

    m_uiTimer.setInterval(33);
    connect(&m_uiTimer, &QTimer::timeout, this, [this] {
        if (!m_viewsDirty)
            return;
        m_viewsDirty = false;
        m_map2d->update();
        m_view3d->update();
        for (auto* c : {m_rangeChart, m_accelChart, m_gyroChart, m_linkChart})
            c->update();
    });
    m_uiTimer.start();

    m_readoutTimer.setInterval(200);
    connect(&m_readoutTimer, &QTimer::timeout, this, &MainWindow::refreshReadouts);
    connect(&m_readoutTimer, &QTimer::timeout, this, &MainWindow::refreshLinkIndicator);
    m_readoutTimer.start();

    // Keyboard driving works wherever focus is, except in text/number fields.
    qApp->installEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
        if (s != Qt::ApplicationActive)
            stopDriving(); // never keep driving with a key "stuck" in another app
    });

    QSettings settings;
    m_ipEdit->setText(settings.value("roverIp", QStringLiteral("127.0.0.1")).toString());
    m_drivePad->setSpeedMmPerS(settings.value("speed", 20).toDouble());
    restoreGeometry(settings.value("geometry").toByteArray());

    refreshLinkIndicator();
    refreshReadouts();
    statusBar()->showMessage(tr("Logs are saved to %1").arg(logDirectory()));
}

MainWindow::~MainWindow()
{
    qApp->removeEventFilter(this);
    m_link.disconnectFromRover();
    QSettings settings;
    settings.setValue("roverIp", m_ipEdit->text());
    settings.setValue("speed", m_drivePad->speedMmPerS());
    settings.setValue("geometry", saveGeometry());
}

// ---------------------------------------------------------------- layout

QWidget* MainWindow::buildTopBar()
{
    auto* bar = new QWidget;
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(0, 0, 0, 0);

    m_linkLed = new QLabel;
    m_linkLed->setFixedWidth(110);
    m_ipEdit = new QLineEdit;
    m_ipEdit->setPlaceholderText(tr("rover IP"));
    m_ipEdit->setFixedWidth(130);
    m_connectBtn = new QPushButton(tr("Connect"));
    m_connectBtn->setCheckable(true);
    m_connectBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_connectBtn, &QPushButton::toggled, this, &MainWindow::toggleConnection);
    connect(m_ipEdit, &QLineEdit::returnPressed, this, [this] { m_connectBtn->setChecked(true); });
    m_discovered = new QLabel(tr("waiting for rover beacon…"));
    m_discovered->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));

    m_recordBtn = new QPushButton(tr("● Record"));
    m_recordBtn->setCheckable(true);
    m_recordBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_recordBtn, &QPushButton::toggled, this, &MainWindow::toggleRecording);

    m_replayOpenBtn = new QPushButton(tr("Open log…"));
    m_replayOpenBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_replayOpenBtn, &QPushButton::clicked, this, &MainWindow::openReplay);
    m_replayPlayBtn = new QPushButton(tr("Play"));
    m_replayPlayBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_replayPlayBtn, &QPushButton::clicked, this, [this] {
        if (m_player.isPlaying()) {
            m_player.pause();
            m_replayPlayBtn->setText(tr("Play"));
        } else {
            m_player.play();
            m_replayPlayBtn->setText(tr("Pause"));
        }
    });
    m_replayStopBtn = new QPushButton(tr("Exit replay"));
    m_replayStopBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_replayStopBtn, &QPushButton::clicked, this, &MainWindow::stopReplay);
    m_replaySpeed = new QComboBox;
    m_replaySpeed->setFocusPolicy(Qt::NoFocus);
    for (double s : {0.5, 1.0, 2.0, 5.0, 10.0})
        m_replaySpeed->addItem(QStringLiteral("%1×").arg(s), s);
    m_replaySpeed->setCurrentIndex(1);
    connect(m_replaySpeed, &QComboBox::currentIndexChanged, this,
            [this] { m_player.setSpeed(m_replaySpeed->currentData().toDouble()); });
    m_replayPos = new QLabel;
    for (QWidget* w : {static_cast<QWidget*>(m_replayPlayBtn), static_cast<QWidget*>(m_replayStopBtn),
                       static_cast<QWidget*>(m_replaySpeed), static_cast<QWidget*>(m_replayPos)})
        w->setVisible(false);

    h->addWidget(m_linkLed);
    h->addWidget(new QLabel(tr("Rover")));
    h->addWidget(m_ipEdit);
    h->addWidget(m_connectBtn);
    h->addWidget(m_discovered);
    h->addStretch(1);
    h->addWidget(m_recordBtn);
    h->addSpacing(12);
    h->addWidget(m_replayOpenBtn);
    h->addWidget(m_replayPlayBtn);
    h->addWidget(m_replaySpeed);
    h->addWidget(m_replayPos);
    h->addWidget(m_replayStopBtn);
    return bar;
}

QWidget* MainWindow::buildSidePanel()
{
    auto* panel = new QWidget;
    auto* v = new QVBoxLayout(panel);
    v->setContentsMargins(4, 0, 4, 0);

    // Drive
    auto* driveBox = new QGroupBox(tr("Drive"));
    auto* dl = new QVBoxLayout(driveBox);
    m_drivePad = new DrivePad;
    m_drivePad->setMaxSpeedMmPerS(m_cfg.max_speed_mm_s);
    dl->addWidget(m_drivePad);
    connect(m_drivePad, &DrivePad::buttonDriveChanged, this, [this](int f, int t) {
        m_btnForward = f;
        m_btnTurn = t;
        applyDrive();
    });
    connect(m_drivePad, &DrivePad::speedChanged, this, &MainWindow::applyDrive);
    connect(m_drivePad, &DrivePad::motorsEnabledToggled, this, [this](bool on) {
        m_link.setMotorsEnabled(on);
        applyDrive();
    });
    connect(m_drivePad, &DrivePad::emergencyStopClicked, this, [this] {
        stopDriving();
        m_link.emergencyStop();
    });
    v->addWidget(driveBox);

    // Readouts
    auto* roBox = new QGroupBox(tr("Rover"));
    auto* form = new QFormLayout(roBox);
    form->setLabelAlignment(Qt::AlignRight);
    auto add = [form](const QString& name) {
        auto* l = new QLabel(QStringLiteral("—"));
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setWordWrap(true);
        form->addRow(name, l);
        return l;
    };
    m_ro.link = add(tr("Link"));
    m_ro.rssi = add(tr("Wi-Fi RSSI"));
    m_ro.supply = add(tr("Supply"));
    m_ro.motors = add(tr("Motors"));
    m_ro.pose = add(tr("Pose x, y, θ"));
    m_ro.distance = add(tr("Distance"));
    m_ro.speed = add(tr("Speed"));
    m_ro.steps = add(tr("Steps L / R"));
    m_ro.rangeL = add(tr("Left range"));
    m_ro.rangeR = add(tr("Right range"));
    m_ro.rangeOther = add(tr("45° sensors"));
    m_ro.imuTemp = add(tr("IMU temp"));
    m_ro.tilt = add(tr("Pitch / roll"));
    m_ro.gyroBias = add(tr("Gyro bias z"));
    m_ro.sound = add(tr("Speed of sound"));
    v->addWidget(roBox);

    // Mapping
    auto* mapBox = new QGroupBox(tr("Mapping"));
    auto* mf = new QFormLayout(mapBox);
    m_headingCombo = new QComboBox;
    m_headingCombo->addItem(tr("Blend (gyro + wheels)"), int(RoverModel::HeadingSource::Blend));
    m_headingCombo->addItem(tr("Gyro only"), int(RoverModel::HeadingSource::Gyro));
    m_headingCombo->addItem(tr("Wheels only"), int(RoverModel::HeadingSource::Wheels));
    connect(m_headingCombo, &QComboBox::currentIndexChanged, this, [this] {
        m_model.setHeadingSource(RoverModel::HeadingSource(m_headingCombo->currentData().toInt()));
    });
    mf->addRow(tr("Heading from"), m_headingCombo);

    m_airTemp = new QDoubleSpinBox;
    m_airTemp->setRange(-10, 50);
    m_airTemp->setValue(21);
    m_airTemp->setSuffix(QStringLiteral(" °C"));
    connect(m_airTemp, &QDoubleSpinBox::valueChanged, this, [this](double c) { m_model.setAirTemperatureC(c); });
    m_useImuTemp = new QCheckBox(tr("use IMU temp"));
    connect(m_useImuTemp, &QCheckBox::toggled, this, [this](bool on) {
        m_model.setUseImuTemperature(on);
        m_airTemp->setEnabled(!on);
    });
    auto* tempRow = new QHBoxLayout;
    tempRow->addWidget(m_airTemp);
    tempRow->addWidget(m_useImuTemp);
    mf->addRow(tr("Air temp"), tempRow);

    m_colorCombo = new QComboBox;
    m_colorCombo->addItem(tr("by height"), int(PointView3D::ColorMode::ByHeight));
    m_colorCombo->addItem(tr("by sensor"), int(PointView3D::ColorMode::BySensor));
    connect(m_colorCombo, &QComboBox::currentIndexChanged, this, [this] {
        m_view3d->setColorMode(PointView3D::ColorMode(m_colorCombo->currentData().toInt()));
    });
    mf->addRow(tr("3D colours"), m_colorCombo);

    auto* clearBtn = new QPushButton(tr("Clear map"));
    auto* resetBtn = new QPushButton(tr("Reset pose + map"));
    for (auto* b : {clearBtn, resetBtn})
        b->setFocusPolicy(Qt::NoFocus);
    connect(clearBtn, &QPushButton::clicked, &m_model, &RoverModel::clearMap);
    connect(resetBtn, &QPushButton::clicked, &m_model, &RoverModel::resetAll);
    auto* btnRow = new QHBoxLayout;
    btnRow->addWidget(clearBtn);
    btnRow->addWidget(resetBtn);
    mf->addRow(btnRow);
    v->addWidget(mapBox);

    v->addStretch(1);
    return panel;
}

QWidget* MainWindow::buildCharts()
{
    m_rangeChart = new StripChart(tr("Ranges"), QStringLiteral("mm"));
    for (int i = 0; i < kNumRangeSensors; ++i)
        m_rangeChart->addSeries(m_cfg.sensors[size_t(i)].name, sensorColor(i));
    m_rangeChart->setMinSpan(100);

    m_accelChart = new StripChart(tr("Accel"), QStringLiteral("g"));
    m_accelChart->addSeries(QStringLiteral("x"), QColor(230, 80, 80));
    m_accelChart->addSeries(QStringLiteral("y"), QColor(80, 190, 100));
    m_accelChart->addSeries(QStringLiteral("z"), QColor(80, 140, 240));
    m_accelChart->setMinSpan(0.1);

    m_gyroChart = new StripChart(tr("Gyro"), QStringLiteral("°/s"));
    m_gyroChart->addSeries(QStringLiteral("x"), QColor(230, 80, 80));
    m_gyroChart->addSeries(QStringLiteral("y"), QColor(80, 190, 100));
    m_gyroChart->addSeries(QStringLiteral("z"), QColor(80, 140, 240));
    m_gyroChart->setMinSpan(2);

    m_linkChart = new StripChart(tr("Wi-Fi RSSI"), QStringLiteral("dBm"));
    m_linkChart->addSeries(QStringLiteral("RSSI"), QColor(180, 120, 230));
    m_linkChart->setMinSpan(10);

    auto* w = new QWidget;
    auto* g = new QGridLayout(w);
    g->setContentsMargins(0, 4, 0, 4);
    g->addWidget(m_rangeChart, 0, 0);
    g->addWidget(m_accelChart, 0, 1);
    g->addWidget(m_gyroChart, 0, 2);
    g->addWidget(m_linkChart, 0, 3);
    return w;
}

// ---------------------------------------------------------------- actions

void MainWindow::toggleConnection(bool on)
{
    if (!on) {
        stopDriving();
        m_link.disconnectFromRover();
        m_connectBtn->setText(tr("Connect"));
        m_ipEdit->setEnabled(true);
        return;
    }
    const QHostAddress addr(m_ipEdit->text().trimmed());
    if (addr.isNull()) {
        QMessageBox::warning(this, tr("Rover address"), tr("“%1” is not an IP address.").arg(m_ipEdit->text()));
        m_connectBtn->setChecked(false);
        return;
    }
    if (m_replaying)
        stopReplay();
    m_link.setMotorsEnabled(m_drivePad->motorsEnabled());
    m_link.connectTo(addr);
    m_connectBtn->setText(tr("Disconnect"));
    m_ipEdit->setEnabled(false);
}

void MainWindow::toggleRecording(bool on)
{
    if (!on) {
        const QString path = m_recorder.path();
        const quint64 n = m_recorder.recordCount();
        m_recorder.stop();
        m_recordBtn->setText(tr("● Record"));
        statusBar()->showMessage(tr("Saved %1 packets to %2").arg(n).arg(path));
        return;
    }
    const QString path = logDirectory() + QStringLiteral("/rover_%1.rvlog")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString err;
    if (!m_recorder.start(path, &err)) {
        QMessageBox::warning(this, tr("Recording"), tr("Could not create %1:\n%2").arg(path, err));
        m_recordBtn->setChecked(false);
        return;
    }
    m_recordBtn->setText(tr("■ Stop recording"));
    statusBar()->showMessage(tr("Recording to %1").arg(path));
}

void MainWindow::openReplay()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Open rover log"), logDirectory(),
                                                      tr("Rover logs (*.rvlog);;All files (*)"));
    if (!path.isEmpty())
        startReplay(path);
}

void MainWindow::connectToRover(const QString& ip)
{
    m_ipEdit->setText(ip);
    m_connectBtn->setChecked(true);
}

bool MainWindow::startReplay(const QString& path)
{
    QString err;
    if (!m_player.load(path, &err)) {
        QMessageBox::warning(this, tr("Replay"), tr("Could not load %1:\n%2").arg(path, err));
        return false;
    }
    if (m_connectBtn->isChecked())
        m_connectBtn->setChecked(false); // replay and live driving don't mix
    if (m_recordBtn->isChecked())
        m_recordBtn->setChecked(false);

    m_replaying = true;
    m_model.resetAll();
    m_player.setSpeed(m_replaySpeed->currentData().toDouble());
    m_player.play();
    m_replayPlayBtn->setText(tr("Pause"));
    for (QWidget* w : {static_cast<QWidget*>(m_replayPlayBtn), static_cast<QWidget*>(m_replayStopBtn),
                       static_cast<QWidget*>(m_replaySpeed), static_cast<QWidget*>(m_replayPos)})
        w->setVisible(true);
    m_connectBtn->setEnabled(false);
    m_recordBtn->setEnabled(false);
    m_drivePad->setEnabled(false);
    statusBar()->showMessage(tr("Replaying %1 (%2 s)").arg(path).arg(m_player.durationSeconds(), 0, 'f', 1));
    return true;
}

void MainWindow::stopReplay()
{
    m_player.stop();
    m_replaying = false;
    for (QWidget* w : {static_cast<QWidget*>(m_replayPlayBtn), static_cast<QWidget*>(m_replayStopBtn),
                       static_cast<QWidget*>(m_replaySpeed), static_cast<QWidget*>(m_replayPos)})
        w->setVisible(false);
    m_connectBtn->setEnabled(true);
    m_recordBtn->setEnabled(true);
    m_drivePad->setEnabled(true);
    statusBar()->showMessage(tr("Replay closed — map kept until you reset it"), 5000);
}

void MainWindow::onTelemetry(const Telemetry& t)
{
    m_model.ingest(t);
}

void MainWindow::onModelUpdated()
{
    const auto& st = m_model.state();
    if (st.valid) {
        std::vector<double> ranges(kNumRangeSensors);
        for (int i = 0; i < kNumRangeSensors; ++i)
            ranges[size_t(i)] = st.range_mm[size_t(i)];
        m_rangeChart->append(st.t_s, ranges);
        m_accelChart->append(st.t_s, {st.accel_g.x(), st.accel_g.y(), st.accel_g.z()});
        m_gyroChart->append(st.t_s, {st.gyro_dps.x(), st.gyro_dps.y(), st.gyro_dps.z()});
        m_linkChart->append(st.t_s, {st.rssi_dbm != 0 ? double(st.rssi_dbm) : NAN});
    }
    m_viewsDirty = true;
}

void MainWindow::refreshLinkIndicator()
{
    QString text, color;
    const auto& st = m_model.state();
    if (m_replaying) {
        text = tr("REPLAY");
        color = QStringLiteral("#7e57c2");
    } else if (!m_link.isConnected()) {
        text = tr("offline");
        color = QStringLiteral("#757575");
    } else if (!m_link.stats().alive) {
        text = tr("no telemetry");
        color = QStringLiteral("#ef6c00");
    } else if (st.status & (StatusFlags::WatchdogTripped | StatusFlags::EStopLatched)) {
        text = (st.status & StatusFlags::EStopLatched) ? tr("E-STOP") : tr("watchdog");
        color = QStringLiteral("#c62828");
    } else {
        text = tr("live");
        color = QStringLiteral("#2e7d32");
    }
    m_linkLed->setText(QStringLiteral("<span style='color:%1; font-size:16px;'>●</span> <b>%2</b>").arg(color, text));

    if (m_replaying)
        m_replayPos->setText(QStringLiteral("%1 / %2 s")
                                 .arg(m_player.positionSeconds(), 0, 'f', 1)
                                 .arg(m_player.durationSeconds(), 0, 'f', 1));
}

void MainWindow::refreshReadouts()
{
    const auto& st = m_model.state();
    const auto& ls = m_link.stats();
    m_ro.link->setText(m_replaying ? tr("replay")
                                   : tr("%1 Hz · lost %2 · bad %3").arg(ls.rxRateHz, 0, 'f', 1).arg(ls.lostPackets).arg(ls.badPackets));
    if (!st.valid)
        return;

    m_ro.rssi->setText(st.rssi_dbm != 0 ? tr("%1 dBm").arg(st.rssi_dbm) : QStringLiteral("—"));
    m_ro.supply->setText(st.supply_v > 0 ? tr("%1 V").arg(st.supply_v, 0, 'f', 2) : tr("not measured"));
    QStringList m;
    m << ((st.status & StatusFlags::MotorsEnabled) ? tr("enabled") : tr("off"));
    if (st.status & StatusFlags::EStopLatched) m << tr("E-STOP latched");
    if (st.status & StatusFlags::WatchdogTripped) m << tr("watchdog");
    if (!(st.status & StatusFlags::ImuOk)) m << tr("IMU missing");
    m_ro.motors->setText(m.join(QStringLiteral(" · ")));
    m_ro.pose->setText(QStringLiteral("%1, %2 mm, %3°")
                           .arg(st.pose.x_mm, 0, 'f', 0)
                           .arg(st.pose.y_mm, 0, 'f', 0)
                           .arg(qRadiansToDegrees(st.pose.theta_rad), 0, 'f', 1));
    m_ro.distance->setText(st.distance_mm >= 1000 ? tr("%1 m").arg(st.distance_mm / 1000, 0, 'f', 2)
                                                  : tr("%1 mm").arg(st.distance_mm, 0, 'f', 0));
    m_ro.speed->setText(tr("%1 mm/s · %2 °/s").arg(st.speed_mm_s, 0, 'f', 1).arg(st.yawRate_dps, 0, 'f', 1));
    m_ro.steps->setText(QStringLiteral("%1 / %2").arg(st.stepsLeft).arg(st.stepsRight));
    m_ro.rangeL->setText(fmtMm(st.range_mm[LeftSide]));
    m_ro.rangeR->setText(fmtMm(st.range_mm[RightSide]));
    const quint8 tilted = (1 << LeftDown) | (1 << LeftUp) | (1 << RightDown) | (1 << RightUp);
    m_ro.rangeOther->setText((st.fitted & tilted) == 0
                                 ? tr("not fitted")
                                 : QStringLiteral("L↓ %1   L↑ %2\nR↓ %3   R↑ %4")
                                       .arg(fmtMm(st.range_mm[LeftDown]), fmtMm(st.range_mm[LeftUp]),
                                            fmtMm(st.range_mm[RightDown]), fmtMm(st.range_mm[RightUp])));
    m_ro.imuTemp->setText(tr("%1 °C").arg(st.imuTemp_c, 0, 'f', 1));
    m_ro.tilt->setText(QStringLiteral("%1° / %2°").arg(st.pitch_deg, 0, 'f', 1).arg(st.roll_deg, 0, 'f', 1));
    m_ro.gyroBias->setText(tr("%1 °/s%2").arg(st.gyroBias_dps.z(), 0, 'f', 2)
                               .arg(st.stationary ? tr(" (calibrating while still)") : QString()));
    m_ro.sound->setText(tr("%1 m/s").arg(st.speedOfSound_m_s, 0, 'f', 1));
}

// ---------------------------------------------------------------- driving

bool MainWindow::eventFilter(QObject* obj, QEvent* ev)
{
    if (ev->type() != QEvent::KeyPress && ev->type() != QEvent::KeyRelease)
        return QMainWindow::eventFilter(obj, ev);

    auto* ke = static_cast<QKeyEvent*>(ev);
    QWidget* focus = QApplication::focusWidget();
    if (qobject_cast<QLineEdit*>(focus) || qobject_cast<QAbstractSpinBox*>(focus))
        return QMainWindow::eventFilter(obj, ev);

    static const QSet<int> driveKeys = {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D,
                                        Qt::Key_Up, Qt::Key_Down, Qt::Key_Left, Qt::Key_Right, Qt::Key_Space};
    const int key = ke->key();
    if (!driveKeys.contains(key))
        return QMainWindow::eventFilter(obj, ev);
    if (ke->isAutoRepeat())
        return true;
    // Key events reach the filter once per widget in the propagation chain;
    // only act on the first delivery (to the focus widget or the window).
    if (obj != focus && obj != windowHandle() && obj != this)
        return false;

    if (key == Qt::Key_Space) {
        if (ev->type() == QEvent::KeyPress)
            stopDriving();
        return true;
    }
    if (ev->type() == QEvent::KeyPress)
        m_keysDown.insert(key);
    else
        m_keysDown.remove(key);
    applyDrive();
    return true;
}

void MainWindow::stopDriving()
{
    m_keysDown.clear();
    m_btnForward = m_btnTurn = 0;
    applyDrive();
}

void MainWindow::applyDrive()
{
    const bool kUp = m_keysDown.contains(Qt::Key_W) || m_keysDown.contains(Qt::Key_Up);
    const bool kDown = m_keysDown.contains(Qt::Key_S) || m_keysDown.contains(Qt::Key_Down);
    const bool kLeft = m_keysDown.contains(Qt::Key_A) || m_keysDown.contains(Qt::Key_Left);
    const bool kRight = m_keysDown.contains(Qt::Key_D) || m_keysDown.contains(Qt::Key_Right);

    int forward = m_btnForward != 0 ? m_btnForward : int(kUp) - int(kDown);
    int turn = m_btnTurn != 0 ? m_btnTurn : int(kLeft) - int(kRight);
    m_drivePad->showActive(forward, turn);

    // Wheel speeds in mm/s. Turning alone spins in place; turning while
    // driving makes an arc (inner wheel slower).
    const double v = m_drivePad->speedMmPerS();
    double left = forward * v, right = forward * v;
    const double diff = turn * v * (forward != 0 ? 0.5 : 1.0);
    left -= diff;
    right += diff;

    const double mmPerStep = m_cfg.mmPerMicrostep(m_model.state().microstepsPerRev);
    m_link.setWheelSpeeds(int(std::lround(left / mmPerStep)), int(std::lround(right / mmPerStep)));
}
