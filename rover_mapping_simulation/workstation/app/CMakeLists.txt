qt_add_executable(rover_dashboard
    MACOSX_BUNDLE
    main.cpp
    MainWindow.cpp
    MainWindow.h
    RobotConfig.cpp
    RobotConfig.h
    RoverLink.cpp
    RoverLink.h
    RoverModel.cpp
    RoverModel.h
    RawLog.cpp
    RawLog.h
    widgets/DrivePad.cpp
    widgets/DrivePad.h
    widgets/MapView2D.cpp
    widgets/MapView2D.h
    widgets/PointView3D.cpp
    widgets/PointView3D.h
    widgets/SensorColors.h
    widgets/StripChart.cpp
    widgets/StripChart.h
)

# Info.plist carries NSLocalNetworkUsageDescription so macOS asks for
# Local Network access (needed to talk UDP to the Pico on the LAN).
set_target_properties(rover_dashboard PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
    MACOSX_BUNDLE_GUI_IDENTIFIER local.rover.dashboard
    MACOSX_BUNDLE_BUNDLE_NAME "Rover Dashboard"
)

target_include_directories(rover_dashboard
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(rover_dashboard
    PRIVATE
        Qt6::Widgets
        Qt6::Network
        Rover::protocol
)
