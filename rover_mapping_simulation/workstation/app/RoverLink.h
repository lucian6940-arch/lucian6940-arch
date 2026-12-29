#pragma once

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QTimer>
#include <QUdpSocket>

#include "rover_protocol.h"

// UDP link to the rover. Sends a Command every 50 ms while connected (that
// stream is also the heartbeat the rover's watchdog listens for), receives
// Telemetry, and listens for discovery Beacons.
class RoverLink : public QObject
{
    Q_OBJECT
public:
    enum class Direction : quint8 { Rx = 0, Tx = 1 };
    Q_ENUM(Direction)

    struct Stats {
        quint64 rxPackets = 0;
        quint64 lostPackets = 0;   // inferred from sequence gaps
        quint64 badPackets = 0;    // wrong size / CRC
        double  rxRateHz = 0.0;
        bool    alive = false;     // telemetry seen within the watchdog window
    };

    explicit RoverLink(QObject* parent = nullptr);

    void connectTo(const QHostAddress& address, quint16 port = rover::proto::kRoverPort);
    void disconnectFromRover();
    bool isConnected() const { return m_connected; }
    QHostAddress roverAddress() const { return m_address; }

    // Target wheel speeds in microsteps/s; sent on the next Command tick.
    void setWheelSpeeds(int leftSps, int rightSps);
    void setMotorsEnabled(bool enabled);
    void emergencyStop();             // latches until setMotorsEnabled(true)

    const Stats& stats() const { return m_stats; }

signals:
    void telemetryReceived(const rover::proto::Telemetry& t);
    void beaconReceived(const QHostAddress& address, const QString& name);
    void rawPacket(RoverLink::Direction dir, const QByteArray& bytes);
    void connectionChanged(bool connected);
    void aliveChanged(bool alive);

private:
    void readTelemetrySocket();
    void readBeaconSocket();
    void sendCommand();
    void updateStats();

    QUdpSocket m_sock;        // commands out, telemetry in
    QUdpSocket m_beaconSock;  // discovery
    QTimer m_cmdTimer;
    QTimer m_statsTimer;
    QElapsedTimer m_clock;
    QElapsedTimer m_lastRx;

    QHostAddress m_address;
    quint16 m_port = rover::proto::kRoverPort;
    bool m_connected = false;

    qint16 m_leftSps = 0;
    qint16 m_rightSps = 0;
    bool m_motorsEnabled = false;
    bool m_estop = false;
    quint32 m_txSeq = 0;

    bool m_haveRxSeq = false;
    quint32 m_lastRxSeq = 0;
    quint64 m_rxAtLastStats = 0;
    Stats m_stats;
};
