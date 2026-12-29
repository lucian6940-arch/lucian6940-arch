#pragma once

#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QTimer>

#include <vector>

#include "RoverLink.h"
#include "rover_protocol.h"

// Raw packet log. Every datagram is stored byte-for-byte, so any change to the
// processing maths can be re-run against old drives.
//
// File layout: 8-byte magic "RVLOG001", then records of
//   uint64 host_time_ns (since recording start) | uint8 direction | uint16 length | bytes
class RawLogRecorder : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    ~RawLogRecorder() override { stop(); }

    bool start(const QString& path, QString* error = nullptr);
    void stop();
    bool isRecording() const { return m_file.isOpen(); }
    QString path() const { return m_file.fileName(); }
    quint64 recordCount() const { return m_count; }

    void record(RoverLink::Direction dir, const QByteArray& bytes);

private:
    QFile m_file;
    QElapsedTimer m_clock;
    quint64 m_count = 0;
};

class RawLogPlayer : public QObject
{
    Q_OBJECT
public:
    explicit RawLogPlayer(QObject* parent = nullptr);

    bool load(const QString& path, QString* error = nullptr);
    void play();
    void pause();
    void stop();
    bool isPlaying() const { return m_timer.isActive(); }
    bool isLoaded() const { return !m_records.empty(); }
    void setSpeed(double factor) { m_speed = factor; }
    double durationSeconds() const;
    double positionSeconds() const { return m_pos_ns * 1e-9; }

signals:
    void telemetry(const rover::proto::Telemetry& t);
    void finished();

private:
    struct Record {
        quint64 t_ns;
        RoverLink::Direction dir;
        QByteArray bytes;
    };
    void tick();

    std::vector<Record> m_records;
    size_t m_next = 0;
    double m_pos_ns = 0.0;
    double m_speed = 1.0;
    QTimer m_timer;
    QElapsedTimer m_wall;
};
