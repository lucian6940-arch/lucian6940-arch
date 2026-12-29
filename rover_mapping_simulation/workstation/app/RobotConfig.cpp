#include "RobotConfig.h"

#include <numbers>

double RobotConfig::mmPerMicrostep(int microstepsPerRev) const
{
    const int n = microstepsPerRev > 0 ? microstepsPerRev : microsteps_per_rev;
    return std::numbers::pi * wheel_diameter_mm / n;
}

RobotConfig RobotConfig::defaults()
{
    using namespace rover::proto;
    RobotConfig c;

    // Sensor positions are placeholders until the body is measured.
    // Side plates at y = +-130 mm, flat sensors 120 mm above the floor.
    c.sensors[LeftSide]  = {"Left side",  true,  {0.0f,  130.0f, 120.0f},  90.0f,   0.0f};
    c.sensors[RightSide] = {"Right side", true,  {0.0f, -130.0f, 120.0f}, -90.0f,   0.0f};
    c.sensors[LeftDown]  = {"Left down",  false, {0.0f,  130.0f,  80.0f},  90.0f, -45.0f};
    c.sensors[LeftUp]    = {"Left up",    false, {0.0f,  130.0f, 160.0f},  90.0f,  45.0f};
    c.sensors[RightDown] = {"Right down", false, {0.0f, -130.0f,  80.0f}, -90.0f, -45.0f};
    c.sensors[RightUp]   = {"Right up",   false, {0.0f, -130.0f, 160.0f}, -90.0f,  45.0f};
    return c;
}
