# Rover workstation (Mac)

Qt 6 Widgets dashboard for the ultrasound mapping rover, plus a fake rover for
testing without hardware. The wire format lives in [`../common/rover_protocol.h`](../common/rover_protocol.h)
and is shared with the Pico firmware.

## Build

```bash
cmake --preset debug
cmake --build --preset debug
```

The preset points `CMAKE_PREFIX_PATH` at `~/Qt/6.12.0/macos`.

## Run without the rover

Terminal 1, the simulator (2 flat sensors; `--sensors 6` adds the 45° ones):

```bash
build/debug/fake_rover/fake_rover
```

Terminal 2, the dashboard:

```bash
build/debug/app/rover_dashboard.app/Contents/MacOS/rover_dashboard --connect 127.0.0.1
```

Tick **Motors enabled**, then hold **W A S D** / arrow keys or the on-screen
buttons. Space or releasing the keys stops; **EMERGENCY STOP** latches until
motors are re-enabled.

Other start options: `--replay <file.rvlog>`.

## What is where

| File | Role |
|---|---|
| `app/RoverLink` | UDP: 20 Hz Command/heartbeat out, Telemetry in, Beacon discovery, packet-loss stats |
| `app/RoverModel` | Raw data → physical units, gyro-bias auto-calibration, tilt, differential-drive odometry, sensor transforms → map points |
| `app/RobotConfig` | Wheel Ø 100 mm, track 210 mm, 16× microstepping, **sensor mount positions (placeholders, measure them!)** |
| `app/RawLog` | Byte-exact packet recording (`~/Documents/RoverLogs/*.rvlog`) and replay |
| `app/widgets/` | 3D point view, 2D top-down map, strip charts, drive pad |
| `fake_rover/` | Simulated Pico: steppers with ramps, watchdog, E-stop, ray-cast HC-SR04 cones with a specular cutoff, MPU6050 with bias + noise |

## Frames and the core maths

Robot frame: origin on the floor between the wheels, +X forward, +Y left, +Z up (mm).

Each echo becomes a world point:

```
r       = echo_us * c / 2000                 c = 331.3 + 0.606 * T  [m/s]
p_world = T_world<-robot * (mount_pos + r * beam_dir)
T_world<-robot = Translate(x, y) * Rz(heading) * Ry(-pitch) * Rx(roll)
```

Odometry: `ds = (dL + dR) / 2`, `dθ = (dR - dL) / track` (or the gyro, or a blend).
