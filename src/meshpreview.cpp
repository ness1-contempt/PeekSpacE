// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "meshpreview.h"
#include "filekey.h"

#include <KLocalizedString>

#include <QLocale>
#include <QSemaphore>

#include <algorithm>

struct MeshPreview::Job {
    std::atomic_bool cancelled{false};
    QSemaphore ready;
    Mesh mesh;
};

MeshPreview::MeshPreview()
{
    m_pool.setMaxThreadCount(1);
}

MeshPreview::~MeshPreview()
{
    if (m_job) {
        m_job->cancelled = true;
    }
    m_pool.waitForDone();
}

void MeshPreview::reset()
{
    if (m_job) {
        m_job->cancelled = true;
        m_job.reset();
    }
    m_key.clear();
    m_path.clear();
    m_mesh = {};
    m_done = false;
    if (m_active) {
        m_active = false;
        clear(); // frees the memory
        update();
        Q_EMIT changed();
    }
}

MeshPreview::State MeshPreview::request(const QString &path)
{
    if (path.isEmpty()) {
        reset();
        return State::Failed;
    }
    const QString key = fileKey(path);
    if (key != m_key) {
        reset();
        m_key = key;
        m_path = path;
        const auto job = std::make_shared<Job>();
        m_job = job;
        m_pool.start([this, job, path] {
            if (!job->cancelled) {
                job->mesh = MeshLoader::load(path, job->cancelled);
            }
            job->ready.release();
            QMetaObject::invokeMethod(this, [this, job] {
                if (job == m_job) { // otherwise it has already arrived, or another file is being shown
                    take(std::move(job->mesh));
                    Q_EMIT finished(m_path);
                }
            }, Qt::QueuedConnection);
        });
        // Small models are ready at once: avoid a flashing notice.
        if (job->ready.tryAcquire(1, 80)) {
            take(std::move(job->mesh));
        }
    }
    return !m_done ? State::Running : m_active ? State::Ready : State::Failed;
}

void MeshPreview::take(Mesh mesh)
{
    m_job.reset();
    m_done = true;
    if (mesh.error.isEmpty() && mesh.triangles > 0) {
        clear();
        setVertexData(mesh.vertices);
        setStride(6 * int(sizeof(float)));
        setBounds(mesh.min, mesh.max);
        setPrimitiveType(PrimitiveType::Triangles);
        addAttribute(Attribute::PositionSemantic, 0, Attribute::F32Type);
        addAttribute(Attribute::NormalSemantic, 3 * int(sizeof(float)), Attribute::F32Type);
        update();
        m_center = (mesh.min + mesh.max) / 2;
        m_radius = std::max(1e-20f, (mesh.max - mesh.min).length() / 2);
        m_active = true;
    }
    mesh.vertices.clear();
    m_mesh = std::move(mesh);
    Q_EMIT changed();
}

QString MeshPreview::summary() const
{
    const QLocale locale;
    QString text;
    if (m_mesh.millimeters > 0) {
        // Y and Z go back to their place: in 3D printing the height is Z.
        const QVector3D size = (m_mesh.max - m_mesh.min) * float(m_mesh.millimeters);
        const auto number = [&](float v) {
            QString s = locale.toString(v, 'f', 1);
            if (s.endsWith(locale.decimalPoint() + QLatin1Char('0'))) {
                s.chop(2);
            }
            return s;
        };
        text = QStringLiteral("%1 × %2 × %3 mm · ").arg(number(size.x()), number(size.z()), number(size.y()));
    }
    return text + i18np("1 triangle", "%1 triangles", m_mesh.triangles);
}
