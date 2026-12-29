#pragma once

#include <QMainWindow>
#include <QSet>
#include <QTimer>

#include "RawLog.h"
#include "RobotConfig.h"
#include "RoverLink.h"
#include "RoverModel.h"

class DrivePad;
class MapView2D;
class PointView3D;
class StripChart;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QCheckBox;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void connectToRover(const QString& ip);   // same as typing the IP and pressing Connect
    bool startReplay(const QString& path);

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override;

private:
    QWidget* buildTopBar();
    QWidget* buildSidePanel();
    QWidget* buildCharts();

    void toggleConnection(bool on);
    void toggleRecording(bool on);
    void openReplay();
    void stopReplay();
    void onTelemetry(const rover::proto::Telemetry& t);
    void onModelUpdated();
    void refreshReadouts();
    void refreshLinkIndicator();
    void applyDrive();
    void stopDriving();

    RobotConfig m_cfg;
    RoverLink m_link;
    RoverModel m_model;
    RawLogRecorder m_recorder;
    RawLogPlayer m_player;
    bool m_replaying = false;

    // Drive inputs: buttons and keyboard are merged in applyDrive().
    int m_btnForward = 0, m_btnTurn = 0;
    QSet<int> m_keysDown;

    // Widgets
    QLineEdit* m_ipEdit = nullptr;
    QPushButton* m_connectBtn = nullptr;
    QLabel* m_linkLed = nullptr;
    QLabel* m_discovered = nullptr;
    QPushButton* m_recordBtn = nullptr;
    QPushButton* m_replayOpenBtn = nullptr;
    QPushButton* m_replayPlayBtn = nullptr;
    QPushButton* m_replayStopBtn = nullptr;
    QComboBox* m_replaySpeed = nullptr;
    QLabel* m_replayPos = nullptr;

    DrivePad* m_drivePad = nullptr;
    MapView2D* m_map2d = nullptr;
    PointView3D* m_view3d = nullptr;
    StripChart* m_rangeChart = nullptr;
    StripChart* m_accelChart = nullptr;
    StripChart* m_gyroChart = nullptr;
    StripChart* m_linkChart = nullptr;

    QComboBox* m_headingCombo = nullptr;
    QComboBox* m_colorCombo = nullptr;
    QDoubleSpinBox* m_airTemp = nullptr;
    QCheckBox* m_useImuTemp = nullptr;

    struct Readouts {
        QLabel *link, *rssi, *supply, *motors, *pose, *distance, *speed, *steps,
               *rangeL, *rangeR, *rangeOther, *imuTemp, *tilt, *gyroBias, *sound;
    } m_ro {};

    QTimer m_uiTimer;       // repaint views
    QTimer m_readoutTimer;  // update labels
    bool m_viewsDirty = false;
};
