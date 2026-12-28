// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fontpreview.h"

#include <KLocalizedString>

#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QLocale>
#include <QPainter>
#include <QTextLayout>
#include <QtEndian>

#include <cmath>

namespace
{
constexpr int margin = 24;

QRawFont sized(const QRawFont &font, qreal pixels)
{
    QRawFont copy = font;
    copy.setPixelSize(pixels);
    return copy;
}

bool supports(const QRawFont &font, const QString &text)
{
    for (const QChar c : text) {
        if (!c.isSpace() && !font.supportsCharacter(c)) {
            return false;
        }
    }
    return true;
}

// Writes with word wrap; returns the height used. Without a painter it only measures.
qreal drawText(QPainter *painter, const QRawFont &font, const QString &text, const QPointF &position, qreal width)
{
    QTextLayout layout(text);
    layout.setRawFont(font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    qreal height = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(width);
        line.setPosition(QPointF(0, height));
        height += line.height();
    }
    layout.endLayout();
    if (painter) {
        layout.draw(painter, position);
    }
    return height;
}

// For symbol fonts or other alphabets: the first characters they contain.
QStringList firstCharacters(const QRawFont &font, int count)
{
    QStringList list;
    const auto scan = [&](char32_t from, char32_t to) {
        for (char32_t c = from; c <= to && list.size() < count; ++c) {
            if (c >= 0xD800 && c <= 0xDFFF) {
                continue;
            }
            if (QChar::isPrint(c) || QChar::category(c) == QChar::Other_PrivateUse) {
                if (!QChar::isSpace(c) && !QChar::isMark(c) && font.supportsCharacter(c)) {
                    list << QString::fromUcs4(&c, 1);
                }
            }
        }
    };
    scan(0x21, 0x1FFFF);
    scan(0xF0000, 0xF2FFF);
    return list;
}
}

bool FontPreview::load(const QString &path)
{
    m_image = {};
    m_width = 0;
    m_font = path.isEmpty() ? QRawFont() : QRawFont(path, 24, QFont::PreferNoHinting);
    return m_font.isValid();
}

QString FontPreview::summary() const
{
    QString text = m_font.styleName();
    const QByteArray maxp = m_font.fontTable("maxp");
    if (maxp.size() >= 6) {
        const int glyphs = qFromBigEndian<quint16>(maxp.constData() + 4);
        text += (text.isEmpty() ? QString() : QStringLiteral(" · ")) + i18np("1 glyph", "%1 glyphs", glyphs);
    }
    return text;
}

QImage FontPreview::render(int width, qreal ratio, const QPalette &palette)
{
    if (!isValid() || width < 2 * margin + 50) {
        return {};
    }
    const QColor color = palette.color(QPalette::Text);
    if (!m_image.isNull() && width == m_width && ratio == m_ratio && color.rgb() == m_color) {
        return m_image;
    }

    QFont labelFont = QGuiApplication::font();
    const QFontMetrics labelMetrics(labelFont);
    QColor faint = color;
    faint.setAlphaF(0.55f);
    const qreal inner = width - 2 * margin;
    const bool latin = supports(m_font, QStringLiteral("AZaz"));
    const QStringList symbols = latin ? QStringList() : firstCharacters(m_font, 160);

    // Measure first (null painter), then draw.
    const auto compose = [&](QPainter *painter) {
        qreal y = margin;
        const auto label = [&](const QString &text, qreal x, qreal baseline) {
            if (painter) {
                painter->setFont(labelFont);
                painter->setPen(faint);
                painter->drawText(QPointF(x, baseline), text);
                painter->setPen(color);
            }
        };
        const auto separator = [&] {
            y += 14;
            if (painter) {
                painter->fillRect(QRectF(margin, y, inner, 1), QColor(color.red(), color.green(), color.blue(), 50));
            }
            y += 15;
        };

        // Name: in the font itself if it has the letters, otherwise in the system font.
        const QString name = m_font.familyName();
        if (latin && supports(m_font, name)) {
            y += drawText(painter, sized(m_font, 40), name, QPointF(margin, y), inner);
        } else {
            QFont title = labelFont;
            title.setPixelSize(28);
            const QFontMetrics metrics(title);
            if (painter) {
                painter->setFont(title);
                painter->setPen(color);
                painter->drawText(QPointF(margin, y + metrics.ascent()), metrics.elidedText(name, Qt::ElideRight, int(inner)));
            }
            y += metrics.height();
        }
        // Repeated in normal characters: in symbol fonts the name above is unreadable.
        label(name + QStringLiteral(" · ") + summary(), margin, y + 6 + labelMetrics.ascent());
        y += 6 + labelMetrics.height();
        separator();

        if (!latin) {
            constexpr int cell = 52;
            const int columns = qMax(1, int(inner / cell));
            const QRawFont font = sized(m_font, 30);
            for (int i = 0; i < symbols.size(); ++i) {
                const QPointF corner(margin + (i % columns) * cell, y + (i / columns) * cell);
                if (painter) {
                    QTextLayout layout(symbols.at(i));
                    layout.setRawFont(font);
                    layout.beginLayout();
                    QTextLine line = layout.createLine();
                    line.setLineWidth(1000);
                    layout.endLayout();
                    painter->save();
                    painter->setClipRect(QRectF(corner, QSizeF(cell, cell)));
                    layout.draw(painter, corner + QPointF((cell - line.naturalTextWidth()) / 2, (cell - line.height()) / 2));
                    painter->restore();
                }
            }
            y += std::ceil(symbols.size() / qreal(columns)) * cell;
            return y + margin;
        }

        const QRawFont sample = sized(m_font, 26);
        for (const QString &text : {QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ"),
                                    QStringLiteral("abcdefghijklmnopqrstuvwxyz"),
                                    QStringLiteral("0123456789"),
                                    QStringLiteral("àèéìòù äöüñçßøå"),
                                    QStringLiteral(".,;:!? ()[]{} @#&%€ \"'«» +-=/*")}) {
            // Only the characters the font really has.
            QString available;
            for (const QChar c : text) {
                if (c.isSpace() || m_font.supportsCharacter(c)) {
                    available += c;
                }
            }
            if (!available.trimmed().isEmpty()) {
                y += drawText(painter, sample, available, QPointF(margin, y), inner) + 4;
            }
        }
        separator();

        QString phrase = i18nc("sample text for fonts", "The quick brown fox jumps over the lazy dog");
        if (!supports(m_font, phrase)) {
            phrase = QStringLiteral("The quick brown fox jumps over the lazy dog");
        }
        const qreal gutter = labelMetrics.horizontalAdvance(QStringLiteral("60")) + 14;
        for (const int size : {12, 18, 24, 36, 48, 60}) {
            const QRawFont font = sized(m_font, size);
            label(QString::number(size), margin, y + font.ascent());
            y += drawText(painter, font, phrase, QPointF(margin + gutter, y), inner - gutter) + 8;
        }
        return y + margin;
    };

    const int height = qBound(1, int(std::ceil(compose(nullptr))), 6000);
    QImage image(QSize(qRound(width * ratio), qRound(height * ratio)), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    painter.setPen(color);
    compose(&painter);
    painter.end();
    image.setDevicePixelRatio(1); // QML needs the real pixels

    m_image = image;
    m_width = width;
    m_ratio = ratio;
    m_color = color.rgb();
    return m_image;
}
