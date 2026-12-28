// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Reads an archive with libarchive: the file list, a single file or an inner folder.
#pragma once

#include <QMimeType>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <vector>

struct ArchiveEntry {
    int ordinal = 0; // position in the archive, to find it again
    QString path; // '/' as separator
    qint64 size = -1; // -1 = not declared
    qint64 time = 0; // seconds since 1970, 0 = unknown
    bool dir = false;
    bool link = false;
    bool encrypted = false;
};

namespace ArchiveReader
{
constexpr int maxEntries = 200'000;

bool handles(const QMimeType &mime);

struct Result {
    QString error; // empty = read to the end
    bool limited = false; // stopped at maxEntries
};
// Meant for a worker thread. progress: bytes of the archive read.
Result list(const QString &path, const std::atomic_bool &cancelled, const std::function<void(ArchiveEntry &&, qint64 progress)> &sink);

// Inner path split into names, as in the list.
QStringList parts(const QString &path);
// A name coming from the archive, made harmless: it cannot leave the folder being written.
QString safeName(QString name);

struct FolderResult {
    QString error;
    int skipped = 0; // links, which are not extracted
};
// Extracts everything inside the inner folder into destination (which must exist).
FolderResult extractFolder(const QString &path, const QStringList &folder, const QString &destination, qint64 maxSize, const std::atomic_bool &cancelled);

// Extracts a single file. Returns the error message, empty on success.
QString extract(const QString &path, int ordinal, const QString &destination, qint64 maxSize, const std::atomic_bool &cancelled);
}
