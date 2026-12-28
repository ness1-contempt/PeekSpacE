// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// PDF text: letter positions, selection and copy permission.
// Pages are drawn by Qt Pdf; Poppler (the same as in Okular) only reads the text,
// in a separate thread because some pages take seconds.
#pragma once

#include <QHash>
#include <QObject>
#include <QRectF>
#include <QThreadPool>
#include <QVariantList>

#include <atomic>
#include <memory>

class PdfText : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int version READ version NOTIFY changed)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY changed)
    Q_PROPERTY(bool copyAllowed READ copyAllowed NOTIFY changed)

public:
    explicit PdfText(QObject *parent = nullptr);
    ~PdfText() override;

    void open(const QString &path); // empty path = close

    int version() const { return m_version; }
    bool hasSelection() const { return m_anchor != m_focus; }
    bool copyAllowed() const { return m_copyAllowed; }

    // Coordinates are fractions of the page, from 0 to 1.
    Q_INVOKABLE void requestPage(int page);
    Q_INVOKABLE bool textAt(int page, qreal x, qreal y) const;
    Q_INVOKABLE bool selectionAt(int page, qreal x, qreal y) const;
    Q_INVOKABLE void selectFrom(int page, qreal x, qreal y);
    Q_INVOKABLE void selectTo(int page, qreal x, qreal y);
    Q_INVOKABLE void selectWord(int page, qreal x, qreal y);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE QVariantList selectionRects(int page) const;
    Q_INVOKABLE QString selectedText() const;
    Q_INVOKABLE void copy() const;

Q_SIGNALS:
    void changed();

private:
    struct Letter {
        QString text;
        QRectF box;
        int line = 0;
        QPointF direction{1, 0}; // reading direction: different on rotated pages
    };
    using Letters = QList<Letter>;
    struct Source; // Poppler document, used by a single thread
    struct Position {
        int page = 0;
        int index = 0;
        auto operator<=>(const Position &) const = default;
    };

    static Letters readPage(Source &source, int page);
    int letterAt(int page, qreal x, qreal y) const;
    Position nearest(int page, qreal x, qreal y) const;
    void select(const Position &anchor, const Position &focus);

    QThreadPool m_pool;
    std::shared_ptr<Source> m_source;
    QHash<int, Letters> m_pages; // an empty page has been requested but not read yet
    Position m_anchor;
    Position m_focus;
    bool m_copyAllowed = false;
    int m_version = 0;
};
