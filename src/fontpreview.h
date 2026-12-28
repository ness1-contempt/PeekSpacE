// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Specimen of a font, drawn directly from the file: nothing gets installed
// and a font with the same name already in the system cannot take its place.
#pragma once

#include <QImage>
#include <QPalette>
#include <QRawFont>

class FontPreview
{
public:
    bool load(const QString &path); // empty path = close
    bool isValid() const { return m_font.isValid(); }
    QString summary() const; // style and number of glyphs

    // Image as wide as width (in logical pixels) and as tall as needed.
    QImage render(int width, qreal ratio, const QPalette &palette);

private:
    QRawFont m_font;
    QImage m_image;
    int m_width = 0;
    qreal m_ratio = 0;
    QRgb m_color = 0;
};
