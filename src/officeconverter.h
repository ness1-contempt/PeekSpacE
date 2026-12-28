// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Documents and spreadsheets (with LibreOffice) and books (with mutool) become a temporary PDF,
// in a separate process, on a copy of the file, without macros and without network.
#pragma once

#include <QHash>
#include <QMimeType>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>

class OfficeConverter : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Ready,
        Running,
        Failed,
        Unavailable, // program not installed
    };
    enum class Kind {
        Document,
        Sheet,
        Book,
    };

    explicit OfficeConverter(QObject *parent = nullptr);
    ~OfficeConverter() override;

    static bool handles(const QMimeType &mime);
    static Kind kind(const QMimeType &mime);
    static bool isSheet(const QMimeType &mime) { return kind(mime) == Kind::Sheet; }
    static bool isBook(const QMimeType &mime) { return kind(mime) == Kind::Book; }

    struct Book {
        QString title;
        QString author;
        bool locked = false; // DRM
    };
    static Book bookInfo(const QString &path);

    // If the PDF is ready, writes its path to pdf, otherwise starts the conversion.
    State request(const QString &path, Kind kind, QString *pdf);
    void cancel();

Q_SIGNALS:
    void finished(const QString &path);

private:
    void start();
    void done(bool success);
    bool prepareFolder();

    std::unique_ptr<QTemporaryDir> m_folder; // in memory (XDG_RUNTIME_DIR), gone on closing
    std::unique_ptr<QProcess> m_process;
    QTimer m_delay; // moving quickly through files does not start a conversion for each one
    QTimer m_timeout;
    QHash<QString, bool> m_results; // key -> succeeded
    QString m_path;
    QString m_key;
    Kind m_kind = Kind::Document;
};
