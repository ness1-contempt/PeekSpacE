// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "pdftext.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QPointer>

#include <cmath>
#include <poppler-qt6.h>

struct PdfText::Source {
    QString path;
    std::unique_ptr<Poppler::Document> document;
    std::atomic_bool cancelled = false;
};

PdfText::PdfText(QObject *parent)
    : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
    Poppler::setDebugErrorFunction([](const QString &, const QVariant &) {}, {});
}

PdfText::~PdfText()
{
    if (m_source) {
        m_source->cancelled = true;
    }
    m_pool.waitForDone();
}

void PdfText::open(const QString &path)
{
    if (m_source) {
        m_source->cancelled = true;
    }
    m_source.reset();
    m_pages.clear();
    m_anchor = m_focus = {};
    m_copyAllowed = false;
    if (!path.isEmpty()) {
        m_source = std::make_shared<Source>();
        m_source->path = path;
        m_pool.start([this, source = m_source] {
            if (source->cancelled) {
                return;
            }
            source->document = Poppler::Document::load(source->path);
            const bool allowed = source->document && !source->document->isLocked() && source->document->okToCopy();
            QMetaObject::invokeMethod(this, [this, source, allowed] {
                if (source == m_source) {
                    m_copyAllowed = allowed;
                    ++m_version;
                    Q_EMIT changed();
                }
            });
        });
    }
    ++m_version;
    Q_EMIT changed();
}

PdfText::Letters PdfText::readPage(Source &source, int number)
{
    Letters letters;
    if (source.cancelled || !source.document || !source.document->okToCopy()) {
        return letters;
    }
    const auto page = source.document->page(number);
    if (!page) {
        return letters;
    }
    const QSizeF size = page->pageSizeF();
    if (size.isEmpty()) {
        return letters;
    }
    const auto scaled = [&size](const QRectF &r) {
        return QRectF(r.x() / size.width(), r.y() / size.height(), r.width() / size.width(), r.height() / size.height());
    };
    const auto aborted = [](const QVariant &closure) {
        return reinterpret_cast<Source *>(closure.value<quintptr>())->cancelled.load();
    };
    const auto words = page->textList(Poppler::Page::Rotate0, aborted, QVariant::fromValue(reinterpret_cast<quintptr>(&source)));
    int line = 0;
    QPointF direction(1, 0);
    for (const auto &word : words) {
        const QString text = word->text();
        if (text.size() > 1) {
            const QPointF step = word->charBoundingBox(text.size() - 1).center() - word->charBoundingBox(0).center();
            if (std::abs(step.y()) > std::abs(step.x())) {
                direction = QPointF(0, step.y() > 0 ? 1 : -1);
            } else if (!step.isNull()) {
                direction = QPointF(step.x() > 0 ? 1 : -1, 0);
            }
        }
        for (int i = 0; i < text.size(); ++i) {
            QRectF box = word->charBoundingBox(i);
            if (box.isEmpty()) {
                box = word->boundingBox();
            }
            letters.append({text.mid(i, 1), scaled(box), line, direction});
        }
        const Poppler::TextBox *next = word->nextWord();
        if (!next) {
            letters.append({QStringLiteral("\n"), QRectF(), line++});
        } else if (word->hasSpaceAfter()) {
            const QRectF a = word->boundingBox();
            const QRectF b = next->boundingBox();
            const bool horizontal = direction.y() == 0 && direction.x() > 0;
            letters.append({QStringLiteral(" "), !horizontal ? QRectF() : scaled(QRectF(a.right(), a.top(), qMax(0.1, b.left() - a.right()), a.height())), line, direction});
        }
    }
    return letters;
}

void PdfText::requestPage(int page)
{
    if (!m_source || m_pages.contains(page)) {
        return;
    }
    m_pages.insert(page, {});
    m_pool.start([this, source = m_source, page] {
        const Letters letters = readPage(*source, page);
        QMetaObject::invokeMethod(this, [this, source, page, letters] {
            if (source == m_source) {
                m_pages.insert(page, letters);
            }
        });
    });
}

int PdfText::letterAt(int page, qreal x, qreal y) const
{
    const auto it = m_pages.constFind(page);
    if (it == m_pages.constEnd()) {
        return -1;
    }
    for (int i = 0; i < it->size(); ++i) {
        const QRectF &box = it->at(i).box;
        // A little margin: hitting a letter to the pixel would be awkward.
        if (!box.isNull() && box.adjusted(-0.003, -box.height() * 0.15, 0.003, box.height() * 0.15).contains(x, y)) {
            return i;
        }
    }
    return -1;
}

bool PdfText::textAt(int page, qreal x, qreal y) const
{
    return letterAt(page, x, y) >= 0;
}

bool PdfText::selectionAt(int page, qreal x, qreal y) const
{
    const int index = letterAt(page, x, y);
    const Position position{page, index};
    return index >= 0 && position >= std::min(m_anchor, m_focus) && position < std::max(m_anchor, m_focus);
}

// Gap between two letters closest to the point: the line matters most.
PdfText::Position PdfText::nearest(int page, qreal x, qreal y) const
{
    const Letters letters = m_pages.value(page);
    qreal best = INFINITY;
    int index = 0;
    for (int i = 0; i < letters.size(); ++i) {
        const QRectF &box = letters.at(i).box;
        if (box.isNull()) {
            continue;
        }
        const qreal dx = std::max({box.left() - x, x - box.right(), 0.0});
        const qreal dy = std::max({box.top() - y, y - box.bottom(), 0.0});
        const QPointF &direction = letters.at(i).direction;
        const qreal distance = direction.y() == 0 ? dx + dy * 8 : dy + dx * 8;
        if (distance < best) {
            best = distance;
            index = QPointF::dotProduct(QPointF(x, y) - box.center(), direction) > 0 ? i + 1 : i;
        }
    }
    return {page, index};
}

void PdfText::select(const Position &anchor, const Position &focus)
{
    if (anchor != m_anchor || focus != m_focus) {
        m_anchor = anchor;
        m_focus = focus;
        ++m_version;
        Q_EMIT changed();
    }
}

void PdfText::selectFrom(int page, qreal x, qreal y)
{
    const Position position = nearest(page, x, y);
    select(position, position);
}

void PdfText::selectTo(int page, qreal x, qreal y)
{
    if (!m_pages.value(page).isEmpty()) {
        select(m_anchor, nearest(page, x, y));
    }
}

void PdfText::selectWord(int page, qreal x, qreal y)
{
    const int index = letterAt(page, x, y);
    if (index < 0) {
        return;
    }
    const Letters letters = m_pages.value(page);
    const auto separator = [&letters](int i) {
        return letters.at(i).text.at(0).isSpace();
    };
    int from = index;
    int to = index;
    while (from > 0 && !separator(from - 1)) {
        --from;
    }
    while (to < letters.size() && !separator(to)) {
        ++to;
    }
    select({page, from}, {page, to});
}

void PdfText::clearSelection()
{
    select({}, {});
}

QVariantList PdfText::selectionRects(int page) const
{
    const auto [first, last] = std::minmax(m_anchor, m_focus);
    QVariantList rects;
    if (first == last || page < first.page || page > last.page) {
        return rects;
    }
    const Letters letters = m_pages.value(page);
    const int from = page == first.page ? first.index : 0;
    const int to = page == last.page ? qMin(last.index, int(letters.size())) : int(letters.size());
    QRectF current;
    int line = -1;
    for (int i = from; i < to; ++i) {
        const Letter &letter = letters.at(i);
        if (letter.box.isNull()) {
            continue;
        }
        if (letter.line != line) {
            if (!current.isNull()) {
                rects.append(current);
            }
            current = QRectF();
            line = letter.line;
        }
        current = current.isNull() ? letter.box : current.united(letter.box);
    }
    if (!current.isNull()) {
        rects.append(current);
    }
    return rects;
}

QString PdfText::selectedText() const
{
    const auto [first, last] = std::minmax(m_anchor, m_focus);
    QString text;
    for (int page = first.page; page <= last.page; ++page) {
        const Letters letters = m_pages.value(page);
        const int from = page == first.page ? first.index : 0;
        const int to = page == last.page ? qMin(last.index, int(letters.size())) : int(letters.size());
        for (int i = from; i < to; ++i) {
            text += letters.at(i).text;
        }
    }
    // Typographic ligatures (ﬁ, ﬂ…) become normal letters again, otherwise the pasted text cannot be searched.
    for (qsizetype i = text.size() - 1; i >= 0; --i) {
        if (text.at(i) >= QChar(0xFB00) && text.at(i) <= QChar(0xFB06)) {
            text.replace(i, 1, QString(text.at(i)).normalized(QString::NormalizationForm_KC));
        }
    }
    return text;
}

void PdfText::copy() const
{
    if (m_copyAllowed && hasSelection()) {
        QGuiApplication::clipboard()->setText(selectedText());
    }
}
