// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "officeconverter.h"
#include "filekey.h"

#include <KZip>

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>
#include <QXmlStreamReader>

#include <csignal>
#include <unistd.h>

namespace
{
constexpr qint64 maxCache = 150 * 1024 * 1024;

// Settings of the disposable profile: no macros, active content or external links.
constexpr char settings[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="MacroSecurityLevel" oor:op="fuse"><value>3</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="DisableMacrosExecution" oor:op="fuse"><value>true</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="DisableActiveContent" oor:op="fuse"><value>true</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="BlockUntrustedRefererLinks" oor:op="fuse"><value>true</value></prop></item>
</oor:items>
)";

// $1 original, $2 copy, then the command. unshare removes the network, if the system allows it.
constexpr char script[] = R"(cp -- "$1" "$2" || exit 1
shift 2
if unshare --map-current-user --net true 2>/dev/null; then exec unshare --map-current-user --net "$@"; fi
exec "$@")";
}

OfficeConverter::OfficeConverter(QObject *parent)
    : QObject(parent)
{
    m_delay.setSingleShot(true);
    m_delay.setInterval(200);
    connect(&m_delay, &QTimer::timeout, this, &OfficeConverter::start);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(60000);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        done(false);
    });
}

OfficeConverter::~OfficeConverter()
{
    cancel();
}

static QString programFor(OfficeConverter::Kind kind)
{
    return QStandardPaths::findExecutable(kind == OfficeConverter::Kind::Book ? QStringLiteral("mutool") : QStringLiteral("soffice"));
}

OfficeConverter::Kind OfficeConverter::kind(const QMimeType &mime)
{
    const QString name = mime.name();
    if (name == QLatin1String("application/epub+zip") || name == QLatin1String("application/x-mobipocket-ebook") || name == QLatin1String("application/x-fictionbook+xml")) {
        return Kind::Book;
    }
    const bool sheet = name.startsWith(QLatin1String("application/vnd.oasis.opendocument.spreadsheet"))
        || name.startsWith(QLatin1String("application/vnd.openxmlformats-officedocument.spreadsheetml"))
        || name.startsWith(QLatin1String("application/vnd.ms-excel"));
    return sheet ? Kind::Sheet : Kind::Document;
}

OfficeConverter::Book OfficeConverter::bookInfo(const QString &path)
{
    Book book;
    KZip zip(path);
    if (!zip.open(QIODevice::ReadOnly)) {
        return book; // MOBI and FB2 are not zip files
    }
    const auto read = [&](const QString &name) {
        const KArchiveFile *file = zip.directory()->file(name);
        return file && file->size() < 4 * 1024 * 1024 ? file->data() : QByteArray();
    };
    // "Obfuscated" fonts are common and harmless; any other encryption is a protection.
    QXmlStreamReader encryption(read(QStringLiteral("META-INF/encryption.xml")));
    while (!encryption.atEnd() && !encryption.hasError()) {
        if (encryption.readNext() == QXmlStreamReader::StartElement && encryption.name() == QLatin1String("EncryptionMethod")) {
            const auto algorithm = encryption.attributes().value(QLatin1String("Algorithm"));
            if (algorithm != QLatin1String("http://www.idpf.org/2008/embedding") && algorithm != QLatin1String("http://ns.adobe.com/pdf/enc#RC")) {
                book.locked = true;
                break;
            }
        }
    }
    QString package;
    QXmlStreamReader container(read(QStringLiteral("META-INF/container.xml")));
    while (package.isEmpty() && !container.atEnd() && !container.hasError()) {
        if (container.readNext() == QXmlStreamReader::StartElement && container.name() == QLatin1String("rootfile")) {
            package = container.attributes().value(QLatin1String("full-path")).toString();
        }
    }
    QXmlStreamReader xml(read(package));
    while (!package.isEmpty() && !xml.atEnd() && !xml.hasError()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::EndElement && xml.name() == QLatin1String("metadata")) {
            break;
        }
        if (token == QXmlStreamReader::StartElement) {
            if (book.title.isEmpty() && xml.name() == QLatin1String("title")) {
                book.title = xml.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
            } else if (book.author.isEmpty() && xml.name() == QLatin1String("creator")) {
                book.author = xml.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
            }
        }
    }
    return book;
}

bool OfficeConverter::handles(const QMimeType &mime)
{
    const QString name = mime.name();
    return kind(mime) != Kind::Document || name.startsWith(QLatin1String("application/vnd.oasis.opendocument.text"))
        || name.startsWith(QLatin1String("application/vnd.openxmlformats-officedocument.wordprocessingml"))
        || name.startsWith(QLatin1String("application/vnd.ms-word")) || name == QLatin1String("application/msword")
        || name == QLatin1String("application/msword-template") || name == QLatin1String("application/rtf") || name == QLatin1String("text/rtf");
}

bool OfficeConverter::prepareFolder()
{
    if (m_folder && m_folder->isValid() && QFileInfo::exists(m_folder->path())) {
        return true;
    }
    m_results.clear();
    QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath();
    }
    m_folder = std::make_unique<QTemporaryDir>(base + QStringLiteral("/peekspace-XXXXXX"));
    if (!m_folder->isValid() || !QDir(m_folder->path()).mkpath(QStringLiteral("profile/user"))) {
        return false;
    }
    QFile file(m_folder->filePath(QStringLiteral("profile/user/registrymodifications.xcu")));
    return file.open(QIODevice::WriteOnly) && file.write(settings) > 0;
}

OfficeConverter::State OfficeConverter::request(const QString &path, Kind kind, QString *pdf)
{
    if (!prepareFolder()) {
        return State::Failed;
    }
    const QString key = QString::fromLatin1(QCryptographicHash::hash(fileKey(path).toUtf8(), QCryptographicHash::Sha1).toHex());
    const QString result = m_folder->filePath(key + QStringLiteral(".pdf"));
    if (const auto it = m_results.constFind(key); it != m_results.constEnd()) {
        if (!it.value()) {
            return State::Failed;
        }
        if (QFileInfo::exists(result)) {
            *pdf = result;
            return State::Ready;
        }
    }
    if (key == m_key) {
        return State::Running;
    }
    cancel();
    if (programFor(kind).isEmpty()) {
        return State::Unavailable;
    }
    m_path = path;
    m_key = key;
    m_kind = kind;
    m_delay.start();
    return State::Running;
}

void OfficeConverter::start()
{
    const QDir work(m_folder->path());
    QDir(work.filePath(QStringLiteral("work"))).removeRecursively();
    if (!work.mkpath(QStringLiteral("work"))) {
        done(false);
        return;
    }
    // Limited space: this is memory. The oldest PDFs are removed.
    qint64 total = 0;
    const auto old = work.entryInfoList({QStringLiteral("*.pdf")}, QDir::Files, QDir::Time);
    for (const QFileInfo &file : old) {
        total += file.size();
        if (total > maxCache) {
            QFile::remove(file.filePath());
        }
    }

    const QString copy = work.filePath(QStringLiteral("work/documento.") + QFileInfo(m_path).suffix());
    m_process = std::make_unique<QProcess>();
    // A process group of its own: soffice starts others and they must all be closed together.
    m_process->setChildProcessModifier([] {
        ::setsid();
    });
    m_process->setStandardOutputFile(QProcess::nullDevice());
    m_process->setStandardErrorFile(QProcess::nullDevice());
    connect(m_process.get(), &QProcess::finished, this, [this] {
        done(true);
    });
    connect(m_process.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            done(false);
        }
    }, Qt::QueuedConnection);
    QStringList arguments{QStringLiteral("-c"), QString::fromLatin1(script), QStringLiteral("sh"), m_path, copy, programFor(m_kind)};
    if (m_kind == Kind::Book) {
        // Pages the size of a book (A5, in points).
        for (const char *option : {"convert", "-F", "pdf", "-W", "420", "-H", "595", "-S", "11", "-o"}) {
            arguments << QLatin1String(option);
        }
        arguments << work.filePath(QStringLiteral("work/documento.pdf")) << copy;
    } else {
        // Each spreadsheet sheet on a single page, instead of split into A4.
        const QString filter = m_kind == Kind::Sheet ? QStringLiteral(R"(pdf:calc_pdf_Export:{"SinglePageSheets":{"type":"boolean","value":"true"}})") : QStringLiteral("pdf:writer_pdf_Export");
        arguments << QStringLiteral("-env:UserInstallation=") + QUrl::fromLocalFile(work.filePath(QStringLiteral("profile"))).toString(QUrl::FullyEncoded)
                  << QStringLiteral("--headless") << QStringLiteral("--norestore") << QStringLiteral("--nolockcheck") << QStringLiteral("--convert-to") << filter
                  << QStringLiteral("--outdir") << work.filePath(QStringLiteral("work")) << copy;
    }
    m_process->start(QStringLiteral("/bin/sh"), arguments);
    m_timeout.start();
}

void OfficeConverter::done(bool success)
{
    const QString path = m_path;
    const QString key = m_key;
    const QString result = m_folder->filePath(QStringLiteral("work/documento.pdf"));
    success = success && QFileInfo(result).size() > 0 && QFile::rename(result, m_folder->filePath(key + QStringLiteral(".pdf")));
    cancel();
    m_results.insert(key, success);
    Q_EMIT finished(path);
}

void OfficeConverter::cancel()
{
    m_delay.stop();
    m_timeout.stop();
    if (m_process) {
        m_process->disconnect(this);
        if (const qint64 pid = m_process->processId(); pid > 0) {
            ::kill(-pid_t(pid), SIGKILL);
        }
        m_process->waitForFinished(1000);
        m_process.reset();
    }
    if (m_folder && !m_key.isEmpty()) {
        QDir(m_folder->filePath(QStringLiteral("work"))).removeRecursively(); // the copy of the document
    }
    m_path.clear();
    m_key.clear();
}
