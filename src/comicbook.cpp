// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "comicbook.h"
#include "archiveextractor.h"
#include "archivereader.h"
#include "filekey.h"

#include <QCollator>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

struct ComicBook::Job {
    std::atomic_bool cancelled{false};
};

ComicBook::ComicBook(QObject *parent)
    : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
}

ComicBook::~ComicBook()
{
    if (m_job) {
        m_job->cancelled = true;
    }
    m_pool.waitForDone();
}

bool ComicBook::handles(const QMimeType &mime)
{
    static const QStringList names{QStringLiteral("application/vnd.comicbook+zip"), QStringLiteral("application/vnd.comicbook-rar"), QStringLiteral("application/x-cbz"),
                                   QStringLiteral("application/x-cbr"), QStringLiteral("application/x-cb7"), QStringLiteral("application/x-cbt")};
    return names.contains(mime.name());
}

void ComicBook::reset()
{
    if (m_job) {
        m_job->cancelled = true;
        m_job.reset();
        m_pool.waitForDone(); // it writes to the folder about to disappear; once cancelled, it ends quickly
    }
    m_folder.reset();
    m_files.clear();
    m_pages.clear();
    m_key.clear();
    m_path.clear();
    m_error.clear();
    m_page = m_target = 0;
    m_loading = -1;
    m_state = State::Failed;
}

ComicBook::State ComicBook::request(const QString &path)
{
    if (path.isEmpty()) {
        if (!m_key.isEmpty()) {
            reset();
        }
        return State::Failed;
    }
    const QString key = fileKey(path);
    if (key == m_key) {
        return m_state;
    }
    reset();
    m_key = key;
    m_path = path;
    m_state = State::Running;
    m_folder = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/peekspace-XXXXXX"));
    const auto job = std::make_shared<Job>();
    m_job = job;
    m_pool.start([this, job, path] {
        std::vector<Page> pages;
        const auto result = ArchiveReader::list(path, job->cancelled, [&](ArchiveEntry &&entry, qint64) {
            static const QStringList images{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"), QStringLiteral("webp"), QStringLiteral("gif"),
                                            QStringLiteral("avif"), QStringLiteral("jxl"), QStringLiteral("bmp"), QStringLiteral("tif"), QStringLiteral("tiff")};
            const QString name = entry.path.section(QLatin1Char('/'), -1);
            if (!entry.dir && !entry.link && images.contains(QFileInfo(name).suffix().toLower()) && !name.startsWith(QLatin1Char('.'))
                && !entry.path.contains(QLatin1String("__MACOSX"))) {
                pages.push_back({entry.path, entry.ordinal});
            }
        });
        QCollator collator;
        collator.setNumericMode(true); // page2 before page10
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::stable_sort(pages.begin(), pages.end(), [&](const Page &a, const Page &b) {
            return collator.compare(a.name, b.name) < 0;
        });
        QMetaObject::invokeMethod(this, [this, job, pages = std::move(pages), error = result.error]() mutable {
            if (job != m_job) {
                return;
            }
            m_job.reset();
            m_pages = std::move(pages);
            if (m_pages.empty()) {
                m_error = error;
                m_state = error.isEmpty() ? State::NoPages : State::Failed;
                Q_EMIT finished(m_path);
            } else {
                load(0);
            }
        }, Qt::QueuedConnection);
    });
    return m_state;
}

void ComicBook::turn(int direction)
{
    if (m_state != State::Ready) {
        return;
    }
    const int next = qBound(0, m_target + direction, count() - 1);
    if (next == m_target) {
        return;
    }
    m_target = next;
    if (m_files.contains(next)) {
        loaded(next, m_files.value(next), {});
    } else if (m_loading != next) {
        load(next);
    }
}

void ComicBook::load(int page)
{
    if (m_job) {
        m_job->cancelled = true;
    }
    const auto job = std::make_shared<Job>();
    m_job = job;
    m_loading = page;
    const Page &p = m_pages[size_t(page)];
    const QString file = m_folder->filePath(QStringLiteral("%1.%2").arg(page).arg(QFileInfo(p.name).suffix().toLower()));
    m_pool.start([this, job, page, file, path = m_path, ordinal = p.ordinal] {
        QFile::remove(file);
        const QString error = job->cancelled ? QStringLiteral("-") : ArchiveReader::extract(path, ordinal, file, ArchiveExtractor::maxSize, job->cancelled);
        QMetaObject::invokeMethod(this, [this, job, page, file, error] {
            if (job == m_job) {
                m_job.reset();
                m_loading = -1;
                loaded(page, error.isEmpty() ? file : QString(), error);
            }
        }, Qt::QueuedConnection);
    });
}

void ComicBook::loaded(int page, const QString &file, const QString &error)
{
    if (!file.isEmpty()) {
        m_files.insert(page, file);
    }
    if (page == m_target) {
        if (m_state == State::Running) {
            m_error = error;
            m_state = error.isEmpty() ? State::Ready : State::Failed;
            Q_EMIT finished(m_path);
        } else if (error.isEmpty()) {
            m_page = page;
            Q_EMIT pageReady();
        } else {
            Q_EMIT pageFailed(page, error);
        }
    }
    if (m_state != State::Ready) {
        return;
    }
    // The copies may live in memory: keep only the nearby pages.
    for (auto it = m_files.begin(); it != m_files.end();) {
        if (qAbs(it.key() - m_target) > 4 && it.key() != m_page) {
            QFile::remove(it.value());
            it = m_files.erase(it);
        } else {
            ++it;
        }
    }
    // Prepare the next page in advance, so that leafing through never waits.
    if (error.isEmpty() && m_loading < 0) {
        for (const int next : {m_target + 1, m_target - 1}) {
            if (next >= 0 && next < count() && !m_files.contains(next)) {
                load(next);
                break;
            }
        }
    }
}
