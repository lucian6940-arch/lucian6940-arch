// rover_protocol.h — the wire format shared by the Pico 2 W firmware and the
// Mac workstation. Keep this header free of Qt / std library containers so it
// compiles unchanged with arm-none-eabi-g++ and Apple clang.
//
// Transport: UDP over Wi-Fi. All multi-byte fields are little-endian (both the
// RP2350 and Apple Silicon are little-endian, so structs go on the wire as-is).
//
// Flow:
//   rover  --Beacon (1 Hz, broadcast)-------------> workstation:kBeaconPort
//   wkstn  --Command (20 Hz, doubles as heartbeat)-> rover:kRoverPort
//   rover  --Telemetry (~25 Hz)--------------------> source addr of last Command
//
// The rover only *gathers* data: raw echo times, raw IMU registers and the
// commanded step counts. Every conversion (speed of sound, units, odometry,
// geometry) happens on the workstation.
#pragma once

#include <cstddef>
#include <cstdint>

namespace rover::proto {

constexpr uint16_t kMagic       = 0x5652; // bytes 'R','V' on the wire
constexpr uint8_t  kVersion     = 1;
constexpr uint16_t kRoverPort   = 4210;   // rover listens here for Commands
constexpr uint16_t kBeaconPort  = 4211;   // workstation listens here for Beacons
constexpr uint32_t kWatchdogMs  = 500;    // rover stops if no Command for this long
constexpr int      kNumRangeSensors = 6;

enum class MsgType : uint8_t {
    Beacon    = 1,
    Telemetry = 2,
    Command   = 3,
};

// Index of each HC-SR04 in Telemetry::echo_us and the sensors_fitted mask.
enum RangeSensor : uint8_t {
    LeftSide  = 0, // left plate, perpendicular to the wall
    RightSide = 1, // right plate, perpendicular to the wall
    LeftDown  = 2, // left plate, 45 deg below horizontal
    LeftUp    = 3, // left plate, 45 deg above horizontal
    RightDown = 4,
    RightUp   = 5,
};

// MPU6050 full-scale settings the firmware must program
// (ACCEL_CONFIG = 0x08 -> +-4 g, GYRO_CONFIG = 0x08 -> +-500 deg/s).
constexpr float kAccelLsbPerG   = 8192.0f;
constexpr float kGyroLsbPerDps  = 65.5f;
inline float mpuTempC(int16_t raw) { return static_cast<float>(raw) / 340.0f + 36.53f; }

namespace StatusFlags {
constexpr uint8_t MotorsEnabled   = 1u << 0;
constexpr uint8_t WatchdogTripped = 1u << 1; // no Command for kWatchdogMs, motors stopped
constexpr uint8_t ImuOk           = 1u << 2;
constexpr uint8_t EStopLatched    = 1u << 3; // cleared by a Command with EnableMotors and no EStop
}

namespace CommandFlags {
constexpr uint8_t EnableMotors = 1u << 0; // drivers energised; 0 = drivers off (wheels free)
constexpr uint8_t EStop        = 1u << 1; // stop immediately, no ramp, and latch
}

#pragma pack(push, 1)

struct Header {
    uint16_t magic;
    uint8_t  version;
    MsgType  type;
    uint32_t seq;   // per-sender counter, gaps = lost packets
    uint64_t t_us;  // sender clock (rover: time_us_64(); workstation: monotonic)
};

struct Beacon {
    Header   h;
    char     name[16];   // NUL-padded
    uint32_t fw_version;
    uint16_t crc;
};

struct Telemetry {
    Header   h;
    int32_t  steps_left;          // cumulative commanded microsteps, + = wheel drives rover forward
    int32_t  steps_right;
    uint16_t echo_us[kNumRangeSensors]; // HC-SR04 echo pulse width; 0 = timeout / not fitted
    uint8_t  sensors_fitted;      // bit i set = sensor i is installed
    uint8_t  status;              // StatusFlags
    int16_t  accel[3];            // raw MPU6050 ACCEL_XOUT..ZOUT
    int16_t  gyro[3];             // raw MPU6050 GYRO_XOUT..ZOUT
    int16_t  imu_temp;            // raw MPU6050 TEMP_OUT
    int8_t   rssi_dbm;            // Wi-Fi link strength, 0 = unknown
    uint8_t  reserved0;
    uint16_t supply_mv;           // 12 V rail via divider, 0 = not measured
    uint16_t microsteps_per_rev;  // e.g. 200 * 16 = 3200
    uint16_t crc;
};

struct Command {
    Header   h;
    int16_t  left_sps;   // target wheel speed, microsteps/s, + = forward
    int16_t  right_sps;
    uint8_t  flags;      // CommandFlags
    uint8_t  reserved0;
    uint16_t crc;
};

#pragma pack(pop)

static_assert(sizeof(Header)    == 16, "Header layout changed");
static_assert(sizeof(Beacon)    == 38, "Beacon layout changed");
static_assert(sizeof(Telemetry) == 60, "Telemetry layout changed");
static_assert(sizeof(Command)   == 24, "Command layout changed");

// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF).
inline uint16_t crc16(const uint8_t* data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                                 : static_cast<uint16_t>(crc << 1);
    }
    return crc;
}

inline void fillHeader(Header& h, MsgType type, uint32_t seq, uint64_t t_us)
{
    h.magic   = kMagic;
    h.version = kVersion;
    h.type    = type;
    h.seq     = seq;
    h.t_us    = t_us;
}

// Every message ends with its crc field, computed over all preceding bytes.
template <typename Msg>
inline void seal(Msg& m)
{
    m.crc = crc16(reinterpret_cast<const uint8_t*>(&m), sizeof(Msg) - sizeof(uint16_t));
}

template <typename Msg>
inline bool verify(const Msg& m)
{
    return m.h.magic == kMagic && m.h.version == kVersion
        && m.crc == crc16(reinterpret_cast<const uint8_t*>(&m), sizeof(Msg) - sizeof(uint16_t));
}

// Peek at the type of a received datagram; returns false if it is not ours.
inline bool peekType(const void* data, size_t len, MsgType& out)
{
    if (len < sizeof(Header))
        return false;
    const auto* h = static_cast<const Header*>(data);
    if (h->magic != kMagic || h->version != kVersion)
        return false;
    out = h->type;
    return true;
}

} // namespace rover::proto
