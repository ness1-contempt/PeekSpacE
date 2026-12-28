// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "archivereader.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>

#include <archive.h>
#include <archive_entry.h>

#include <memory>

namespace
{
struct Source {
    QFile file;
    const std::atomic_bool &cancelled;
    QByteArray buffer;
};

// Our own block reader, so that a huge archive can be interrupted at any time.
la_ssize_t readBlock(archive *a, void *data, const void **block)
{
    auto *source = static_cast<Source *>(data);
    if (source->cancelled) {
        archive_set_error(a, ECANCELED, "cancelled");
        return ARCHIVE_FATAL;
    }
    const qint64 n = source->file.read(source->buffer.data(), source->buffer.size());
    if (n < 0) {
        archive_set_error(a, EIO, "read error");
        return ARCHIVE_FATAL;
    }
    *block = source->buffer.constData();
    return n;
}

la_int64_t skipBlock(archive *, void *data, la_int64_t request)
{
    auto *source = static_cast<Source *>(data);
    const qint64 from = source->file.pos();
    const qint64 to = qMin(source->file.size(), from + qMax<la_int64_t>(request, 0));
    return source->file.seek(to) ? to - from : 0;
}

la_int64_t seekBlock(archive *, void *data, la_int64_t offset, int whence)
{
    auto *source = static_cast<Source *>(data);
    const qint64 base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? source->file.pos() : source->file.size();
    const qint64 to = base + offset;
    return to >= 0 && source->file.seek(to) ? to : qint64(ARCHIVE_FATAL);
}

using Reader = std::unique_ptr<archive, decltype(&archive_read_free)>;

bool open(archive *a, Source &source, bool raw)
{
    // Built-in filters only: "all" could launch external programs.
    archive_read_support_filter_gzip(a);
    archive_read_support_filter_bzip2(a);
    archive_read_support_filter_xz(a);
    archive_read_support_filter_lzma(a);
    archive_read_support_filter_lzip(a);
    archive_read_support_filter_zstd(a);
    archive_read_support_filter_lz4(a);
    archive_read_support_filter_compress(a);
    archive_read_support_filter_rpm(a);
    if (raw) {
        archive_read_support_format_raw(a);
    } else {
        archive_read_support_format_all(a);
    }
    archive_read_set_read_callback(a, readBlock);
    archive_read_set_skip_callback(a, skipBlock);
    archive_read_set_seek_callback(a, seekBlock);
    archive_read_set_callback_data(a, &source);
    return archive_read_open1(a) == ARCHIVE_OK;
}

QString rawPath(archive_entry *entry)
{
    if (const char *utf8 = archive_entry_pathname_utf8(entry)) {
        return QString::fromUtf8(utf8);
    }
    const char *raw = archive_entry_pathname(entry);
    if (!raw) {
        return {};
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(QByteArrayView(raw));
    return decoder.hasError() ? QString::fromLatin1(raw) : text; // old Windows zip files
}

// Some Windows zip files separate folders with backslashes.
QString entryPath(archive *a, archive_entry *entry)
{
    QString path = rawPath(entry);
    if ((archive_format(a) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ZIP && !path.contains(QLatin1Char('/'))) {
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    }
    return path;
}

bool mentionsEncryption(const char *text)
{
    return text && QByteArray(text).toLower().contains("encrypt");
}
}

bool ArchiveReader::handles(const QMimeType &mime)
{
    static const QStringList names{
        QStringLiteral("application/zip"),
        QStringLiteral("application/x-7z-compressed"),
        QStringLiteral("application/vnd.rar"),
        QStringLiteral("application/x-rar"),
        QStringLiteral("application/x-tar"),
        QStringLiteral("application/x-compressed-tar"),
        QStringLiteral("application/x-bzip-compressed-tar"),
        QStringLiteral("application/x-bzip2-compressed-tar"),
        QStringLiteral("application/x-bzip3-compressed-tar"),
        QStringLiteral("application/x-xz-compressed-tar"),
        QStringLiteral("application/x-lzma-compressed-tar"),
        QStringLiteral("application/x-lzip-compressed-tar"),
        QStringLiteral("application/x-zstd-compressed-tar"),
        QStringLiteral("application/x-lz4-compressed-tar"),
        QStringLiteral("application/x-tarz"),
        QStringLiteral("application/gzip"),
        QStringLiteral("application/x-bzip"),
        QStringLiteral("application/x-bzip2"),
        QStringLiteral("application/x-xz"),
        QStringLiteral("application/x-lzma"),
        QStringLiteral("application/zstd"),
        QStringLiteral("application/x-lz4"),
        QStringLiteral("application/x-cd-image"),
        QStringLiteral("application/vnd.efi.iso"),
        QStringLiteral("application/x-iso9660-image"),
        QStringLiteral("application/vnd.debian.binary-package"),
        QStringLiteral("application/x-deb"),
        QStringLiteral("application/x-rpm"),
        QStringLiteral("application/vnd.ms-cab-compressed"),
        QStringLiteral("application/x-cpio"),
        QStringLiteral("application/x-lha"),
        QStringLiteral("application/x-xar"),
        QStringLiteral("application/x-java-archive"),
        QStringLiteral("application/java-archive"),
        QStringLiteral("application/vnd.android.package-archive"),
    };
    return names.contains(mime.name());
}

ArchiveReader::Result ArchiveReader::list(const QString &path,
                                          const std::atomic_bool &cancelled,
                                          const std::function<void(ArchiveEntry &&, qint64)> &sink)
{
    const QString damaged = i18n("Damaged or unreadable archive");
    const QString locked = i18n("Password-protected archive: the file names are encrypted too");
    Result result;
    int count = 0;
    int ordinal = -1;

    // Second pass only for compressed files that are not archives, such as a plain .gz.
    for (const bool raw : {false, true}) {
        Source source{QFile(path), cancelled, QByteArray(256 * 1024, Qt::Uninitialized)};
        if (!source.file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
            result.error = damaged;
            return result;
        }
        const Reader reader(archive_read_new(), archive_read_free);
        archive *a = reader.get();
        const bool opened = open(a, source, raw);
        archive_entry *entry = nullptr;
        int status = opened ? archive_read_next_header(a, &entry) : ARCHIVE_FATAL;
        if (raw) {
            // The "raw" format accepts anything: it only makes sense if there really was compression.
            if (status < ARCHIVE_WARN || archive_filter_count(a) < 2) {
                result.error = damaged;
                return result;
            }
            ArchiveEntry e;
            e.path = QFileInfo(path).completeBaseName();
            // Read a test block, so that a damaged file is not taken for a good one.
            const void *block;
            size_t size;
            la_int64_t offset;
            if (archive_read_data_block(a, &block, &size, &offset) < ARCHIVE_WARN) {
                result.error = damaged;
                return result;
            }
            sink(std::move(e), source.file.size());
            return result;
        }
        for (; status >= ARCHIVE_WARN && status != ARCHIVE_EOF; status = archive_read_next_header(a, &entry)) {
            if (cancelled) {
                return result;
            }
            if (count >= maxEntries) {
                result.limited = true;
                return result;
            }
            ArchiveEntry e;
            e.ordinal = ++ordinal;
            e.path = entryPath(a, entry);
            if (e.path.isEmpty()) {
                continue;
            }
            e.dir = archive_entry_filetype(entry) == AE_IFDIR || e.path.endsWith(QLatin1Char('/'));
            e.link = archive_entry_filetype(entry) == AE_IFLNK || archive_entry_hardlink(entry);
            if (archive_entry_size_is_set(entry) && !e.dir && !e.link) {
                e.size = archive_entry_size(entry);
            }
            if (archive_entry_mtime_is_set(entry)) {
                e.time = archive_entry_mtime(entry);
            }
            e.encrypted = archive_entry_is_data_encrypted(entry);
            ++count;
            sink(std::move(e), archive_filter_bytes(a, -1));
        }
        if (cancelled || status == ARCHIVE_EOF) {
            if (count == 0 && !cancelled && archive_filter_count(a) > 1 && archive_format(a) == ARCHIVE_FORMAT_EMPTY) {
                ArchiveEntry e; // an empty file, compressed
                e.path = QFileInfo(path).completeBaseName();
                e.size = 0;
                sink(std::move(e), source.file.size());
            }
            return result;
        }
        if (count > 0) {
            result.error = i18n("incomplete list");
            return result;
        }
        // After a failed open, has_encrypted_entries crashes libarchive 3.8.
        if (mentionsEncryption(archive_error_string(a)) || (opened && archive_read_has_encrypted_entries(a) > 0)) {
            result.error = locked;
            return result;
        }
    }
    return result;
}

QString ArchiveReader::extract(const QString &path, int ordinal, const QString &destination, qint64 maxSize, const std::atomic_bool &cancelled)
{
    const QString damaged = i18n("Damaged file: cannot extract it");
    for (const bool raw : {false, true}) {
        Source source{QFile(path), cancelled, QByteArray(256 * 1024, Qt::Uninitialized)};
        if (!source.file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
            return i18n("The archive can no longer be read");
        }
        const Reader reader(archive_read_new(), archive_read_free);
        archive *a = reader.get();
        archive_entry *entry = nullptr;
        int status = open(a, source, raw) ? archive_read_next_header(a, &entry) : ARCHIVE_FATAL;
        if (!raw && status != ARCHIVE_OK && status != ARCHIVE_WARN) {
            if (status == ARCHIVE_EOF && archive_format(a) == ARCHIVE_FORMAT_EMPTY) {
                QFile empty(destination);
                return empty.open(QIODevice::WriteOnly) ? QString() : damaged;
            }
            continue; // maybe just a compressed file
        }
        for (int i = 0; i < ordinal && status >= ARCHIVE_WARN && status != ARCHIVE_EOF; ++i) {
            status = archive_read_next_header(a, &entry);
        }
        if (cancelled || status < ARCHIVE_WARN || status == ARCHIVE_EOF) {
            return damaged;
        }
        if (archive_entry_is_data_encrypted(entry)) {
            return i18n("Password-protected file");
        }
        QFile out(destination);
        if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return i18n("Cannot create the temporary copy");
        }
        QByteArray block(256 * 1024, Qt::Uninitialized);
        qint64 total = 0;
        while (true) {
            const la_ssize_t n = archive_read_data(a, block.data(), size_t(block.size()));
            if (n == 0) {
                return out.flush() ? QString() : i18n("Out of temporary space");
            }
            if (n < 0 || cancelled) {
                return mentionsEncryption(archive_error_string(a)) ? i18n("Password-protected file") : damaged;
            }
            total += n;
            if (total > maxSize) { // the declared size can lie
                return i18n("File too large to preview (over 200 MB)");
            }
            if (out.write(block.constData(), n) != n) {
                return i18n("Out of temporary space");
            }
        }
    }
    return damaged;
}

QStringList ArchiveReader::parts(const QString &path)
{
    QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    parts.removeAll(QStringLiteral("."));
    if (parts.size() > 128) { // paths crafted to cause harm
        parts = QStringList{parts.mid(0, 127)} << parts.mid(127).join(QLatin1Char('/'));
    }
    return parts;
}

QString ArchiveReader::safeName(QString name)
{
    name = name.section(QLatin1Char('/'), -1);
    for (QChar &c : name) {
        if (c.unicode() < 32 || c == QLatin1Char('/') || c.unicode() == 127) {
            c = QLatin1Char('_');
        }
    }
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        return QStringLiteral("file");
    }
    if (name.toUtf8().size() > 200) { // file system limit: 255 bytes
        const QString suffix = QFileInfo(name).suffix().left(10);
        while (name.toUtf8().size() > 180) {
            name.chop(1);
        }
        name += QLatin1Char('.') + suffix;
    }
    return name;
}

ArchiveReader::FolderResult ArchiveReader::extractFolder(const QString &path, const QStringList &folder, const QString &destination, qint64 maxSize, const std::atomic_bool &cancelled)
{
    FolderResult result;
    Source source{QFile(path), cancelled, QByteArray(256 * 1024, Qt::Uninitialized)};
    if (!source.file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        result.error = i18n("The archive can no longer be read");
        return result;
    }
    const Reader reader(archive_read_new(), archive_read_free);
    archive *a = reader.get();
    archive_entry *entry = nullptr;
    int status = open(a, source, false) ? archive_read_next_header(a, &entry) : ARCHIVE_FATAL;
    QByteArray block(256 * 1024, Qt::Uninitialized);
    qint64 total = 0;
    int count = 0;
    for (; status >= ARCHIVE_WARN && status != ARCHIVE_EOF; status = archive_read_next_header(a, &entry)) {
        const QString name = entryPath(a, entry);
        const QStringList names = parts(name);
        if (names.size() <= folder.size() || names.mid(0, folder.size()) != folder) {
            continue;
        }
        if (cancelled || ++count > 50000) {
            result.error = i18n("The folder contains too many files");
            return result;
        }
        const bool dir = archive_entry_filetype(entry) == AE_IFDIR || name.endsWith(QLatin1Char('/'));
        if (!dir && (archive_entry_filetype(entry) != AE_IFREG || archive_entry_hardlink(entry))) {
            ++result.skipped; // a link could point outside
            continue;
        }
        QString target = destination;
        for (qsizetype i = folder.size(); i < names.size() - (dir ? 0 : 1); ++i) {
            target += QLatin1Char('/') + safeName(names.at(i));
        }
        const QString failed = i18n("Cannot create the temporary copy");
        if (!QDir().mkpath(target)) {
            result.error = failed;
            return result;
        }
        if (dir) {
            continue;
        }
        if (archive_entry_is_data_encrypted(entry)) {
            result.error = i18n("The folder contains password-protected files");
            return result;
        }
        QFile out(target + QLatin1Char('/') + safeName(names.last()));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) { // repeated name: the last one wins
            result.error = failed;
            return result;
        }
        la_ssize_t n;
        while ((n = archive_read_data(a, block.data(), size_t(block.size()))) > 0) {
            total += n;
            if (cancelled || total > maxSize) {
                result.error = i18n("Folder too large to drag (over 500 MB)");
                return result;
            }
            if (out.write(block.constData(), n) != n) {
                result.error = i18n("Out of temporary space");
                return result;
            }
        }
        if (n < 0 || !out.flush()) {
            result.error = i18n("Damaged archive: the folder cannot be fully extracted");
            return result;
        }
        if (archive_entry_mtime_is_set(entry)) {
            out.setFileTime(QDateTime::fromSecsSinceEpoch(archive_entry_mtime(entry)), QFileDevice::FileModificationTime);
        }
    }
    if (status != ARCHIVE_EOF) {
        // Better nothing than half a folder mistaken for a complete one.
        result.error = i18n("Damaged archive: the folder cannot be fully extracted");
    }
    return result;
}
