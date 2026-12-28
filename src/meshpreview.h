// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// 3D model of the preview: loaded in a thread and passed to Qt Quick 3D.
#pragma once

#include "meshloader.h"

#include <QQuick3DGeometry>
#include <QThreadPool>

#include <memory>

class MeshPreview : public QQuick3DGeometry
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QVector3D center READ center NOTIFY changed)
    Q_PROPERTY(qreal radius READ radius NOTIFY changed)

public:
    enum class State {
        Ready,
        Running,
        Failed,
    };

    MeshPreview();
    ~MeshPreview() override;

    State request(const QString &path); // empty = close
    bool active() const { return m_active; }
    QVector3D center() const { return m_center; }
    qreal radius() const { return m_radius; }
    QString error() const { return m_mesh.error; }
    QString summary() const; // size, if reliable, and triangles

Q_SIGNALS:
    void changed();
    void finished(const QString &path);

private:
    struct Job;
    void take(Mesh mesh);
    void reset();

    QThreadPool m_pool;
    std::shared_ptr<Job> m_job;
    QString m_key;
    QString m_path;
    Mesh m_mesh; // without the vertices, already passed to Qt
    bool m_done = false;
    bool m_active = false;
    QVector3D m_center;
    qreal m_radius = 1;
};
