// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "archivepreview.h"
#include "archiveextractor.h"
#include "filekey.h"

#include <KLocalizedString>

#include <QCollator>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocale>
#include <QMutex>
#include <QSemaphore>

#include <algorithm>

struct ArchivePreview::Job {
    std::atomic_bool cancelled{false};
    QSemaphore first; // released when reading ends
    QMutex mutex;
    std::vector<ArchiveEntry> pending;
    ArchiveReader::Result result;
    qint64 progress = 0;
    qint64 total = 1;
    bool done = false;
};

ArchivePreview::ArchivePreview(QObject *parent)
    : QAbstractListModel(parent)
{
    m_pool.setMaxThreadCount(1);
}

ArchivePreview::~ArchivePreview()
{
    if (m_job) {
        m_job->cancelled = true;
    }
    m_pool.waitForDone();
}

void ArchivePreview::reset()
{
    if (m_job) {
        m_job->cancelled = true;
        m_job.reset();
    }
    beginResetModel();
    m_rows.clear();
    m_nodes.clear();
    m_index.clear();
    endResetModel();
    m_key.clear();
    m_path.clear();
    m_error.clear();
    m_summary.clear();
    m_files = m_bytes = 0;
    m_percent = 0;
    m_current = -1;
    m_locked = m_limited = m_done = m_touched = false;
    m_active = false;
}

ArchivePreview::State ArchivePreview::request(const QString &path)
{
    if (path.isEmpty()) {
        if (!m_key.isEmpty()) {
            reset();
        }
        return State::Failed;
    }
    const QString key = fileKey(path);
    if (key != m_key) {
        reset();
        m_key = key;
        m_path = path;
        m_nodes.emplace_back();
        m_nodes[0].dir = m_nodes[0].open = true;
        const auto job = std::make_shared<Job>();
        job->total = qMax<qint64>(1, QFileInfo(path).size());
        m_job = job;
        m_pool.start([this, job, path] {
            const auto notify = [&] {
                QMetaObject::invokeMethod(this, [this, job] {
                    if (job == m_job) {
                        const bool before = m_active || m_done;
                        drain(job);
                        if (!before) {
                            Q_EMIT finished(m_path);
                        }
                    }
                }, Qt::QueuedConnection);
            };
            // Refresh the view less and less often: rebuilding it costs in proportion to the entries.
            QElapsedTimer timer;
            timer.start();
            qint64 interval = 250;
            const auto result = ArchiveReader::list(path, job->cancelled, [&](ArchiveEntry &&entry, qint64 progress) {
                {
                    const QMutexLocker lock(&job->mutex);
                    job->pending.push_back(std::move(entry));
                    job->progress = progress;
                }
                if (timer.elapsed() > interval) {
                    timer.restart();
                    interval = qMin<qint64>(interval * 3 / 2, 2000);
                    notify();
                }
            });
            {
                const QMutexLocker lock(&job->mutex);
                job->result = result;
                job->done = true;
            }
            job->first.release();
            notify();
        });
        // Almost all archives are ready at once: avoid a flashing notice.
        if (job->first.tryAcquire(1, 80)) {
            drain(job);
        }
    }
    return m_active ? State::Ready : m_done ? State::Failed : State::Running;
}

void ArchivePreview::drain(const std::shared_ptr<Job> &job)
{
    std::vector<ArchiveEntry> entries;
    {
        const QMutexLocker lock(&job->mutex);
        entries.swap(job->pending);
        m_percent = int(qBound(qint64(0), job->progress * 100 / job->total, qint64(99)));
        m_done = job->done;
        m_error = job->result.error;
        m_limited = job->result.limited;
    }
    for (const ArchiveEntry &entry : entries) {
        add(entry);
    }
    if (m_done) {
        m_job.reset();
    }
    if (!entries.empty()) {
        if (!m_touched) {
            openSingleFolders();
        }
        rebuild();
    }
    if (m_done && m_nodes.size() <= 1 && m_error.isEmpty()) {
        m_error = i18n("Empty archive");
    }
    updateSummary();
    m_active = m_nodes.size() > 1;
}

void ArchivePreview::add(const ArchiveEntry &entry)
{
    const QStringList parts = ArchiveReader::parts(entry.path);
    if (parts.isEmpty()) {
        return;
    }
    int at = 0;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const bool last = i == parts.size() - 1;
        const std::pair<int, QString> key(at, parts.at(i));
        int next = m_index.value(key, -1);
        if (next < 0) {
            next = int(m_nodes.size());
            Node node;
            node.name = parts.at(i);
            node.parent = at;
            node.depth = m_nodes[size_t(at)].depth + 1;
            node.dir = !last || entry.dir;
            m_nodes.push_back(std::move(node));
            m_nodes[size_t(at)].children.push_back(next);
            m_nodes[size_t(at)].sorted = false;
            m_nodes[size_t(at)].dir = true;
            m_index.insert(key, next);
            if (last && !entry.dir) {
                ++m_files;
            }
        }
        at = next;
    }
    // In tar files the same name can repeat: the last one wins, as when extracting.
    Node &node = m_nodes[size_t(at)];
    node.ordinal = entry.ordinal;
    node.time = entry.time;
    node.link = entry.link;
    node.encrypted = entry.encrypted;
    if (!node.dir) {
        m_bytes += qMax<qint64>(entry.size, 0) - qMax<qint64>(node.size, 0);
        node.size = entry.size;
    }
    m_locked = m_locked || entry.encrypted;
}

// A single folder containing everything: start from what is inside it.
void ArchivePreview::openSingleFolders()
{
    for (Node &node : m_nodes) {
        node.open = false;
    }
    m_nodes[0].open = true;
    int at = 0;
    while (m_nodes[size_t(at)].children.size() == 1) {
        at = m_nodes[size_t(at)].children.front();
        if (!m_nodes[size_t(at)].dir) {
            break;
        }
        m_nodes[size_t(at)].open = true;
    }
}

void ArchivePreview::append(int index, std::vector<int> &rows)
{
    Node &node = m_nodes[size_t(index)];
    if (!node.sorted) {
        QCollator collator;
        collator.setNumericMode(true); // photo2 before photo10
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::vector<std::pair<QCollatorSortKey, int>> keys;
        keys.reserve(node.children.size());
        for (const int child : node.children) {
            keys.emplace_back(collator.sortKey(m_nodes[size_t(child)].name), child);
        }
        std::stable_sort(keys.begin(), keys.end(), [this](const auto &a, const auto &b) {
            const bool x = m_nodes[size_t(a.second)].dir;
            const bool y = m_nodes[size_t(b.second)].dir;
            return x != y ? x : a.first < b.first;
        });
        for (size_t i = 0; i < keys.size(); ++i) {
            node.children[i] = keys[i].second;
        }
        node.sorted = true;
    }
    for (const int child : node.children) {
        rows.push_back(child);
        if (m_nodes[size_t(child)].open) {
            append(child, rows);
        }
    }
}

void ArchivePreview::rebuild()
{
    beginResetModel();
    m_rows.clear();
    append(0, m_rows);
    endResetModel();
    Q_EMIT currentChanged();
}

void ArchivePreview::toggle(int row)
{
    if (row < 0 || row >= int(m_rows.size())) {
        return;
    }
    const int index = m_rows[size_t(row)];
    if (!m_nodes[size_t(index)].dir) {
        return;
    }
    m_touched = true;
    if (m_nodes[size_t(index)].open) {
        const int depth = m_nodes[size_t(index)].depth;
        int end = row + 1;
        while (end < int(m_rows.size()) && m_nodes[size_t(m_rows[size_t(end)])].depth > depth) {
            ++end;
        }
        m_nodes[size_t(index)].open = false;
        if (end > row + 1) {
            beginRemoveRows({}, row + 1, end - 1);
            m_rows.erase(m_rows.begin() + row + 1, m_rows.begin() + end);
            endRemoveRows();
            Q_EMIT currentChanged();
        }
    } else {
        std::vector<int> rows;
        m_nodes[size_t(index)].open = true;
        append(index, rows);
        if (!rows.empty()) {
            beginInsertRows({}, row + 1, row + int(rows.size()));
            m_rows.insert(m_rows.begin() + row + 1, rows.begin(), rows.end());
            endInsertRows();
            Q_EMIT currentChanged();
        }
    }
    Q_EMIT dataChanged(this->index(row), this->index(row), {OpenRole});
}

ArchivePreview::Item ArchivePreview::item(int row) const
{
    Item result;
    if (row < 0 || row >= int(m_rows.size())) {
        return result;
    }
    const Node &node = m_nodes[size_t(m_rows[size_t(row)])];
    result.name = node.name;
    result.ordinal = node.ordinal;
    result.time = node.time;
    result.file = !node.dir && node.ordinal >= 0;
    if (node.dir) {
        for (int at = m_rows[size_t(row)]; at > 0; at = m_nodes[size_t(at)].parent) {
            result.folder.prepend(m_nodes[size_t(at)].name);
        }
        qint64 total = 0;
        std::vector<int> todo{m_rows[size_t(row)]};
        while (!todo.empty()) {
            const Node &n = m_nodes[size_t(todo.back())];
            todo.pop_back();
            total += qMax<qint64>(n.size, 0);
            if (n.encrypted) {
                result.problem = i18n("The folder contains password-protected files");
                return result;
            }
            todo.insert(todo.end(), n.children.begin(), n.children.end());
        }
        if (total > ArchiveExtractor::maxFolderSize) {
            result.problem = i18n("Folder too large to drag (over 500 MB)");
        }
        return result;
    }
    if (node.encrypted) {
        result.problem = i18n("Password-protected file");
    } else if (node.link) {
        result.problem = i18n("This is only a link to another file");
    } else if (node.size > ArchiveExtractor::maxSize) {
        result.problem = i18n("File too large to preview (over 200 MB)");
    }
    return result;
}

int ArchivePreview::currentRow() const
{
    const auto it = m_current < 0 ? m_rows.end() : std::find(m_rows.begin(), m_rows.end(), m_current);
    return it == m_rows.end() ? -1 : int(it - m_rows.begin());
}

void ArchivePreview::setCurrentRow(int row)
{
    m_current = row >= 0 && row < int(m_rows.size()) ? m_rows[size_t(row)] : -1;
    Q_EMIT currentChanged();
}

int ArchivePreview::neighbour(int direction) const
{
    const int from = currentRow();
    if (from < 0) {
        return -1;
    }
    for (int row = from + direction; row >= 0 && row < int(m_rows.size()); row += direction) {
        if (const Item i = item(row); i.file && i.problem.isEmpty()) {
            return row;
        }
    }
    return -1;
}

void ArchivePreview::updateSummary()
{
    const QLocale locale;
    QString text = i18np("1 file", "%1 files", m_files);
    if (m_bytes > 0) {
        text += QStringLiteral(" · ") + i18nc("size after extraction", "%1 extracted", locale.formattedDataSize(m_bytes));
    }
    // Status first: it must not disappear when space is short.
    if (m_locked) {
        text.prepend(i18n("password protected") + QStringLiteral(" · "));
    }
    if (!m_done) {
        text.prepend(i18nc("progress", "reading %1%", m_percent) + QStringLiteral(" · "));
    } else if (m_limited) {
        text.prepend(i18n("beginning only") + QStringLiteral(" · "));
    } else if (!m_error.isEmpty() && m_nodes.size() > 1) {
        text.prepend(m_error + QStringLiteral(" · "));
    }
    if (text != m_summary) {
        m_summary = text;
        Q_EMIT summaryChanged();
    }
}

QString ArchivePreview::iconFor(const Node &node) const
{
    if (node.dir) {
        return QStringLiteral("folder");
    }
    const QString suffix = node.name.section(QLatin1Char('.'), -1).toLower();
    const auto it = m_icons.constFind(suffix);
    if (it != m_icons.constEnd()) {
        return *it;
    }
    const QString icon = m_mimes.mimeTypeForFile(node.name, QMimeDatabase::MatchExtension).iconName();
    if (m_icons.size() < 1000) {
        m_icons.insert(suffix, icon);
    }
    return icon;
}

int ArchivePreview::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant ArchivePreview::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= int(m_rows.size())) {
        return {};
    }
    const Node &node = m_nodes[size_t(m_rows[size_t(index.row())])];
    switch (role) {
    case NameRole: {
        QString name = node.name; // a line break in the name would spill onto the row below
        for (QChar &c : name) {
            if (c.unicode() < 32 || c.unicode() == 0x2028 || c.unicode() == 0x2029) {
                c = QChar(0xFFFD);
            }
        }
        return name;
    }
    case IconRole:
        return iconFor(node);
    case DepthRole:
        return node.depth;
    case DirRole:
        return node.dir;
    case OpenRole:
        return node.open;
    case LockedRole:
        return node.encrypted;
    case SizeRole:
        if (node.dir) {
            return i18np("1 item", "%1 items", int(node.children.size()));
        }
        return node.link ? i18n("link") : node.size < 0 ? QString() : QLocale().formattedDataSize(node.size);
    case DateRole:
        return node.time > 0 ? QLocale().toString(QDateTime::fromSecsSinceEpoch(node.time).date(), QLocale::ShortFormat) : QString();
    }
    return {};
}

QHash<int, QByteArray> ArchivePreview::roleNames() const
{
    return {{NameRole, "name"}, {IconRole, "iconName"}, {DepthRole, "depth"}, {DirRole, "dir"}, {OpenRole, "open"}, {SizeRole, "size"}, {DateRole, "date"}, {LockedRole, "locked"}};
}
