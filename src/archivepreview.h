// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Tree list of the contents of an archive, read in a thread and shown as it grows.
#pragma once

#include "archivereader.h"

#include <QAbstractListModel>
#include <QHash>
#include <QMimeDatabase>
#include <QThreadPool>

#include <memory>

class ArchivePreview : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged)
    Q_PROPERTY(int currentRow READ currentRow NOTIFY currentChanged)

public:
    enum class State {
        Ready, // even if it is still reading
        Running,
        Failed,
    };
    enum Role {
        NameRole = Qt::UserRole,
        IconRole,
        DepthRole,
        DirRole,
        OpenRole,
        SizeRole,
        DateRole,
        LockedRole,
    };

    explicit ArchivePreview(QObject *parent = nullptr);
    ~ArchivePreview() override;

    State request(const QString &path); // empty = close
    bool reading() const { return !m_done; }
    QString error() const { return m_error; }
    QString summary() const { return m_summary; }

    Q_INVOKABLE void toggle(int row);

    struct Item {
        QString name;
        QString problem; // why it cannot be opened; empty = it can
        int ordinal = -1;
        qint64 time = 0;
        bool file = false;
        QStringList folder; // inner path, folders only
    };
    Item item(int row) const;
    QString path() const { return m_path; }
    // The file opened from the list: it stays highlighted, and the arrows move from there.
    int currentRow() const;
    void setCurrentRow(int row);
    int neighbour(int direction) const; // row of the next file that can be opened, -1 = no more

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
    void summaryChanged();
    void currentChanged();
    void finished(const QString &path); // the first content is ready, or reading failed

private:
    struct Job;
    struct Node {
        QString name;
        int ordinal = -1;
        qint64 size = -1;
        qint64 time = 0;
        int parent = -1;
        int depth = -1;
        bool dir = false;
        bool link = false;
        bool encrypted = false;
        bool open = false;
        bool sorted = true;
        std::vector<int> children;
    };

    void reset();
    void drain(const std::shared_ptr<Job> &job);
    void add(const ArchiveEntry &entry);
    void append(int node, std::vector<int> &rows);
    void openSingleFolders();
    void rebuild();
    void updateSummary();
    QString iconFor(const Node &node) const;

    QThreadPool m_pool;
    std::shared_ptr<Job> m_job;
    QMimeDatabase m_mimes;
    mutable QHash<QString, QString> m_icons; // extension -> icon
    QString m_key;
    QString m_path;
    QString m_error;
    QString m_summary;
    std::vector<Node> m_nodes; // the first is the root, invisible
    QHash<std::pair<int, QString>, int> m_index;
    std::vector<int> m_rows; // visible nodes, in order
    qint64 m_files = 0;
    qint64 m_bytes = 0;
    int m_percent = 0;
    int m_current = -1; // a node
    bool m_locked = false;
    bool m_limited = false;
    bool m_done = false;
    bool m_active = false; // there is something to show
    bool m_touched = false; // the user has already opened or closed something
};
