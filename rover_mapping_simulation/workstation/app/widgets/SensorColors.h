#pragma once

#include <QColor>

// One colour per HC-SR04, shared by the 2D map, 3D view and charts.
inline QColor sensorColor(int index)
{
    static const QColor colors[] = {
        QColor(0x2f, 0x9e, 0xe8), // left side
        QColor(0xf0, 0x8a, 0x24), // right side
        QColor(0x3c, 0xb8, 0x6b), // left down
        QColor(0x9b, 0x6b, 0xe0), // left up
        QColor(0xe0, 0x4f, 0x6a), // right down
        QColor(0xc9, 0xb0, 0x2a), // right up
    };
    return colors[index % 6];
}
