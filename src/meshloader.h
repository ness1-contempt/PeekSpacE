// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Reads the shape of 3D models (STL, 3MF, OBJ, PLY, glTF/GLB, binary FBX), without colors or animations.
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector3D>

#include <atomic>

struct Mesh {
    QByteArray vertices; // for each vertex: position and normal, 6 floats; three vertices per triangle
    QVector3D min;
    QVector3D max;
    qsizetype triangles = 0;
    double millimeters = 0; // millimeters per unit; 0 = the format does not say it reliably
    QString error;
};

namespace MeshLoader
{
bool handles(const QString &path);
// Meant for a worker thread. The vertical axis of the result is always Y.
Mesh load(const QString &path, const std::atomic_bool &cancelled);
}
