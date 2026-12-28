// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// PeekSpacE: file preview with the space bar for Dolphin.
// Dolphin loads dolphin/vcs plugins when the first folder is opened: version control
// is not used here, it is only the way into the process.
#include "archiveextractor.h"
#include "archivepreview.h"
#include "comicbook.h"
#include "fontpreview.h"
#include "mediapreview.h"
#include "meshpreview.h"
#include "officeconverter.h"
#include "pdftext.h"

#include <Dolphin/KVersionControlPlugin>
#include <KApplicationTrader>
#include <KFileItem>
#include <KIO/DirectorySizeJob>
#include <KIO/JobUiDelegateFactory>
#include <KIO/OpenUrlJob>
#include <kio_version.h>
#include <KLocalizedQmlContext>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/SyntaxHighlighter>
#include <KSyntaxHighlighting/Theme>

#include <QApplication>
#include <QDateTime>
#include <QClipboard>
#include <QFile>
#include <QIcon>
#include <QImageReader>
#include <QKeyEvent>
#include <QLocale>
#include <QMutex>
#include <QPainter>
#include <QPdfDocument>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickView>
#include <QScreen>
#include <QStringDecoder>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <cerrno>
#include <dlfcn.h>
#include <memory>
#include <unistd.h>

namespace
{
// DolphinView has no public headers: the symbol is looked up at runtime, so if it
// ever disappeared the plugin would switch itself off without crashing Dolphin.
using SelectedItemsFn = KFileItemList (*)(const void *);

SelectedItemsFn selectedItemsFn()
{
    static const auto fn = reinterpret_cast<SelectedItemsFn>(dlsym(RTLD_DEFAULT, "_ZNK11DolphinView13selectedItemsEv"));
    return fn;
}

// Beyond this size only the beginning is shown: the preview must stay instant.
constexpr qint64 maxTextBytes = 128 * 1024;
constexpr qsizetype maxLineLength = 5000;
// Normal permissions for temporary copies handed over to other programs.
constexpr auto handedOver = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther;
constexpr qsizetype maxLongLineText = 32 * 1024;

struct TextContent {
    bool valid = false;
    bool truncated = false;
    bool highlight = false;
    QString text;
};

TextContent readText(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray data = file.read(maxTextBytes);
    const auto bom = QStringConverter::encodingForData(data);
    if (!bom && data.contains('\0')) {
        return {}; // binary
    }
    QStringDecoder decoder(bom.value_or(QStringConverter::Utf8));
    QString text = decoder.decode(data);
    if (!bom && decoder.hasError()) {
        text = QString::fromLatin1(data); // old non-UTF-8 files
    }
    // A huge line (minified JS or JSON) is extremely slow to lay out and highlight.
    bool longLines = false;
    qsizetype start = 0;
    while (start < text.size()) {
        qsizetype end = text.indexOf(QLatin1Char('\n'), start);
        if (end < 0) {
            end = text.size();
        }
        if (end - start > maxLineLength) {
            longLines = true;
            break;
        }
        start = end + 1;
    }
    const bool cut = longLines && text.size() > maxLongLineText;
    if (cut) {
        text.truncate(maxLongLineText);
    }
    return {true, cut || file.size() > data.size(), !longLines, text};
}

// image://icon/<name>: system theme icons for QML.
// With <name>@<color> they become a single color, readable on any theme.
class IconProvider : public QQuickImageProvider
{
public:
    IconProvider()
        : QQuickImageProvider(QQuickImageProvider::Pixmap)
    {
    }
    QPixmap requestPixmap(const QString &id, QSize *size, const QSize &requested) override
    {
        const QString name = id.section(QLatin1Char('@'), 0, 0);
        const QColor color(id.section(QLatin1Char('@'), 1));
        QPixmap pixmap = QIcon::fromTheme(name, QIcon::fromTheme(QStringLiteral("unknown"))).pixmap(requested.isValid() ? requested : QSize(64, 64));
        if (color.isValid() && !pixmap.isNull()) {
            QPainter painter(&pixmap);
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(pixmap.rect(), color);
        }
        if (size) {
            *size = pixmap.size();
        }
        return pixmap;
    }
};

// image://cover/<version>: cover of the track being played.
class CoverProvider : public QQuickImageProvider
{
public:
    explicit CoverProvider(const MediaPreview *media)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_media(media)
    {
    }
    QImage requestImage(const QString &, QSize *size, const QSize &) override
    {
        const QImage image = m_media->cover();
        if (size) {
            *size = image.size();
        }
        return image;
    }

private:
    const MediaPreview *m_media;
};

// image://font/<version>/<width>/<pixel ratio>
class FontProvider : public QQuickImageProvider
{
public:
    explicit FontProvider(FontPreview *font)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_font(font)
    {
    }
    QImage requestImage(const QString &id, QSize *size, const QSize &) override
    {
        const QImage image = m_font->render(id.section(QLatin1Char('/'), 1, 1).toInt(), id.section(QLatin1Char('/'), 2, 2).toDouble(), QGuiApplication::palette());
        if (size) {
            *size = image.size();
        }
        return image;
    }

private:
    FontPreview *m_font;
};

using PdfPtr = std::shared_ptr<QPdfDocument>;

// A page drawn outside the interface thread. The shared_ptr keeps the document
// alive as long as needed, even if another file is shown in the meantime.
constexpr int pdfTileHeight = 2048; // as in Preview.qml

class PdfPageResponse : public QQuickImageResponse
{
public:
    PdfPageResponse(const PdfPtr &document, int page, int tile, const QSize &requested, QThreadPool *pool)
        : m_cancelled(std::make_shared<std::atomic_bool>(false))
    {
        pool->start([this, document, page, tile, requested, cancelled = m_cancelled] {
            if (document && !*cancelled) {
                const QSizeF points = document->pagePointSize(page);
                if (points.width() > 0 && points.height() > 0) {
                    const int width = qBound(1, requested.width() > 0 ? requested.width() : 800, 4096);
                    const int height = qBound(1, qRound(width * points.height() / points.width()), 8192);
                    QPdfDocumentRenderOptions options;
                    options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
                    if (tile >= 0) {
                        // Very tall page (a spreadsheet): only one strip of it is drawn.
                        const int full = qMax(1, qRound(width * points.height() / points.width()));
                        const QRect strip(0, tile * pdfTileHeight, width, qMin(pdfTileHeight, full - tile * pdfTileHeight));
                        if (strip.height() > 0) {
                            options.setScaledSize(QSize(width, full));
                            options.setScaledClipRect(strip);
                            m_image = document->render(page, strip.size(), options);
                        }
                    } else {
                        m_image = document->render(page, QSize(width, height), options);
                    }
                }
            }
            Q_EMIT finished();
        });
    }
    QQuickTextureFactory *textureFactory() const override { return QQuickTextureFactory::textureFactoryForImage(m_image); }
    void cancel() override { *m_cancelled = true; }

private:
    QImage m_image;
    std::shared_ptr<std::atomic_bool> m_cancelled;
};

// image://pdf/<version>/<page>/<strip>, strip -1 = whole page
class PdfProvider : public QQuickAsyncImageProvider
{
public:
    PdfProvider() { m_pool.setMaxThreadCount(1); } // PDFium draws one page at a time anyway
    ~PdfProvider() override { m_pool.waitForDone(); }

    void setDocument(const PdfPtr &document, int version)
    {
        QMutexLocker lock(&m_mutex);
        m_document = document;
        m_version = version;
    }
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requested) override
    {
        QMutexLocker lock(&m_mutex);
        const bool current = id.section(QLatin1Char('/'), 0, 0).toInt() == m_version;
        return new PdfPageResponse(current ? m_document : PdfPtr(), id.section(QLatin1Char('/'), 1, 1).toInt(), id.section(QLatin1Char('/'), 2, 2).toInt(), requested, &m_pool);
    }

private:
    QMutex m_mutex;
    PdfPtr m_document;
    int m_version = 0;
    QThreadPool m_pool;
};

QWidget *ancestor(QWidget *w, const char *className)
{
    while (w && !w->inherits(className)) {
        w = w->parentWidget();
    }
    return w;
}
}

class PeekSpace : public QObject
{
    Q_OBJECT
public:
    // The view scrolls with the wheel but not by dragging with the mouse.
    Q_INVOKABLE void wheelOnly(QQuickItem *view)
    {
        if (view->metaObject()->indexOfProperty("acceptedButtons") >= 0) { // since Qt 6.9
            view->setProperty("acceptedButtons", QVariant::fromValue(Qt::MouseButtons(Qt::NoButton)));
        } else {
            view->setAcceptedMouseButtons(Qt::NoButton);
            view->setFiltersChildMouseEvents(false);
        }
    }

    // Height / width of a page, requested only for the visible ones.
    Q_INVOKABLE qreal pageRatio(int page) const
    {
        const QSizeF size = m_pdf ? m_pdf->pagePointSize(page) : QSizeF();
        return size.width() > 0 && size.height() > 0 ? size.height() / size.width() : 1.414;
    }

    Q_INVOKABLE void copyImage()
    {
        QImageReader reader(m_comicShown ? m_comic.pageFile() : m_item.localPath());
        reader.setAutoTransform(true);
        const QImage image = reader.read();
        if (!image.isNull()) {
            QGuiApplication::clipboard()->setImage(image);
        }
    }

    Q_INVOKABLE void turnPage(int direction) { m_comic.turn(direction); }

    Q_INVOKABLE void openFile()
    {
        if (!m_inner.isEmpty()) {
            // Read-only: changes to a temporary copy would be silently lost.
            m_extractor.keep(m_inner.last());
            QFile::setPermissions(m_inner.last(), QFileDevice::ReadOwner);
        }
        // OpenUrlJob does not run scripts or programs, it only opens them.
        auto *job = new KIO::OpenUrlJob(m_item.mostLocalUrl());
        job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, m_view ? m_view->window() : nullptr));
        job->start();
        m_window->hide();
    }

    // Double click on an archive row.
    Q_INVOKABLE void openEntry(int row) { extractEntry(row, false); }
    // The row is being dragged: the drag starts when the file is ready.
    Q_INVOKABLE bool dragEntry(int row) { return extractEntry(row, true); }
    Q_INVOKABLE bool isEntry(int row) const
    {
        const ArchivePreview::Item entry = m_archive.item(row);
        return entry.file || !entry.folder.isEmpty();
    }
    Q_INVOKABLE void cancelEntry()
    {
        m_extractor.cancel();
        m_busyTimer.stop();
        notice({});
    }
    // The inner file being shown is dragged elsewhere: it must not be deleted on closing.
    Q_INVOKABLE void keepInner()
    {
        if (!m_inner.isEmpty()) {
            m_extractor.keep(m_inner.last());
            QFile::setPermissions(m_inner.last(), handedOver);
        }
    }
    // From the inner file back to the list.
    Q_INVOKABLE void goBack()
    {
        cancelEntry();
        if (!m_inner.isEmpty()) {
            m_inner.removeLast();
            refresh();
        }
    }

    static void ensure()
    {
        static QPointer<PeekSpace> instance;
        if (!instance) {
            instance = new PeekSpace(qApp);
        }
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // ShortcutOverride comes first: by accepting it, space does not trigger Dolphin's selection mode.
        const bool shortcut = event->type() == QEvent::ShortcutOverride;
        if (!shortcut && event->type() != QEvent::KeyPress) {
            return false;
        }
        auto *key = static_cast<QKeyEvent *>(event);
        if (m_window && watched == m_window) {
            return !shortcut && previewKey(key);
        }
        if (key->key() != Qt::Key_Space || key->modifiers() != Qt::NoModifier || !watched->isWidgetType()) {
            return false;
        }
        // Only the file view: renaming, searching and the location bar use other widgets.
        auto *container = static_cast<QWidget *>(watched);
        if (!container->inherits("KItemListContainer")) {
            return false;
        }
        QWidget *view = ancestor(container, "DolphinView");
        if (!view || !selectedItemsFn()) {
            return false;
        }
        if (shortcut) {
            event->accept();
            return true;
        }
        if (m_window && m_window->isVisible() && view == m_view) {
            if (!key->isAutoRepeat()) {
                m_window->hide();
            }
            return true;
        }
        if (selectedItemsFn()(view).isEmpty()) {
            return false;
        }
        if (!key->isAutoRepeat()) {
            m_container = container;
            if (m_view != view) {
                if (m_view) {
                    disconnect(m_view, nullptr, this, nullptr);
                }
                m_view = view;
                // Connected by name: DolphinView has no public headers.
                connect(view, SIGNAL(selectionChanged(KFileItemList)), this, SLOT(followSelection()));
                // Tab or window closed: the preview no longer has a file to follow.
                connect(view, &QObject::destroyed, this, [this] {
                    if (m_window) {
                        m_window->hide();
                    }
                });
            }
            open();
        }
        return true;
    }

private Q_SLOTS:
    // Selection changed in Dolphin (mouse or keyboard) while the preview is open.
    void followSelection()
    {
        if (!m_window || !m_window->isVisible() || !m_view) {
            return;
        }
        const KFileItemList items = selectedItemsFn()(m_view);
        if (items.isEmpty()) {
            // Click on empty space or folder change: the preview must not stay in the way.
            m_window->hide();
        } else if (items.first().url() != m_outer) {
            // Same file: do not reload, scrolling and text selection would be lost.
            refresh();
        }
    }

private:
    explicit PeekSpace(QObject *parent)
        : QObject(parent)
    {
        qApp->installEventFilter(this);
        const auto ready = [this](const QString &path) {
            if (m_window && m_window->isVisible() && m_view && m_item.localPath() == path) {
                refresh();
            }
        };
        connect(&m_office, &OfficeConverter::finished, this, ready);
        connect(&m_mesh, &MeshPreview::finished, this, ready);
        connect(&m_archive, &ArchivePreview::finished, this, ready);
        connect(&m_comic, &ComicBook::finished, this, ready);
        connect(&m_comic, &ComicBook::pageReady, this, [this] {
            if (m_comicShown) {
                // The window stays as it is: resizing it at every page would be annoying.
                QMetaObject::invokeMethod(m_window->rootObject(), "resetZoom");
                set("imageSource", QUrl::fromLocalFile(m_comic.pageFile()));
                set("comicPage", m_comic.page());
            }
        });
        connect(&m_comic, &ComicBook::pageFailed, this, [this](int page) {
            if (m_comicShown) {
                notice(i18n("Page %1 cannot be read", page + 1));
            }
        });
        connect(&m_media, &MediaPreview::ready, this, &PeekSpace::mediaReady);
        connect(&m_media, &MediaPreview::finished, this, [this] {
            // Not while the slider is being dragged: the window would vanish under the mouse.
            const auto *slider = m_window->rootObject()->findChild<QQuickItem *>(QStringLiteral("seekSlider"));
            if (!slider || !slider->property("pressed").toBool()) {
                if (!m_inner.isEmpty()) {
                    goBack();
                    return;
                }
                m_window->hide();
            }
        });
        connect(&m_media, &MediaPreview::failed, this, [this] {
            refresh(true);
            showWindow();
        });
        m_busyTimer.setSingleShot(true);
        m_busyTimer.setInterval(150); // for small files the notice would flash
        connect(&m_busyTimer, &QTimer::timeout, this, [this] {
            notice(m_pendingDrag ? i18n("Keep holding: preparing %1…", m_pendingName) : i18n("Extracting %1…", m_pendingName), true);
        });
        connect(&m_extractor, &ArchiveExtractor::finished, this, &PeekSpace::entryReady);
        connect(&m_sizeTimer, &QTimer::timeout, this, [this] {
            showFolderSize(false);
        });
    }

    void notice(const QString &text, bool sticky = false)
    {
        QMetaObject::invokeMethod(m_window->rootObject(), "showNotice", Q_ARG(QVariant, text), Q_ARG(QVariant, sticky));
    }

    bool extractEntry(int row, bool drag)
    {
        cancelEntry();
        const ArchivePreview::Item entry = m_archive.item(row);
        if (!entry.file && (!drag || entry.folder.isEmpty())) {
            return false;
        }
        if (!entry.problem.isEmpty()) {
            notice(entry.problem);
            return false;
        }
        m_extractor.clean(m_inner.isEmpty() ? QStringList{m_archive.path()} : m_inner + QStringList{m_archive.path()});
        m_pendingRow = row;
        m_pendingDrag = drag;
        m_pendingName = entry.name;
        m_busyTimer.start();
        m_extractor.extract(m_archive.path(), entry.ordinal, entry.name, entry.time, entry.folder);
        return true;
    }

    void entryReady(const QString &file, const QString &error, const QString &warning)
    {
        m_busyTimer.stop();
        if (!m_window || !m_window->isVisible()) {
            return;
        }
        notice(error.isEmpty() ? warning : error);
        if (!error.isEmpty()) {
            return;
        }
        if (m_pendingDrag) {
            m_extractor.keep(file);
            if (QFileInfo(file).isFile()) {
                QFile::setPermissions(file, handedOver);
            }
            QMetaObject::invokeMethod(m_window->rootObject(), "startEntryDrag", Q_ARG(QVariant, QString::fromUtf8(QUrl::fromLocalFile(file).toEncoded())));
            return;
        }
        m_archive.setCurrentRow(m_pendingRow);
        if (!m_inner.isEmpty() && m_inner.last() != m_archive.path()) {
            m_inner.removeLast(); // from an inner file to its neighbor
        }
        m_inner << file;
        refresh();
    }

    bool previewKey(QKeyEvent *key)
    {
        // With the context menu open the keys belong to it: Esc only closes the menu.
        if (m_window->rootObject() && m_window->rootObject()->property("menuOpen").toBool()) {
            if (key->key() == Qt::Key_Escape) {
                QMetaObject::invokeMethod(m_window->rootObject(), "closeMenu");
                return true;
            }
            return false;
        }
        if (key->modifiers() & Qt::ControlModifier) {
            int direction = 0;
            switch (key->key()) {
            case Qt::Key_Plus:
            case Qt::Key_Equal:
                direction = 1;
                break;
            case Qt::Key_Minus:
                direction = -1;
                break;
            case Qt::Key_0:
                break;
            case Qt::Key_Left:
            case Qt::Key_Right:
                m_media.seek(m_media.position() + (key->key() == Qt::Key_Right ? 5000 : -5000));
                return true;
            case Qt::Key_C:
                if (m_pdf) {
                    m_pdfText.copy();
                    return true;
                }
                return false;
            default:
                return false;
            }
            QMetaObject::invokeMethod(m_window->rootObject(), "zoomKey", Q_ARG(QVariant, direction));
            return true;
        }
        switch (key->key()) {
        case Qt::Key_Space:
        case Qt::Key_Escape:
            if (!key->isAutoRepeat()) {
                m_window->hide();
            }
            return true;
        case Qt::Key_Left:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Down:
            if (!m_inner.isEmpty() && !m_archiveShown) {
                // Inside an archive the arrows move among its files.
                const int next = m_archive.neighbour(key->key() == Qt::Key_Right || key->key() == Qt::Key_Down ? 1 : -1);
                if (next >= 0) {
                    extractEntry(next, false);
                }
                return true;
            }
            if (m_container && m_view) {
                // Dolphin handles the arrow, so the selection really moves.
                QKeyEvent forwarded(QEvent::KeyPress, key->key(), Qt::NoModifier);
                QCoreApplication::sendEvent(m_container, &forwarded);
                followSelection(); // at the end of the list the file stays the same: do not reload it
            }
            return true;
        case Qt::Key_Backspace:
            if (!m_inner.isEmpty()) {
                goBack();
            }
            return true;
        case Qt::Key_P:
            if (m_media.active() && !key->isAutoRepeat()) {
                m_media.toggle();
            }
            return true;
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            // The arrows change file, so text is scrolled by pages (or with the wheel).
            QMetaObject::invokeMethod(m_window->rootObject(), "scrollPage", Q_ARG(QVariant, key->key() == Qt::Key_PageDown ? 1 : -1));
            return true;
        default:
            return false;
        }
    }

    // Value visible in Preview.qml.
    template<typename T>
    void set(const char *name, const T &value)
    {
        m_window->rootContext()->setContextProperty(QLatin1String(name), value);
    }

    void setContent(const QString &name, const QString &info, const QUrl &image, const QString &message)
    {
        set("fileName", name);
        set("fileInfo", info);
        set("imageSource", image);
        set("message", message);
        set("fileUrl", m_item.isNull() ? QString() : QString::fromUtf8(m_item.mostLocalUrl().toEncoded()));
        set("fileIcon", m_item.isNull() ? QString() : m_item.iconName());
    }

    // id: fixed name of the row, because the label is translated.
    static QVariantMap row(const char *id, const QString &label, const QString &value)
    {
        return {{QStringLiteral("id"), QLatin1String(id)}, {QStringLiteral("label"), label}, {QStringLiteral("value"), value}};
    }

    static QString sizeText(KIO::filesize_t bytes)
    {
        const QLocale locale;
        const QString exact = i18np("1 byte", "%1 bytes", qulonglong(bytes));
        return bytes < 1024 ? exact : locale.formattedDataSize(qint64(bytes)) + QStringLiteral(" (") + exact + QLatin1Char(')');
    }

    // The highest permission of the current user. For local files the system answers:
    // it takes groups, ACLs and read-only mounts into account.
    static QString accessText(const KFileItem &item)
    {
        bool read = item.isReadable();
        bool write = item.isWritable();
        if (const QString path = item.localPath(); !path.isEmpty()) {
            const QByteArray name = QFile::encodeName(path);
            if (::access(name.constData(), F_OK) != 0 && errno == ENOENT) {
                return {}; // broken link
            }
            // Folders also need the search permission (x).
            const int enter = item.isDir() ? X_OK : 0;
            read = ::access(name.constData(), R_OK | enter) == 0;
            write = ::access(name.constData(), W_OK | enter) == 0;
        }
        const bool execute = item.isRegularFile() && !item.localPath().isEmpty() && ::access(QFile::encodeName(item.localPath()).constData(), X_OK) == 0;
        if (write) {
            if (read) {
                return execute ? i18nc("permission", "Read, Write and Execute") : i18nc("permission", "Read and Write");
            }
            return execute ? i18nc("permission", "Write only and Execute") : i18nc("permission", "Write only");
        }
        if (read) {
            return execute ? i18nc("permission", "Read and Execute") : i18nc("permission", "Read");
        }
        return execute ? i18nc("permission", "Execute only") : i18nc("permission", "None");
    }

    // On a disk of this computer, not on the network.
    static bool isLocal(const KFileItem &item)
    {
#if KIO_VERSION >= QT_VERSION_CHECK(6, 32, 0)
        return item.isLocalFile() && !item.isOnRemoteStorage();
#else
        return item.isLocalFile() && !item.isSlow();
#endif
    }

    // The information of the General tab in Properties.
    static QVariantList fileDetails(const KFileItem &item, const QMimeType &mime)
    {
        QVariantList rows;
        rows << row("type", i18nc("file property", "Type"), item.mimeComment());
        if (item.isLink()) {
            rows << row("link", i18nc("file property", "Link to"), item.linkDest());
        }
        if (item.isDir()) {
            const QString waiting = isLocal(item) ? i18n("calculating…") : i18n("not calculated (remote folder)");
            rows << row("contents", i18nc("file property", "Contents"), waiting) << row("size", i18nc("file property", "Size"), waiting);
        } else {
            rows << row("size", i18nc("file property", "Size"), sizeText(item.size()));
            if (const auto service = KApplicationTrader::preferredService(mime.name()); service && !mime.inherits(QStringLiteral("application/x-executable"))) {
                rows << row("program", i18nc("file property", "Opens with"), service->name());
            }
        }
        const QUrl folder = item.url().adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash);
        rows << row("location", i18nc("file property", "Location"), folder.isLocalFile() ? folder.toLocalFile() : folder.toDisplayString());
        const auto addTime = [&](const char *id, const QString &label, KFileItem::FileTimes which) {
            const QDateTime time = item.time(which);
            if (time.isValid() && time.toSecsSinceEpoch() > 0) {
                rows << row(id, label, QLocale().toString(time.toLocalTime(), i18nc("date and time, in the format of QDateTime::toString", "d MMMM yyyy, HH:mm")));
            }
        };
        addTime("created", i18nc("file property", "Created"), KFileItem::CreationTime);
        addTime("modified", i18nc("file property", "Modified"), KFileItem::ModificationTime);
        addTime("accessed", i18nc("file property", "Last accessed"), KFileItem::AccessTime);
        if (!item.user().isEmpty()) {
            rows << row("owner", i18nc("file property", "Owner"), item.group().isEmpty() ? item.user() : i18nc("owner of a file", "%1 (group %2)", item.user(), item.group()));
        }
        if (const QString access = accessText(item); !access.isEmpty()) {
            rows << row("permissions", i18nc("file property", "Permissions"), access);
        }
        return rows;
    }

    void startFolderSize(const KFileItem &item)
    {
        if (!isLocal(item)) {
            return;
        }
        m_sizeJob = KIO::directorySize(item.url());
        connect(m_sizeJob, &KJob::result, this, [this](KJob *job) {
            if (job == m_sizeJob) {
                m_sizeTimer.stop();
                showFolderSize(true);
            }
        });
        // In large folders the count can be seen growing.
        m_sizeTimer.start(400);
    }

    void stopFolderSize()
    {
        m_sizeTimer.stop();
        if (m_sizeJob) {
            m_sizeJob->kill(KJob::Quietly);
            m_sizeJob = nullptr;
        }
    }

    void showFolderSize(bool finished)
    {
        if (!m_sizeJob) {
            return;
        }
        const auto files = m_sizeJob->totalFiles();
        const auto folders = m_sizeJob->totalSubdirs();
        const QString more = finished ? QString() : QStringLiteral(" …");
        for (QVariant &entry : m_rows) {
            const QVariantMap map = entry.toMap();
            const QString id = map.value(QStringLiteral("id")).toString();
            const QString label = map.value(QStringLiteral("label")).toString();
            if (id == QLatin1String("contents")) {
                const QString text = files + folders == 0 && finished
                    ? i18n("empty folder")
                    : i18nc("files, subfolders", "%1, %2", i18np("1 file", "%1 files", files), i18np("1 subfolder", "%1 subfolders", folders));
                entry = row("contents", label, text + more);
            } else if (id == QLatin1String("size")) {
                entry = row("size", label, sizeText(m_sizeJob->totalSize()) + more);
            }
        }
        set("infoRows", m_rows);
    }

    void setPdf(const PdfPtr &document, const QString &path = {})
    {
        set("pdfPages", 0); // first release the pages of the previous file
        m_pdf = document;
        m_pdfProvider->setDocument(document, ++m_pdfVersion);
        m_pdfText.open(document ? path : QString());
        set("pdfVersion", m_pdfVersion);
        set("pdfPages", document ? document->pageCount() : 0);
    }

    void setText(const QString &text, const KSyntaxHighlighting::Definition &definition)
    {
        auto *edit = m_window->rootObject() ? m_window->rootObject()->findChild<QQuickItem *>(QStringLiteral("textView")) : nullptr;
        if (!edit) {
            return;
        }
        if (!m_highlighter) {
            auto *document = edit->property("textDocument").value<QQuickTextDocument *>();
            m_highlighter = new KSyntaxHighlighting::SyntaxHighlighter(document->textDocument());
        }
        edit->setProperty("text", QString()); // avoids highlighting the previous file again
        m_highlighter->setTheme(m_repository.themeForPalette(QGuiApplication::palette()));
        m_highlighter->setDefinition(definition);
        edit->setProperty("text", text);
        QMetaObject::invokeMethod(m_window->rootObject(), "scrollToTop");
        QMetaObject::invokeMethod(m_window->rootObject(), "closeMenu");
    }

    void open()
    {
        if (m_broken) {
            return;
        }
        if (!m_window) {
            m_window = new QQuickView;
            // It must be destroyed before the models it shows, and while the application is still alive.
            connect(qApp, &QCoreApplication::aboutToQuit, m_window, [this] {
                qApp->removeEventFilter(this);
                m_window->hide(); // hiding it still uses its content
                delete m_window;
            });
            m_window->setFlags(Qt::Dialog | Qt::FramelessWindowHint);
            m_window->setColor(Qt::transparent);
            m_window->setMinimumSize(QSize(360, 284));
            m_window->setResizeMode(QQuickView::SizeRootObjectToView);
            m_window->engine()->addImageProvider(QStringLiteral("icon"), new IconProvider);
            m_pdfProvider = new PdfProvider; // owned by the QML engine
            m_window->engine()->addImageProvider(QStringLiteral("pdf"), m_pdfProvider);
            // When closed it must not keep the file open: that would prevent unmounting a USB stick.
            connect(m_window, &QWindow::visibleChanged, this, [this](bool visible) {
                if (!visible) {
                    m_window->rootObject()->setProperty("userSized", false);
                    QMetaObject::invokeMethod(m_window->rootObject(), "resetZoom");
                    setPdf({});
                    stopFolderSize();
                    m_media.open({});
                    setFont(false);
                    m_font.load({});
                    m_office.cancel();
                    m_mesh.request({});
                    m_archive.request({});
                    m_comicShown = false;
                    m_comic.request({});
                    m_archiveShown = false;
                    set("archiveShown", false);
                    cancelEntry();
                    m_inner.clear();
                    m_outer.clear();
                    m_extractor.clean();
                }
            });
            auto *texts = new KLocalizedQmlContext(m_window->engine());
            texts->setTranslationDomain(QStringLiteral(TRANSLATION_DOMAIN));
            m_window->rootContext()->setContextObject(texts);
            set("peek", this);
            set("pdfText", &m_pdfText);
            m_window->engine()->addImageProvider(QStringLiteral("font"), new FontProvider(&m_font));
            set("fontVersion", 0);
            m_window->engine()->addImageProvider(QStringLiteral("cover"), new CoverProvider(&m_media));
            set("media", &m_media);
            set("mesh", &m_mesh);
            set("archive", &m_archive);
            set("archiveShown", false);
            set("innerFile", false);
            set("comicPages", 0);
            set("comicPage", 0);
            set("sheets", false);
            setPdf({});
            set("infoRows", QVariantList());
            set("vectorSize", QSize());
            setContent({}, {}, {}, {});
            m_window->setSource(QUrl(QStringLiteral("qrc:/peekspace/Preview.qml")));
            const auto errors = m_window->errors();
            for (const QQmlError &e : errors) {
                qWarning().noquote() << "PeekSpacE:" << e.toString();
            }
            if (!m_window->rootObject()) {
                // For example after a Qt update: no preview, but Dolphin keeps running.
                m_broken = true;
                delete m_window;
                m_window = nullptr;
                return;
            }
        }
        refresh();
        m_pendingShow = true;
        if (m_media.active() && !m_window->isVisible()) {
            // Wait for the video size, so the window does not change size right after opening.
            QTimer::singleShot(600, this, &PeekSpace::showWindow);
        } else {
            showWindow();
        }
    }

    void showWindow()
    {
        if (!m_pendingShow || !m_view) {
            return;
        }
        m_pendingShow = false;
        m_window->setTransientParent(m_view->window()->windowHandle());
        m_window->show();
        m_window->requestActivate();
    }

    void mediaReady()
    {
        const QSize video = m_media.videoSize();
        if (!video.isEmpty()) {
            set("fileInfo", m_window->rootContext()->contextProperty(QStringLiteral("fileInfo")).toString()
                                                            + QStringLiteral(" · %1 × %2").arg(video.width()).arg(video.height()));
            if (!m_window->rootObject()->property("userSized").toBool()) {
                const QSize available = (m_view ? m_view->screen()->availableSize() : video) * 0.8 - QSize(0, mediaBarHeight);
                QSize content = video;
                if (content.width() > available.width() || content.height() > available.height()) {
                    content.scale(available, Qt::KeepAspectRatio);
                }
                resizeToContent(content + QSize(0, mediaBarHeight));
            }
        }
        showWindow();
    }

    void setFont(bool visible)
    {
        set("fontVersion", visible ? ++m_fontVersion : 0);
    }

    void resizeToContent(const QSize &content)
    {
        // 44 px of header, as in Preview.qml
        m_window->resize(content.expandedTo(QSize(360, 240)) + QSize(0, 44));
    }

    void refresh(bool mediaFailed = false)
    {
        if (!m_view) {
            return;
        }
        const KFileItemList items = selectedItemsFn()(m_view);
        if (items.isEmpty()) {
            return;
        }
        if (items.first().url() != m_outer) {
            m_outer = items.first().url();
            m_inner.clear();
            m_extractor.cancel();
            m_busyTimer.stop();
        }
        const bool inner = !m_inner.isEmpty();
        const KFileItem item = inner ? KFileItem(QUrl::fromLocalFile(m_inner.last())) : items.first();
        m_item = item;
        stopFolderSize();
        const QString path = item.localPath();
        const QMimeType mime = item.determineMimeType();
        // Regular files only: reading a pipe would block Dolphin.
        const bool readable = !path.isEmpty() && item.isRegularFile();
        const bool empty = readable && item.size() == 0;

        PdfPtr pdf;
        QString pdfError;
        QString pdfPath = path;
        const bool isOffice = readable && !empty && OfficeConverter::handles(mime);
        auto office = OfficeConverter::State::Failed;
        OfficeConverter::Book book;
        const bool isBook = isOffice && OfficeConverter::isBook(mime);
        if (isBook) {
            book = OfficeConverter::bookInfo(path);
        }
        if (book.locked) {
            m_office.cancel(); // converting it would give meaningless pages
        } else if (isOffice) {
            office = m_office.request(path, OfficeConverter::kind(mime), &pdfPath);
        } else {
            m_office.cancel();
        }
        if (isOffice ? office == OfficeConverter::State::Ready : readable && !empty && mime.inherits(QStringLiteral("application/pdf"))) {
            pdf = PdfPtr(new QPdfDocument, [](QPdfDocument *d) { d->deleteLater(); });
            const auto error = pdf->load(pdfPath);
            if (error != QPdfDocument::Error::None || pdf->pageCount() < 1) {
                const bool locked = error == QPdfDocument::Error::IncorrectPassword || error == QPdfDocument::Error::UnsupportedSecurityScheme;
                pdfError = locked ? i18n("Password-protected PDF") : i18n("Damaged or unreadable PDF");
                pdf.reset();
            }
        }
        const bool isMesh = readable && !empty && MeshLoader::handles(path);
        const auto meshState = m_mesh.request(isMesh ? path : QString());
        const bool mesh = isMesh && meshState == MeshPreview::State::Ready;
        const bool isComic = readable && !empty && ComicBook::handles(mime);
        const auto comicState = m_comic.request(isComic ? path : QString());
        const bool comic = isComic && comicState == ComicBook::State::Ready;
        m_comicShown = comic;
        // A comic without images is still an archive to list.
        const bool isArchive = readable && !empty && !isMesh && (isComic ? comicState == ComicBook::State::NoPages : ArchiveReader::handles(mime));
        // While an inner file is shown the list stays ready, as it was.
        const auto archiveState = isArchive || !inner ? m_archive.request(isArchive ? path : QString()) : ArchivePreview::State::Failed;
        const bool archive = isArchive && archiveState == ArchivePreview::State::Ready;
        m_archiveShown = archive;
        TextContent text;
        if (readable && !empty && !isOffice && !isArchive && !isMesh && !isComic && mime.inherits(QStringLiteral("text/plain")) && !mime.name().startsWith(QLatin1String("image/"))) {
            text = readText(path);
        }
        const bool isMedia = readable && !empty && !text.valid && !isMesh
            && (mime.name().startsWith(QLatin1String("video/")) || mime.name().startsWith(QLatin1String("audio/")) || mime.inherits(QStringLiteral("application/ogg")));
        const bool media = isMedia && !mediaFailed;
        const bool isFont = readable && !empty && (mime.name().startsWith(QLatin1String("font/")) || mime.name().startsWith(QLatin1String("application/x-font")));
        const bool font = m_font.load(isFont ? path : QString());
        QSize size;
        bool vector = false;
        if (readable && !empty && !text.valid && !pdf && pdfError.isEmpty() && !isMedia && !isFont && !isOffice && !isMesh && !isArchive && (!isComic || comic)) {
            QImageReader reader(comic ? m_comic.pageFile() : path);
            if (reader.canRead()) {
                size = reader.size();
                vector = reader.format().startsWith("svg");
                if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
                    size.transpose();
                }
            }
            if (comic && size.isEmpty()) {
                size = QSize(1200, 1800); // damaged first page: the others can still be browsed
            }
        }
        const bool image = size.isValid();
        set("vectorSize", vector && !size.isEmpty() ? size : QSize());
        // The system does not know all 3D formats: FBX comes out as "Unknown".
        QString info = mesh ? i18nc("%1 is the file format", "%1 3D model", QFileInfo(path).suffix().toUpper()) : item.mimeComment();
        if (archive || comic) {
            info.clear(); // the icon shows the type, the summary needs the space
        }
        if (inner) {
            info.prepend(i18nc("%1 is an archive", "in %1", m_outer.fileName()) + (info.isEmpty() ? QString() : QStringLiteral(" · ")));
        }
        if (item.isFile()) {
            info += (info.isEmpty() ? QString() : QStringLiteral(" · ")) + QLocale().formattedDataSize(item.size());
        }
        if (!book.title.isEmpty()) {
            info = book.author.isEmpty() ? book.title : book.title + QStringLiteral(" · ") + book.author;
        }
        if (image && !comic) {
            info += QStringLiteral(" · %1 × %2").arg(size.width()).arg(size.height());
        }

        if (font) {
            info += QStringLiteral(" · ") + m_font.summary();
        }
        if (mesh) {
            info += QStringLiteral(" · ") + m_mesh.summary();
        }
        if (text.truncated) {
            info += QStringLiteral(" · ") + i18n("beginning only");
        }

        const QSize available = m_view->screen()->availableSize() * 0.8;
        QSize content = image ? size : text.valid ? QSize(820, 640) : QSize(520, 320);
        if (pdf) {
            const QSizeF page = pdf->pagePointSize(0);
            const qreal ratio = page.width() > 0 && page.height() > 0 ? page.height() / page.width() : 1.414;
            int width = qMin(ratio < 1 ? 1100 : 820, available.width());
            if (isBook) {
                width = qMin(620, available.width());
            } else if (isOffice && OfficeConverter::isSheet(mime)) {
                // A three-column sheet must not be blown up. LibreOffice shrinks very long ones
                // to fit the PDF limits: compensate by eye.
                const qreal natural = page.width() * 96 / 72 * (page.height() > 12000 ? 2 : 1);
                width = qMin(qBound(480, qRound(natural * 1.4), 1100), available.width());
            }
            // 12 px of margin around the pages, as in Preview.qml
            content = QSize(width, qMin(qRound((width - 24) * ratio) + 24, available.height()));
        } else if (text.valid) {
            content = content.boundedTo(available);
        } else if (content.width() > available.width() || content.height() > available.height()) {
            content.scale(available, Qt::KeepAspectRatio);
        }

        if (font) {
            const QImage sheet = m_font.render(760 - 2, m_window->devicePixelRatio(), QGuiApplication::palette());
            content = QSize(760, qMin(qRound(sheet.height() / m_window->devicePixelRatio()) + 14, available.height()));
        }
        if (archive) {
            // If it is still reading, more rows will come: full size.
            const int rows = m_archive.reading() ? 20 : m_archive.rowCount();
            content = QSize(720, qBound(260, rows * 28 + 14, 560)).boundedTo(available);
        }
        if (mesh) {
            content = QSize(760, 600).boundedTo(available);
        }
        QString message;
        if (empty) {
            message = i18n("Empty file");
        } else if (isComic && !comic && !isArchive) {
            message = comicState == ComicBook::State::Running ? i18n("Opening the comic…") : m_comic.error();
        } else if (book.locked) {
            message = i18n("DRM-protected book: it can only be read with its own program");
        } else if (isBook && !pdf && office != OfficeConverter::State::Running) {
            message = office == OfficeConverter::State::Unavailable ? i18n("Previewing books requires mupdf-tools")
                                                                    : i18n("Preview failed: the book may be damaged or protected");
        } else if (isOffice && !pdf) {
            message = office == OfficeConverter::State::Running ? i18n("Preparing the preview…")
                : office == OfficeConverter::State::Unavailable ? i18n("This preview requires LibreOffice")
                                                                : i18n("Preview failed: the document may be damaged or password-protected");
        } else if (isArchive && !archive) {
            message = archiveState == ArchivePreview::State::Running ? i18n("Reading the archive…") : m_archive.error();
        } else if (isMesh && !mesh) {
            message = meshState == MeshPreview::State::Running ? i18n("Loading the model…") : m_mesh.error();
        } else if (!pdfError.isEmpty()) {
            message = pdfError;
        } else if (isMedia && mediaFailed) {
            message = i18n("This format cannot be played");
        } else if (isFont && !font) {
            message = i18n("Damaged or unreadable font");
        }
        QMetaObject::invokeMethod(m_window->rootObject(), "resetZoom");
        set("sheets", isOffice && OfficeConverter::isSheet(mime));
        setPdf(pdf, pdfPath);
        const bool details = !image && !text.valid && !pdf && !media && !font && !mesh && !archive;
        m_rows.clear();
        if (details) {
            m_rows = fileDetails(item, mime);
            if (inner) {
                // Location, owner and permissions of the temporary copy are of no interest.
                m_rows.removeIf([](const QVariant &r) {
                    static const QStringList own{QStringLiteral("location"), QStringLiteral("created"), QStringLiteral("accessed"), QStringLiteral("owner"), QStringLiteral("permissions")};
                    return own.contains(r.toMap().value(QStringLiteral("id")).toString());
                });
                m_rows << row("inside", i18nc("file property", "Inside"), m_outer.fileName());
            }
        }
        set("infoRows", m_rows);
        set("innerFile", inner);
        set("archiveShown", archive);
        set("comicPages", comic ? m_comic.count() : 0);
        set("comicPage", m_comic.page());
        setContent(item.text(), info, image ? QUrl::fromLocalFile(comic ? m_comic.pageFile() : path) : QUrl(), message);
        setText(text.text, text.highlight ? m_repository.definitionForFileName(path) : KSyntaxHighlighting::Definition());
        // Each file starts from its own size, even if the previous one had been resized.
        m_window->rootObject()->setProperty("userSized", false);
        if (details) {
            QVariant height;
            QMetaObject::invokeMethod(m_window->rootObject(), "measureInfo", Q_RETURN_ARG(QVariant, height));
            content = QSize(560, qMin(height.toInt(), available.height()));
        }
        if (media && mime.name().startsWith(QLatin1String("video/"))) {
            // The right size comes with mediaReady(); until then keep the current one.
            if (!m_window->isVisible()) {
                resizeToContent(QSize(854, 480 + mediaBarHeight));
            }
        } else {
            resizeToContent(media ? QSize(460, 380) : content);
        }
        setFont(font);
        m_media.open(media ? path : QString());
        if (details && item.isDir()) {
            startFolderSize(item);
        }
    }

    QPointer<QWidget> m_container;
    QPointer<QWidget> m_view;
    KFileItem m_item;
    QVariantList m_rows;
    QPointer<KIO::DirectorySizeJob> m_sizeJob;
    QTimer m_sizeTimer;
    static constexpr int mediaBarHeight = 48; // as in Media.qml
    MediaPreview m_media;
    bool m_broken = false; // the QML did not load
    FontPreview m_font;
    OfficeConverter m_office;
    MeshPreview m_mesh;
    ArchivePreview m_archive;
    ArchiveExtractor m_extractor;
    ComicBook m_comic;
    bool m_comicShown = false;
    QTimer m_busyTimer;
    QUrl m_outer; // the file selected in Dolphin
    QStringList m_inner; // temporary copies opened from there: more than one with an archive inside another
    QString m_pendingName;
    int m_pendingRow = -1;
    bool m_pendingDrag = false;
    bool m_archiveShown = false;
    int m_fontVersion = 0;
    bool m_pendingShow = false;
    PdfText m_pdfText;
    PdfPtr m_pdf;
    PdfProvider *m_pdfProvider = nullptr;
    int m_pdfVersion = 0;
    QPointer<QQuickView> m_window;
    QPointer<KSyntaxHighlighting::SyntaxHighlighter> m_highlighter;
    KSyntaxHighlighting::Repository m_repository;
};

class PeekSpacePlugin : public KVersionControlPlugin
{
    Q_OBJECT
public:
    PeekSpacePlugin(QObject *parent, const QVariantList &)
        : KVersionControlPlugin(parent)
    {
        PeekSpace::ensure();
    }

    // A name that never exists: no folder appears to be under version control.
    QString fileName() const override { return QStringLiteral(".peekspace-unused"); }
    bool beginRetrieval(const QString &) override { return false; }
    void endRetrieval() override {}
    ItemVersion itemVersion(const KFileItem &) const override { return UnversionedVersion; }
    QList<QAction *> versionControlActions(const KFileItemList &) const override { return {}; }
    QList<QAction *> outOfVersionControlActions(const KFileItemList &) const override { return {}; }
};

K_PLUGIN_CLASS_WITH_JSON(PeekSpacePlugin, "peekspaceplugin.json")

#include "peekspaceplugin.moc"
