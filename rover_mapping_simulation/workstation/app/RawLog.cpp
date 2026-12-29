#include "RawLog.h"

#include <QDataStream>
#include <QDir>
#include <QFileInfo>

#include <cstring>

using namespace rover::proto;

namespace {
constexpr char kLogMagic[8] = {'R', 'V', 'L', 'O', 'G', '0', '0', '1'};
}

bool RawLogRecorder::start(const QString& path, QString* error)
{
    stop();
    QDir().mkpath(QFileInfo(path).absolutePath());
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = m_file.errorString();
        return false;
    }
    m_file.write(kLogMagic, sizeof kLogMagic);
    m_clock.start();
    m_count = 0;
    return true;
}

void RawLogRecorder::stop()
{
    if (m_file.isOpen())
        m_file.close();
}

void RawLogRecorder::record(RoverLink::Direction dir, const QByteArray& bytes)
{
    if (!m_file.isOpen())
        return;
    QDataStream out(&m_file);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint64(m_clock.nsecsElapsed()) << quint8(dir) << quint16(bytes.size());
    out.writeRawData(bytes.constData(), int(bytes.size()));
    ++m_count;
}

RawLogPlayer::RawLogPlayer(QObject* parent)
    : QObject(parent)
{
    m_timer.setInterval(5);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &RawLogPlayer::tick);
}

bool RawLogPlayer::load(const QString& path, QString* error)
{
    stop();
    m_records.clear();

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    char magic[8];
    if (f.read(magic, 8) != 8 || std::memcmp(magic, kLogMagic, 8) != 0) {
        if (error)
            *error = QStringLiteral("not a rover log (bad magic)");
        return false;
    }

    QDataStream in(&f);
    in.setByteOrder(QDataStream::LittleEndian);
    while (!in.atEnd()) {
        quint64 t;
        quint8 dir;
        quint16 len;
        in >> t >> dir >> len;
        QByteArray bytes(len, Qt::Uninitialized);
        if (in.readRawData(bytes.data(), len) != len)
            break; // truncated tail, e.g. the app was killed mid-write
        m_records.push_back({t, RoverLink::Direction(dir), std::move(bytes)});
    }
    if (m_records.empty() && error)
        *error = QStringLiteral("log is empty");
    return !m_records.empty();
}

double RawLogPlayer::durationSeconds() const
{
    return m_records.empty() ? 0.0 : m_records.back().t_ns * 1e-9;
}

void RawLogPlayer::play()
{
    if (m_records.empty())
        return;
    if (m_next >= m_records.size()) {
        m_next = 0;
        m_pos_ns = 0.0;
    }
    m_wall.start();
    m_timer.start();
}

void RawLogPlayer::pause()
{
    m_timer.stop();
}

void RawLogPlayer::stop()
{
    m_timer.stop();
    m_next = 0;
    m_pos_ns = 0.0;
}

void RawLogPlayer::tick()
{
    m_pos_ns += double(m_wall.nsecsElapsed()) * m_speed;
    m_wall.restart();

    while (m_next < m_records.size() && double(m_records[m_next].t_ns) <= m_pos_ns) {
        const Record& r = m_records[m_next++];
        if (r.dir != RoverLink::Direction::Rx || r.bytes.size() != int(sizeof(Telemetry)))
            continue;
        Telemetry t;
        std::memcpy(&t, r.bytes.constData(), sizeof t);
        if (verify(t) && t.h.type == MsgType::Telemetry)
            emit telemetry(t);
    }
    if (m_next >= m_records.size()) {
        m_timer.stop();
        emit finished();
    }
}
