#include "RoverModel.h"

#include <QtMath>

#include <cmath>
#include <limits>

using namespace rover::proto;

namespace {
constexpr size_t kMaxPoints = 500'000;
constexpr double kPathStep_mm = 5.0;
constexpr double kGyroBiasAlpha = 0.05;      // EMA weight while stationary
constexpr double kStillBeforeBias_s = 0.5;   // wait for vibration to settle
constexpr double kBlendGyroWeight = 0.8;

double wrapPi(double a)
{
    while (a > M_PI) a -= 2.0 * M_PI;
    while (a < -M_PI) a += 2.0 * M_PI;
    return a;
}

// Unit vector of a sensor's beam axis in the robot frame.
QVector3D beamDirRobot(const SensorMount& m)
{
    const float yaw = qDegreesToRadians(m.yaw_deg);
    const float pitch = qDegreesToRadians(m.pitch_deg);
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}
} // namespace

RoverModel::RoverModel(const RobotConfig& config, QObject* parent)
    : QObject(parent)
    , m_cfg(config)
{
    m_state.range_mm.fill(std::numeric_limits<float>::quiet_NaN());
}

void RoverModel::resetAll()
{
    const QVector3D bias = m_state.gyroBias_dps; // calibration stays valid
    m_state = {};
    m_state.range_mm.fill(std::numeric_limits<float>::quiet_NaN());
    m_state.gyroBias_dps = bias;
    m_haveBaseline = false;
    m_timeOffset_s = 0.0;
    m_points.clear();
    m_path.clear();
    m_beams = {};
    emit cleared();
    emit updated();
}

void RoverModel::clearMap()
{
    m_points.clear();
    m_path.clear();
    if (m_state.valid)
        m_path.emplace_back(float(m_state.pose.x_mm), float(m_state.pose.y_mm), 0.0f);
    emit cleared();
    emit updated();
}

QMatrix4x4 RoverModel::robotToWorld() const
{
    // T = Translate(x, y) * Rz(heading) * Ry(-pitch) * Rx(roll)
    // (a positive rotation about +Y tips the nose *down*, hence -pitch).
    QMatrix4x4 m;
    m.translate(float(m_state.pose.x_mm), float(m_state.pose.y_mm), 0.0f);
    m.rotate(float(qRadiansToDegrees(m_state.pose.theta_rad)), 0, 0, 1);
    m.rotate(float(-m_state.pitch_deg), 0, 1, 0);
    m.rotate(float(m_state.roll_deg), 1, 0, 0);
    return m;
}

void RoverModel::ingest(const Telemetry& t)
{
    double dt = 0.0;
    const bool rebooted = m_haveBaseline && (t.h.t_us < m_lastTus || t.h.seq < m_lastSeq);

    if (!m_haveBaseline || rebooted) {
        // First packet, or the rover restarted and its counters went back to
        // zero. Re-anchor the step counters but keep the pose and the map.
        if (rebooted)
            m_timeOffset_s = m_state.t_s;
        m_firstTus = t.h.t_us;
        m_lastStepsL = t.steps_left;
        m_lastStepsR = t.steps_right;
        m_haveBaseline = true;
        if (m_path.empty())
            m_path.emplace_back(float(m_state.pose.x_mm), float(m_state.pose.y_mm), 0.0f);
    } else {
        dt = double(t.h.t_us - m_lastTus) * 1e-6;
    }
    m_lastTus = t.h.t_us;
    m_lastSeq = t.h.seq;

    m_state.valid = true;
    m_state.t_s = m_timeOffset_s + double(t.h.t_us - m_firstTus) * 1e-6;
    m_state.status = t.status;
    m_state.rssi_dbm = t.rssi_dbm;
    m_state.supply_v = t.supply_mv / 1000.0;
    m_state.microstepsPerRev = t.microsteps_per_rev;
    m_state.stepsLeft = t.steps_left;
    m_state.stepsRight = t.steps_right;
    m_state.fitted = t.sensors_fitted;

    updateImu(t, dt);
    updateOdometry(t, dt);
    updateRanges(t);

    emit updated();
}

void RoverModel::updateImu(const Telemetry& t, double dt)
{
    // Assumes the MPU6050 is mounted with chip X forward, Y left, Z up.
    // TODO: add a mounting rotation to RobotConfig if it ends up rotated.
    const QVector3D a(t.accel[0] / kAccelLsbPerG, t.accel[1] / kAccelLsbPerG, t.accel[2] / kAccelLsbPerG);
    const QVector3D gRaw(t.gyro[0] / kGyroLsbPerDps, t.gyro[1] / kGyroLsbPerDps, t.gyro[2] / kGyroLsbPerDps);

    // Gyro bias: steppers give a perfect "not moving" signal (step counts
    // unchanged), so re-estimate the bias whenever the rover is standing still.
    const bool still = t.steps_left == m_lastStepsL && t.steps_right == m_lastStepsR;
    m_stillTime_s = still ? m_stillTime_s + dt : 0.0;
    m_state.stationary = still;
    if (still && m_stillTime_s > kStillBeforeBias_s && (t.status & StatusFlags::ImuOk))
        m_state.gyroBias_dps += float(kGyroBiasAlpha) * (gRaw - m_state.gyroBias_dps);

    m_state.accel_g = a;
    m_state.gyro_dps = gRaw - m_state.gyroBias_dps;
    m_state.imuTemp_c = mpuTempC(t.imu_temp);

    // Tilt from the gravity vector. Fine at walking-pace accelerations.
    if (a.lengthSquared() > 0.25f) {
        const double pitch = qRadiansToDegrees(std::atan2(a.x(), std::hypot(a.y(), a.z())));
        const double roll = qRadiansToDegrees(std::atan2(a.y(), a.z()));
        const double k = dt > 0.0 ? 0.15 : 1.0; // light low-pass against vibration
        m_state.pitch_deg += k * (pitch - m_state.pitch_deg);
        m_state.roll_deg += k * (roll - m_state.roll_deg);
    }
}

void RoverModel::updateOdometry(const Telemetry& t, double dt)
{
    const double mmPerStep = m_cfg.mmPerMicrostep(t.microsteps_per_rev);
    const double dL = double(t.steps_left - m_lastStepsL) * mmPerStep;
    const double dR = double(t.steps_right - m_lastStepsR) * mmPerStep;
    m_lastStepsL = t.steps_left;
    m_lastStepsR = t.steps_right;

    // Differential drive: the centre moves the mean of the two wheels, the
    // heading changes by the difference over the track width.
    const double ds = 0.5 * (dL + dR);
    const double dThetaWheels = (dR - dL) / m_cfg.track_width_mm;
    const double dThetaGyro = qDegreesToRadians(double(m_state.gyro_dps.z())) * dt;
    const bool imuOk = t.status & StatusFlags::ImuOk;

    double dTheta = dThetaWheels;
    if (imuOk && m_headingSource == HeadingSource::Gyro)
        dTheta = dThetaGyro;
    else if (imuOk && m_headingSource == HeadingSource::Blend)
        dTheta = kBlendGyroWeight * dThetaGyro + (1.0 - kBlendGyroWeight) * dThetaWheels;
    if (m_state.stationary)
        dTheta = 0.0; // gyro noise must not rotate a rover that is not moving

    Pose& p = m_state.pose;
    const double midTheta = p.theta_rad + 0.5 * dTheta;
    p.x_mm += ds * std::cos(midTheta);
    p.y_mm += ds * std::sin(midTheta);
    p.theta_rad = wrapPi(p.theta_rad + dTheta);

    m_state.distance_mm += std::abs(ds);
    if (dt > 0.0) {
        m_state.speed_mm_s += 0.3 * (ds / dt - m_state.speed_mm_s);
        m_state.yawRate_dps += 0.3 * (qRadiansToDegrees(dTheta / dt) - m_state.yawRate_dps);
    }

    const QVector3D here(float(p.x_mm), float(p.y_mm), 0.0f);
    if (m_path.empty() || (here - m_path.back()).length() >= kPathStep_mm)
        m_path.push_back(here);
}

void RoverModel::updateRanges(const Telemetry& t)
{
    const double tempC = m_useImuTemp ? m_state.imuTemp_c : m_airTempC;
    const double c = 331.3 + 0.606 * tempC; // m/s
    m_state.speedOfSound_m_s = c;

    const QMatrix4x4 T = robotToWorld();

    for (int i = 0; i < kNumRangeSensors; ++i) {
        const SensorMount& mount = m_cfg.sensors[size_t(i)];
        Beam& beam = m_beams[size_t(i)];
        beam.fitted = t.sensors_fitted & (1u << i);
        m_state.range_mm[size_t(i)] = std::numeric_limits<float>::quiet_NaN();
        if (!beam.fitted)
            continue;

        // Round trip: distance = echo_time * c / 2.  us * (m/s) / 2000 = mm.
        const float r = float(t.echo_us[i] * c / 2000.0);
        const QVector3D dirRobot = beamDirRobot(mount);
        beam.origin = T.map(mount.pos_mm);
        beam.dir = T.mapVector(dirRobot).normalized();
        beam.hit = t.echo_us[i] != 0 && r >= m_cfg.min_range_mm && r <= m_cfg.max_range_mm;
        beam.range_mm = beam.hit ? r : m_cfg.max_range_mm;
        if (!beam.hit)
            continue;

        m_state.range_mm[size_t(i)] = r;
        // p_world = T_world<-robot * (mount + r * dir)
        m_points.push_back({T.map(mount.pos_mm + r * dirRobot), quint8(i)});
    }

    if (m_points.size() > kMaxPoints)
        m_points.erase(m_points.begin(), m_points.begin() + std::ptrdiff_t(kMaxPoints / 10));
}
