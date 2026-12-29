#pragma once

#include <QMatrix4x4>
#include <QObject>
#include <QVector3D>

#include <array>
#include <vector>

#include "RobotConfig.h"
#include "rover_protocol.h"

// Turns raw Telemetry into physical quantities, a pose estimate and a map.
// It does not care where packets come from (live link or log replay).
//
// World frame: same axes as the robot frame at the moment of the first
// packet (or the last reset): +X where the rover was facing, +Z up, mm.
class RoverModel : public QObject
{
    Q_OBJECT
public:
    enum class HeadingSource { Wheels, Gyro, Blend };
    Q_ENUM(HeadingSource)

    struct Pose {
        double x_mm = 0.0;
        double y_mm = 0.0;
        double theta_rad = 0.0; // CCW from +X, seen from above
    };

    struct MapPoint {
        QVector3D p;      // world, mm
        quint8 sensor;    // RangeSensor index
    };

    struct Beam {
        bool fitted = false;
        bool hit = false;         // valid echo this cycle
        QVector3D origin;         // world, mm
        QVector3D dir;            // world, unit vector along the beam axis
        float range_mm = 0.0f;    // measured range, or max range when !hit
    };

    struct State {
        bool valid = false;
        double t_s = 0.0;            // rover clock, seconds since first packet
        Pose pose;
        double distance_mm = 0.0;    // total path length travelled
        double speed_mm_s = 0.0;
        double yawRate_dps = 0.0;
        std::array<float, rover::proto::kNumRangeSensors> range_mm {}; // NaN = no echo
        quint8 fitted = 0;
        QVector3D accel_g;
        QVector3D gyro_dps;          // bias-corrected
        QVector3D gyroBias_dps;
        bool stationary = true;
        double imuTemp_c = 0.0;
        double pitch_deg = 0.0;      // + = nose up
        double roll_deg = 0.0;       // + = left side up
        double speedOfSound_m_s = 343.0;
        int rssi_dbm = 0;
        double supply_v = 0.0;       // 0 = not measured
        quint8 status = 0;
        int microstepsPerRev = 0;
        qint32 stepsLeft = 0;
        qint32 stepsRight = 0;
    };

    explicit RoverModel(const RobotConfig& config, QObject* parent = nullptr);

    void ingest(const rover::proto::Telemetry& t);

    void resetAll();   // pose, map, path and baselines
    void clearMap();   // points only; keeps pose

    void setHeadingSource(HeadingSource s) { m_headingSource = s; }
    HeadingSource headingSource() const { return m_headingSource; }
    void setAirTemperatureC(double c) { m_airTempC = c; }
    void setUseImuTemperature(bool on) { m_useImuTemp = on; }

    const RobotConfig& config() const { return m_cfg; }
    const State& state() const { return m_state; }
    const std::vector<MapPoint>& points() const { return m_points; }
    const std::vector<QVector3D>& path() const { return m_path; }
    const std::array<Beam, rover::proto::kNumRangeSensors>& beams() const { return m_beams; }

    // Robot -> world transform for the current pose and tilt.
    QMatrix4x4 robotToWorld() const;

signals:
    void updated();
    void cleared();

private:
    void updateImu(const rover::proto::Telemetry& t, double dt);
    void updateOdometry(const rover::proto::Telemetry& t, double dt);
    void updateRanges(const rover::proto::Telemetry& t);

    RobotConfig m_cfg;
    State m_state;
    HeadingSource m_headingSource = HeadingSource::Blend;
    double m_airTempC = 21.0;
    bool m_useImuTemp = false;

    bool m_haveBaseline = false;
    quint64 m_firstTus = 0;
    quint64 m_lastTus = 0;
    quint32 m_lastSeq = 0;
    qint32 m_lastStepsL = 0;
    qint32 m_lastStepsR = 0;
    double m_stillTime_s = 0.0;
    double m_timeOffset_s = 0.0; // keeps t_s monotonic across rover reboots

    std::vector<MapPoint> m_points;
    std::vector<QVector3D> m_path;
    std::array<Beam, rover::proto::kNumRangeSensors> m_beams {};
};
