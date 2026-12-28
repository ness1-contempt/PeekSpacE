// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// CBZ, CBR, CB7 and CBT comics: archives of images, shown one page at a time.
#pragma once

#include <QHash>
#include <QMimeType>
#include <QObject>
#include <QStringList>
#include <QTemporaryDir>
#include <QThreadPool>

#include <atomic>
#include <memory>
#include <vector>

class ComicBook : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Ready,
        Running,
        Failed,
        NoPages, // readable archive but without images
    };

    explicit ComicBook(QObject *parent = nullptr);
    ~ComicBook() override;

    static bool handles(const QMimeType &mime);
    State request(const QString &path); // empty = close

    QString error() const { return m_error; }
    int count() const { return int(m_pages.size()); }
    int page() const { return m_page; } // the one shown
    QString pageFile() const { return m_files.value(m_page); }
    // Forward or back; the result comes with pageReady.
    void turn(int direction);

Q_SIGNALS:
    void finished(const QString &path); // first page ready, or failed
    void pageReady();
    void pageFailed(int page, const QString &error);

private:
    struct Job;
    struct Page {
        QString name;
        int ordinal;
    };
    void reset();
    void load(int page);
    void loaded(int page, const QString &file, const QString &error);

    QThreadPool m_pool;
    std::shared_ptr<Job> m_job;
    std::unique_ptr<QTemporaryDir> m_folder;
    QString m_key;
    QString m_path;
    QString m_error;
    std::vector<Page> m_pages;
    QHash<int, QString> m_files; // extracted pages, only the nearby ones
    int m_page = 0;
    int m_target = 0; // the one requested
    int m_loading = -1;
    State m_state = State::Failed;
};
