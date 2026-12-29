#pragma once

#include <QSizeF>
#include <QString>
#include <QVector3D>

#include <array>

#include "rover_protocol.h"

// Physical description of the rover. Units: millimetres and degrees.
//
// Robot frame (right-handed): origin on the floor, midway between the two
// wheel contact points. +X forward, +Y to the left, +Z up.
struct SensorMount {
    QString   name;
    bool      fitted = false;  // what we *expect*; telemetry's sensors_fitted mask wins
    QVector3D pos_mm;          // transducer position in robot frame
    float     yaw_deg = 0;     // +90 = looks left, -90 = looks right
    float     pitch_deg = 0;   // +45 = tilted up, -45 = tilted down
};

struct RobotConfig {
    double wheel_diameter_mm = 100.0;
    double track_width_mm    = 210.0;  // wheel centre to wheel centre
    int    microsteps_per_rev = 200 * 16; // used until telemetry reports its own value

    QSizeF footprint_mm {260.0, 260.0}; // TODO: measure the real body (length x width)

    std::array<SensorMount, rover::proto::kNumRangeSensors> sensors;

    float beam_half_angle_deg = 15.0f; // HC-SR04 effective cone, roughly +-15 deg
    float min_range_mm = 20.0f;
    float max_range_mm = 4000.0f;

    double max_speed_mm_s = 60.0;

    double mmPerMicrostep(int microstepsPerRev) const;

    static RobotConfig defaults();
};
