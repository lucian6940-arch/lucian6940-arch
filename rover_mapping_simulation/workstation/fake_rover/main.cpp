// fake_rover — pretends to be the Pico 2 W so the dashboard can be developed
// before the hardware is assembled. It speaks exactly the same protocol:
//   * listens for Commands on UDP 4210, honours the 500 ms watchdog and E-stop
//   * ramps two virtual steppers and counts their microsteps
//   * drives a virtual rover around a room + corridor
//   * synthesises HC-SR04 echo times (cone, specular cutoff, noise, dropouts),
//     raw MPU6050 registers, RSSI and supply voltage
//   * broadcasts a Beacon on UDP 4211 once a second
//
// Usage: fake_rover [--sensors 2|6] [--specular 40] [--noise 3] [--dropout 0.01]

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <random>
#include <vector>

#include "rover_protocol.h"

using namespace rover::proto;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kWheelDiameter = 100.0;   // mm
constexpr double kTrack = 210.0;           // mm
constexpr int kMicrostepsPerRev = 200 * 16;
constexpr double kMmPerStep = kPi * kWheelDiameter / kMicrostepsPerRev;
constexpr double kAccelSps2 = 800.0;       // stepper ramp
constexpr double kBodyRadius = 150.0;      // collision circle
constexpr double kCeiling = 2500.0;
constexpr double kSpeedOfSound = 343.8;    // m/s at ~22 C (what the "real air" is)
constexpr double kBeamHalfDeg = 15.0;
constexpr double kMaxRange = 4000.0;

struct Seg { double x1, y1, x2, y2; };

// A 4 x 3 m room with a door on the right into a 1.2 m wide, 5 m long corridor,
// a cabinet against the top wall and a chair-sized box.
const std::vector<Seg> kWalls = {
    {0, 0, 4000, 0}, {4000, 0, 4000, 1000}, {4000, 2200, 4000, 3000}, {4000, 3000, 0, 3000}, {0, 3000, 0, 0},
    {4000, 1000, 9000, 1000}, {4000, 2200, 9000, 2200}, {9000, 1000, 9000, 2200},
    {1800, 3000, 1800, 2600}, {1800, 2600, 2400, 2600}, {2400, 2600, 2400, 3000},
    {2800, 500, 3100, 500}, {3100, 500, 3100, 800}, {3100, 800, 2800, 800}, {2800, 800, 2800, 500},
};

struct Mount { double x, y, z, yaw_deg, pitch_deg; };
// Must match RobotConfig::defaults() on the workstation.
const Mount kMounts[kNumRangeSensors] = {
    {0, 130, 120, 90, 0},    {0, -130, 120, -90, 0},
    {0, 130, 80, 90, -45},   {0, 130, 160, 90, 45},
    {0, -130, 80, -90, -45}, {0, -130, 160, -90, 45},
};

struct V3 { double x, y, z; };

double distPointSeg(double px, double py, const Seg& s)
{
    const double dx = s.x2 - s.x1, dy = s.y2 - s.y1;
    const double t = std::clamp(((px - s.x1) * dx + (py - s.y1) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
    return std::hypot(px - (s.x1 + t * dx), py - (s.y1 + t * dy));
}

// Distance along a unit ray to the first surface whose incidence angle is
// within `cutoffDeg` of the normal (smooth surfaces reflect the rest away).
// Returns <0 if nothing usable is hit.
double castRay(const V3& o, const V3& d, double cutoffDeg)
{
    const double cosCut = std::cos(cutoffDeg * kPi / 180.0);
    double best = -1.0;
    auto consider = [&](double t, double cosInc) {
        if (t > 1.0 && cosInc >= cosCut && (best < 0 || t < best))
            best = t;
    };
    for (const Seg& s : kWalls) {
        const double ex = s.x2 - s.x1, ey = s.y2 - s.y1;
        const double den = d.x * ey - d.y * ex;
        if (std::abs(den) < 1e-9)
            continue;
        const double t = ((s.x1 - o.x) * ey - (s.y1 - o.y) * ex) / den;
        const double u = ((s.x1 - o.x) * d.y - (s.y1 - o.y) * d.x) / den;
        if (u < 0 || u > 1)
            continue;
        const double z = o.z + t * d.z;
        if (z < 0 || z > kCeiling)
            continue;
        const double len = std::hypot(ex, ey);
        consider(t, std::abs((d.x * ey - d.y * ex) / len)); // |d . n|, n = perp(e)/|e|
    }
    if (d.z < -1e-9) consider(-o.z / d.z, -d.z);              // floor
    if (d.z > 1e-9) consider((kCeiling - o.z) / d.z, d.z);    // ceiling
    return best;
}

class FakeRover : public QObject
{
public:
    FakeRover(int sensors, double specularDeg, double noiseMm, double dropout)
        : m_specular(specularDeg), m_noise(noiseMm), m_dropout(dropout), m_rng(std::random_device{}())
    {
        m_fitted = sensors >= 6 ? 0x3F : 0x03;
        m_clock.start();

        if (!m_sock.bind(QHostAddress::AnyIPv4, kRoverPort)) {
            std::fprintf(stderr, "cannot bind UDP %u: %s\n", kRoverPort, qPrintable(m_sock.errorString()));
            std::exit(1);
        }
        connect(&m_sock, &QUdpSocket::readyRead, this, [this] { readCommands(); });

        m_physics.setTimerType(Qt::PreciseTimer);
        m_physics.setInterval(10);
        connect(&m_physics, &QTimer::timeout, this, [this] { step(); });
        m_physics.start();

        m_beacon.setInterval(1000);
        connect(&m_beacon, &QTimer::timeout, this, [this] { sendBeacon(); });
        m_beacon.start();
        sendBeacon();

        std::printf("fake_rover: listening on UDP %u, %d sensors, specular cutoff %.0f deg\n",
                    kRoverPort, sensors >= 6 ? 6 : 2, m_specular);
        std::printf("start pose (1000, 1600) mm facing +X; room 4x3 m, corridor to x = 9 m\n");
        std::fflush(stdout);
    }

private:
    quint64 nowUs() const { return quint64(m_clock.nsecsElapsed() / 1000); }
    double gauss(double sigma) { return std::normal_distribution<double>(0.0, sigma)(m_rng); }
    double uniform() { return std::uniform_real_distribution<double>(0.0, 1.0)(m_rng); }

    void readCommands()
    {
        while (m_sock.hasPendingDatagrams()) {
            const QNetworkDatagram dg = m_sock.receiveDatagram();
            const QByteArray data = dg.data();
            if (data.size() != int(sizeof(Command)))
                continue;
            Command c;
            std::memcpy(&c, data.constData(), sizeof c);
            if (!verify(c) || c.h.type != MsgType::Command)
                continue;

            if (m_peerAddr != dg.senderAddress() || m_peerPort != dg.senderPort())
                std::printf("workstation at %s:%u\n", qPrintable(dg.senderAddress().toString()), dg.senderPort());
            m_peerAddr = dg.senderAddress();
            m_peerPort = quint16(dg.senderPort());
            m_lastCmd.start();

            if (c.flags & CommandFlags::EStop)
                m_estop = true;
            else if (c.flags & CommandFlags::EnableMotors)
                m_estop = false;
            m_enabled = (c.flags & CommandFlags::EnableMotors) && !m_estop;
            m_targetL = c.left_sps;
            m_targetR = c.right_sps;
        }
    }

    void step()
    {
        const double dt = 0.010;
        m_watchdog = !m_lastCmd.isValid() || m_lastCmd.elapsed() > qint64(kWatchdogMs);

        double tL = m_targetL, tR = m_targetR;
        if (m_watchdog || !m_enabled) {
            tL = tR = 0;
        }
        if (m_estop || !m_enabled) {
            m_sL = m_sR = 0; // E-stop: no ramp. Drivers off: wheels stop by friction.
        }
        auto ramp = [dt](double cur, double tgt) {
            const double maxStep = kAccelSps2 * dt;
            return cur + std::clamp(tgt - cur, -maxStep, maxStep);
        };
        const double prevV = 0.5 * (m_sL + m_sR) * kMmPerStep;
        m_sL = ramp(m_sL, tL);
        m_sR = ramp(m_sR, tR);

        // The firmware counts every step it *commands*, whether or not the
        // wheel actually moved — that is what the odometry gets.
        m_stepsL += m_sL * dt;
        m_stepsR += m_sR * dt;

        const double vL = m_sL * kMmPerStep, vR = m_sR * kMmPerStep;
        const double v = 0.5 * (vL + vR);
        const double w = (vR - vL) / kTrack;
        m_fwdAccel = (v - prevV) / dt;
        m_v = v;
        m_w = w;

        const double nth = m_th + w * dt;
        const double nx = m_x + v * dt * std::cos(m_th + 0.5 * w * dt);
        const double ny = m_y + v * dt * std::sin(m_th + 0.5 * w * dt);
        const bool blocked = std::any_of(kWalls.begin(), kWalls.end(),
                                         [&](const Seg& s) { return distPointSeg(nx, ny, s) < kBodyRadius; });
        if (!blocked) {
            m_x = nx;
            m_y = ny;
            m_th = nth;
        } else {
            m_w = m_v = 0; // stalled against a wall; steps keep counting
        }

        if (++m_tick % 4 == 0) // 25 Hz telemetry
            sendTelemetry();
        if (m_tick % 200 == 0)
            std::printf("pose %.0f, %.0f mm  %.1f deg  | sps %.0f / %.0f %s%s%s\n", m_x, m_y,
                        m_th * 180.0 / kPi, m_sL, m_sR, m_enabled ? "enabled" : "disabled",
                        m_watchdog ? " WATCHDOG" : "", m_estop ? " ESTOP" : "");
        std::fflush(stdout);
    }

    double measure(int i)
    {
        const Mount& m = kMounts[i];
        const double c = std::cos(m_th), s = std::sin(m_th);
        const V3 o {m_x + c * m.x - s * m.y, m_y + s * m.x + c * m.y, m.z};
        double best = -1.0;
        // Sample the cone; the HC-SR04 reports the *nearest* echo in it.
        for (int a = -2; a <= 2; ++a) {
            for (int b = -2; b <= 2; ++b) {
                const double yaw = (m.yaw_deg + a * kBeamHalfDeg / 2) * kPi / 180.0 + m_th;
                const double pitch = (m.pitch_deg + b * kBeamHalfDeg / 2) * kPi / 180.0;
                const V3 d {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
                const double t = castRay(o, d, m_specular);
                if (t > 0 && (best < 0 || t < best))
                    best = t;
            }
        }
        if (best < 0 || best > kMaxRange || uniform() < m_dropout)
            return 0.0;
        return best + gauss(m_noise);
    }

    void sendTelemetry()
    {
        if (m_peerPort == 0)
            return;
        Telemetry t {};
        fillHeader(t.h, MsgType::Telemetry, m_seq++, nowUs());
        t.steps_left = qint32(std::floor(m_stepsL));
        t.steps_right = qint32(std::floor(m_stepsR));
        t.sensors_fitted = m_fitted;
        for (int i = 0; i < kNumRangeSensors; ++i) {
            if (!(m_fitted & (1 << i)))
                continue;
            const double r = measure(i);
            t.echo_us[i] = r > 0 ? quint16(std::lround(r * 2000.0 / kSpeedOfSound)) : 0;
        }

        t.status = (m_enabled ? StatusFlags::MotorsEnabled : 0) | (m_watchdog ? StatusFlags::WatchdogTripped : 0)
                 | (m_estop ? StatusFlags::EStopLatched : 0) | StatusFlags::ImuOk;

        // MPU6050, chip X forward / Y left / Z up, flat floor.
        const bool moving = std::abs(m_sL) + std::abs(m_sR) > 1.0;
        const double vib = moving ? 0.03 : 0.004;
        const double ax = m_fwdAccel / 9810.0 + gauss(vib);
        const double ay = m_v * m_w / 9810.0 + gauss(vib);
        const double az = 1.0 + gauss(vib);
        const double gz = m_w * 180.0 / kPi;
        const double gvib = moving ? 0.6 : 0.05;
        auto acc = [](double g) { return qint16(std::clamp(std::lround(g * kAccelLsbPerG), -32768L, 32767L)); };
        auto gyr = [](double dps) { return qint16(std::clamp(std::lround(dps * kGyroLsbPerDps), -32768L, 32767L)); };
        t.accel[0] = acc(ax);
        t.accel[1] = acc(ay);
        t.accel[2] = acc(az);
        t.gyro[0] = gyr(0.6 + gauss(gvib));   // constant bias + noise
        t.gyro[1] = gyr(-0.4 + gauss(gvib));
        t.gyro[2] = gyr(gz + 0.8 + gauss(gvib));
        t.imu_temp = qint16(std::lround((29.0 + gauss(0.05) - 36.53) * 340.0));

        // Router sits outside the room at (-500, 500); the corridor is behind a wall.
        const double dm = std::hypot(m_x + 500, m_y - 500) / 1000.0;
        double rssi = -38.0 - 25.0 * std::log10(dm + 0.5) + gauss(1.5) - (m_x > 4000 ? 6.0 : 0.0);
        t.rssi_dbm = qint8(std::clamp(std::lround(rssi), -100L, -1L));
        t.supply_mv = quint16(std::lround(12050 - (moving ? 250 : 40) + gauss(15)));
        t.microsteps_per_rev = kMicrostepsPerRev;
        seal(t);
        m_sock.writeDatagram(reinterpret_cast<const char*>(&t), sizeof t, m_peerAddr, m_peerPort);
    }

    void sendBeacon()
    {
        Beacon b {};
        fillHeader(b.h, MsgType::Beacon, m_beaconSeq++, nowUs());
        std::strncpy(b.name, "fake-rover", sizeof b.name);
        b.fw_version = 1;
        seal(b);
        const char* p = reinterpret_cast<const char*>(&b);
        m_sock.writeDatagram(p, sizeof b, QHostAddress::Broadcast, kBeaconPort);
        m_sock.writeDatagram(p, sizeof b, QHostAddress::LocalHost, kBeaconPort);
    }

    QUdpSocket m_sock;
    QTimer m_physics, m_beacon;
    QElapsedTimer m_clock, m_lastCmd;
    QHostAddress m_peerAddr;
    quint16 m_peerPort = 0;
    quint32 m_seq = 0, m_beaconSeq = 0;
    quint64 m_tick = 0;

    double m_specular, m_noise, m_dropout;
    std::mt19937 m_rng;
    quint8 m_fitted;

    bool m_enabled = false, m_estop = false, m_watchdog = true;
    double m_targetL = 0, m_targetR = 0, m_sL = 0, m_sR = 0;
    double m_stepsL = 0, m_stepsR = 0;
    double m_x = 1000, m_y = 1600, m_th = 0;
    double m_v = 0, m_w = 0, m_fwdAccel = 0;
};

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser p;
    p.setApplicationDescription("Simulated ultrasound mapping rover (speaks the Pico protocol)");
    p.addHelpOption();
    p.addOption({"sensors", "Number of HC-SR04 fitted: 2 (flat only) or 6.", "n", "2"});
    p.addOption({"specular", "Max incidence angle (deg) that still echoes back.", "deg", "40"});
    p.addOption({"noise", "Range noise sigma in mm.", "mm", "3"});
    p.addOption({"dropout", "Probability a reading times out.", "p", "0.01"});
    p.process(app);

    FakeRover rover(p.value("sensors").toInt(), p.value("specular").toDouble(),
                    p.value("noise").toDouble(), p.value("dropout").toDouble());
    return app.exec();
}
