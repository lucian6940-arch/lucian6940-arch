#include "RoverLink.h"

#include <QNetworkDatagram>

#include <algorithm>
#include <cstring>

using namespace rover::proto;

RoverLink::RoverLink(QObject* parent)
    : QObject(parent)
{
    m_clock.start();

    // Ephemeral local port: the rover replies to whatever address/port the
    // Commands come from, so we never need a fixed port on the Mac side.
    m_sock.bind(QHostAddress::AnyIPv4, 0);
    connect(&m_sock, &QUdpSocket::readyRead, this, &RoverLink::readTelemetrySocket);

    m_beaconSock.bind(QHostAddress::AnyIPv4, kBeaconPort,
                      QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    connect(&m_beaconSock, &QUdpSocket::readyRead, this, &RoverLink::readBeaconSocket);

    m_cmdTimer.setInterval(50);
    m_cmdTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_cmdTimer, &QTimer::timeout, this, &RoverLink::sendCommand);

    m_statsTimer.setInterval(200);
    connect(&m_statsTimer, &QTimer::timeout, this, &RoverLink::updateStats);
    m_statsTimer.start();
}

void RoverLink::connectTo(const QHostAddress& address, quint16 port)
{
    m_address = address;
    m_port = port;
    m_connected = true;
    m_haveRxSeq = false;
    m_stats = {};
    m_rxAtLastStats = 0;
    m_cmdTimer.start();
    sendCommand();
    emit connectionChanged(true);
}

void RoverLink::disconnectFromRover()
{
    if (!m_connected)
        return;
    // Leave the rover in a safe state; its watchdog would stop it anyway.
    m_leftSps = m_rightSps = 0;
    m_motorsEnabled = false;
    sendCommand();
    m_cmdTimer.stop();
    m_connected = false;
    if (m_stats.alive) {
        m_stats.alive = false;
        emit aliveChanged(false);
    }
    emit connectionChanged(false);
}

void RoverLink::setWheelSpeeds(int leftSps, int rightSps)
{
    m_leftSps = static_cast<qint16>(std::clamp(leftSps, -32767, 32767));
    m_rightSps = static_cast<qint16>(std::clamp(rightSps, -32767, 32767));
}

void RoverLink::setMotorsEnabled(bool enabled)
{
    m_motorsEnabled = enabled;
    if (enabled)
        m_estop = false;
}

void RoverLink::emergencyStop()
{
    m_estop = true;
    m_motorsEnabled = false;
    m_leftSps = m_rightSps = 0;
    sendCommand(); // don't wait for the next tick
}

void RoverLink::sendCommand()
{
    if (!m_connected)
        return;

    Command c {};
    fillHeader(c.h, MsgType::Command, m_txSeq++,
               static_cast<uint64_t>(m_clock.nsecsElapsed() / 1000));
    const bool drive = m_motorsEnabled && !m_estop;
    c.left_sps = drive ? m_leftSps : 0;
    c.right_sps = drive ? m_rightSps : 0;
    c.flags = (m_motorsEnabled ? CommandFlags::EnableMotors : 0)
            | (m_estop ? CommandFlags::EStop : 0);
    seal(c);

    const QByteArray bytes(reinterpret_cast<const char*>(&c), sizeof c);
    m_sock.writeDatagram(bytes, m_address, m_port);
    emit rawPacket(Direction::Tx, bytes);
}

void RoverLink::readTelemetrySocket()
{
    while (m_sock.hasPendingDatagrams()) {
        const QNetworkDatagram dg = m_sock.receiveDatagram();
        const QByteArray data = dg.data();

        MsgType type;
        if (!peekType(data.constData(), size_t(data.size()), type) || type != MsgType::Telemetry
            || data.size() != int(sizeof(Telemetry))) {
            ++m_stats.badPackets;
            continue;
        }
        Telemetry t;
        std::memcpy(&t, data.constData(), sizeof t);
        if (!verify(t)) {
            ++m_stats.badPackets;
            continue;
        }

        if (m_haveRxSeq) {
            if (t.h.seq > m_lastRxSeq + 1)
                m_stats.lostPackets += t.h.seq - m_lastRxSeq - 1;
            // seq going backwards = rover rebooted; just resync.
        }
        m_haveRxSeq = true;
        m_lastRxSeq = t.h.seq;
        ++m_stats.rxPackets;
        m_lastRx.start();
        if (!m_stats.alive) {
            m_stats.alive = true;
            emit aliveChanged(true);
        }

        emit rawPacket(Direction::Rx, data);
        emit telemetryReceived(t);
    }
}

void RoverLink::readBeaconSocket()
{
    while (m_beaconSock.hasPendingDatagrams()) {
        const QNetworkDatagram dg = m_beaconSock.receiveDatagram();
        const QByteArray data = dg.data();
        if (data.size() != int(sizeof(Beacon)))
            continue;
        Beacon b;
        std::memcpy(&b, data.constData(), sizeof b);
        if (!verify(b) || b.h.type != MsgType::Beacon)
            continue;
        const QString name = QString::fromLatin1(b.name, int(strnlen(b.name, sizeof b.name)));
        // Strip the IPv4-mapped-IPv6 prefix some stacks report.
        QHostAddress from = dg.senderAddress();
        bool ok = false;
        const quint32 v4 = from.toIPv4Address(&ok);
        if (ok)
            from = QHostAddress(v4);
        emit beaconReceived(from, name);
    }
}

void RoverLink::updateStats()
{
    // Smoothed packets/s, updated every 200 ms.
    const double instant = double(m_stats.rxPackets - m_rxAtLastStats) / 0.2;
    m_stats.rxRateHz = 0.8 * m_stats.rxRateHz + 0.2 * instant;
    m_rxAtLastStats = m_stats.rxPackets;

    const bool alive = m_connected && m_lastRx.isValid() && m_lastRx.elapsed() < qint64(kWatchdogMs);
    if (alive != m_stats.alive) {
        m_stats.alive = alive;
        emit aliveChanged(alive);
    }
}
