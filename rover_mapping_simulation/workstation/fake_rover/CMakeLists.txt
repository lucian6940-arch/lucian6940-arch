# Stand-in for the Pico: speaks the real protocol, drives a virtual rover
# around a virtual room and synthesises HC-SR04 + MPU6050 readings.
qt_add_executable(fake_rover
    main.cpp
)

target_link_libraries(fake_rover
    PRIVATE
        Qt6::Core
        Qt6::Network
        Rover::protocol
)
