// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "archiveextractor.h"
#include "archivereader.h"
#include "filekey.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>

struct ArchiveExtractor::Job {
    std::atomic_bool cancelled{false};
};

namespace
{
constexpr qint64 maxCache = 400ll * 1024 * 1024;
}

ArchiveExtractor::ArchiveExtractor(QObject *parent)
    : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
}

ArchiveExtractor::~ArchiveExtractor()
{
    cancel();
    m_pool.waitForDone();
}

void ArchiveExtractor::cancel()
{
    if (m_job) {
        m_job->cancelled = true;
        m_job.reset();
    }
}

void ArchiveExtractor::extract(const QString &archive, int ordinal, const QString &name, qint64 time, const QStringList &inside)
{
    cancel();
    const QString key = fileKey(archive) + QLatin1Char('|') + (inside.isEmpty() ? QString::number(ordinal) : QStringLiteral("d/") + inside.join(QLatin1Char('/')));
    if (const QString known = m_files.value(key); !known.isEmpty() && QFileInfo::exists(known)) {
        Q_EMIT finished(known, {}, {});
        return;
    }
    if (!m_folder || !m_folder->isValid() || !QFileInfo::exists(m_folder->path())) {
        m_folder = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/peekspace-XXXXXX"));
        m_files.clear();
        m_kept.clear();
    }
    // One subfolder per file: the real name is kept even when it repeats.
    const QString folder = m_folder->filePath(QString::number(++m_counter));
    if (!m_folder->isValid() || !QDir().mkpath(folder)) {
        Q_EMIT finished({}, i18n("Cannot create the temporary copy"), {});
        return;
    }
    const QString file = folder + QLatin1Char('/') + ArchiveReader::safeName(name);
    const auto job = std::make_shared<Job>();
    m_job = job;
    m_pool.start([this, job, archive, ordinal, file, folder, key, time, inside] {
        QString error;
        QString warning;
        if (inside.isEmpty()) {
            error = ArchiveReader::extract(archive, ordinal, file, maxSize, job->cancelled);
        } else if (!QDir().mkpath(file)) {
            error = i18n("Cannot create the temporary copy");
        } else {
            const auto result = ArchiveReader::extractFolder(archive, inside, file, maxFolderSize, job->cancelled);
            error = result.error;
            if (result.skipped > 0) {
                warning = i18np("1 link skipped", "%1 links skipped", result.skipped);
            }
        }
        if (inside.isEmpty() && error.isEmpty() && !job->cancelled && time > 0) {
            QFile f(file);
            if (f.open(QIODevice::ReadWrite)) {
                f.setFileTime(QDateTime::fromSecsSinceEpoch(time), QFileDevice::FileModificationTime);
            }
        }
        if (!error.isEmpty() || job->cancelled) {
            QDir(folder).removeRecursively();
        }
        QMetaObject::invokeMethod(this, [this, job, file, folder, key, error, warning] {
            if (job != m_job) {
                QDir(folder).removeRecursively();
                return;
            }
            m_job.reset();
            if (error.isEmpty()) {
                m_files.insert(key, file);
            }
            Q_EMIT finished(error.isEmpty() ? file : QString(), error, warning);
        }, Qt::QueuedConnection);
    });
}

void ArchiveExtractor::keep(const QString &file)
{
    m_kept.insert(file);
}

void ArchiveExtractor::clean(const QStringList &inUse)
{
    if (!inUse.isEmpty()) { // the preview is open: free space only when needed
        qint64 total = 0;
        for (const QString &file : std::as_const(m_files)) {
            total += QFileInfo(file).size();
        }
        if (total < maxCache) {
            return;
        }
    }
    for (auto it = m_files.begin(); it != m_files.end();) {
        if (m_kept.contains(*it) || inUse.contains(*it)) {
            ++it;
        } else {
            QDir(QFileInfo(*it).absolutePath()).removeRecursively();
            it = m_files.erase(it);
        }
    }
}
