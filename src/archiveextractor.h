// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Extracts one file, or one inner folder, at a time from an archive into a private temporary folder.
#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QThreadPool>

#include <atomic>
#include <memory>

class ArchiveExtractor : public QObject
{
    Q_OBJECT

public:
    static constexpr qint64 maxSize = 200ll * 1024 * 1024;
    static constexpr qint64 maxFolderSize = 500ll * 1024 * 1024;

    explicit ArchiveExtractor(QObject *parent = nullptr);
    ~ArchiveExtractor() override;

    // inside: path of an inner folder; empty = the file given by ordinal.
    // ordinal: position in the archive, as in ArchiveEntry. Cancels the previous extraction.
    void extract(const QString &archive, int ordinal, const QString &name, qint64 time, const QStringList &inside = {});
    void cancel();
    // The file was handed to another program: it stays until Dolphin closes.
    void keep(const QString &file);
    // Deletes everything except the files to keep and those in use.
    void clean(const QStringList &inUse = {});

Q_SIGNALS:
    void finished(const QString &file, const QString &error, const QString &warning);

private:
    struct Job;
    QThreadPool m_pool;
    std::shared_ptr<Job> m_job;
    std::unique_ptr<QTemporaryDir> m_folder;
    QHash<QString, QString> m_files; // key -> extracted file
    QSet<QString> m_kept;
    int m_counter = 0;
};
