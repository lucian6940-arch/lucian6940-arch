cmake_minimum_required(VERSION 3.21)

project(rover_workstation
    VERSION 0.1.0
    DESCRIPTION "Mac dashboard for the ultrasound mapping rover"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network)

qt_standard_project_setup(REQUIRES 6.8)

# Wire format shared with the Pico firmware (../common/rover_protocol.h).
add_library(rover_protocol INTERFACE)
add_library(Rover::protocol ALIAS rover_protocol)
target_include_directories(rover_protocol
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

add_subdirectory(app)
add_subdirectory(fake_rover)
