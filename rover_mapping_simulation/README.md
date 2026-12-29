# Ultrasound mapping rover: simulation and dashboard

A simulated rover drives through a virtual room and corridor while a Qt 6 dashboard
turns its raw ultrasonic, IMU and wheel-step data into a live 2D and 3D map.

![2D map in the dashboard after the simulated rover toured the room](images/dashboard_2d_map.png)

*2D map after a tour of the 4 x 3 m virtual room, with six simulated ultrasonic sensors.
Each colour is one sensor, the dashed line is the path driven and the cones are the live side beams.*

![3D view of the same map, coloured by height](images/dashboard_3d_view.png)

*The same map in 3D, coloured by height.*

- **Simulator** (`workstation/fake_rover`): stepper motors with ramps, HC-SR04 echoes
  with beam width, noise and dropouts, and an MPU6050 with bias and noise.
- **Dashboard** (`workstation/app`): UDP link, differential-drive odometry, gyro-bias
  calibration, 2D and 3D map views, strip charts, drive controls, recording and replay.
- **Protocol** (`common/rover_protocol.h`): checksummed UDP messages, designed to be
  shared with Raspberry Pi Pico 2 W firmware.

**Status:** runs in simulation. The Pico firmware is not included yet, and the sensor
mounting positions are placeholders until they are measured on the real rover.

Build and run instructions, and the maths behind the map: [workstation/README.md](workstation/README.md).
