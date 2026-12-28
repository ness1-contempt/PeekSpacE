// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Fingerprint of a file: it changes if the file is modified.
#pragma once

#include <QDateTime>
#include <QFileInfo>
#include <QString>

inline QString fileKey(const QString &path)
{
    const QFileInfo info(path);
    return path + QLatin1Char('|') + QString::number(info.lastModified().toMSecsSinceEpoch()) + QLatin1Char('|') + QString::number(info.size());
}
