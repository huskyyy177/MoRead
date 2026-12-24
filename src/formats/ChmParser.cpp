#include "../core/BookLoader.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTextDocument>
#include <algorithm>
#include <cstring>
#include <memory>
#ifdef MOREAD_HAS_MSPACK
#include <mspack.h>
#endif

namespace mread {
#ifdef MOREAD_HAS_MSPACK
namespace {
// libmspack reads the selected file and sends the requested entry to RAM.
// No CHM path, script or ActiveX object is handed to the operating system.
struct MemoryChm final : mspack_system {
    QString input;
    QByteArray output;
    struct Handle final : mspack_file {
        std::unique_ptr<QIODevice> device;
    };
    static void messageHandler(mspack_file *, const char *, ...) {}
    explicit MemoryChm(const QString &path) : mspack_system{}, input(path)
    {
        open = [](mspack_system *base, const char *, int mode) -> mspack_file * {
            auto *self = static_cast<MemoryChm *>(base);
            auto handle = std::make_unique<Handle>();
            if (mode == MSPACK_SYS_OPEN_READ) {
                handle->device = std::make_unique<QFile>(self->input);
                if (!handle->device->open(QIODevice::ReadOnly)) return nullptr;
            } else if (mode == MSPACK_SYS_OPEN_WRITE) {
                self->output.clear();
                handle->device = std::make_unique<QBuffer>(&self->output);
                if (!handle->device->open(QIODevice::WriteOnly)) return nullptr;
            } else return nullptr;
            return handle.release();
        };
        close = [](mspack_file *h) { delete static_cast<Handle *>(h); };
        read = [](mspack_file *h, void *b, int n) {
            return n < 0 ? -1 : int(static_cast<Handle *>(h)->device->read(static_cast<char *>(b), n));
        };
        write = [](mspack_file *h, void *b, int n) {
            auto *d = static_cast<Handle *>(h)->device.get();
            if (n < 0 || d->pos() + n > 24 * 1024 * 1024) return -1;
            return int(d->write(static_cast<const char *>(b), n));
        };
        seek = [](mspack_file *h, off_t off, int whence) {
            auto *d = static_cast<Handle *>(h)->device.get();
            const auto origin = whence == MSPACK_SYS_SEEK_CUR ? d->pos() : whence == MSPACK_SYS_SEEK_END ? d->size() : 0;
            return origin + off < 0 || origin + off > d->size() || !d->seek(origin + off) ? -1 : 0;
        };
        tell = [](mspack_file *h) { return off_t(static_cast<Handle *>(h)->device->pos()); };
        message = &messageHandler;
        alloc = [](mspack_system *, size_t size) -> void * { return std::malloc(size); };
        free = [](void *p) { std::free(p); };
        copy = [](void *src, void *dst, size_t n) { std::memmove(dst, src, n); };
    }
};

QString attr(const QString &tag, const QString &name)
{
    const QRegularExpression field(QStringLiteral(R"_(\b%1\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))_").arg(name),
                                   QRegularExpression::CaseInsensitiveOption);
    const auto match = field.match(tag);
    if (!match.hasMatch()) return {};
    return decodeEntities(match.captured(match.lastCapturedIndex())).trimmed();
}
}
#endif

BookData parseChm(const QString &path)
{
#ifndef MOREAD_HAS_MSPACK
    Q_UNUSED(path);
    throw BookLoadError(QStringLiteral("此安装包缺少 CHM 读取组件"));
#else
    MemoryChm system(path);
    auto *reader = mspack_create_chm_decompressor(&system);
    if (!reader) throw BookLoadError(QStringLiteral("CHM 组件初始化失败"));
    const auto done = qScopeGuard([&] { mspack_destroy_chm_decompressor(reader); });
    auto *header = reader->open(reader, "input");
    if (!header) throw BookLoadError(QStringLiteral("无法打开 CHM 目录"));
    const auto close = qScopeGuard([&] { reader->close(reader, header); });
    QHash<QString, mschmd_file *> files;
    QStringList docs;
    QString toc;
    for (auto *f = header->files; f; f = f->next) {
        if (!f->filename || f->length <= 0 || f->length > 24 * 1024 * 1024) continue;
        const QString key = cleanZipPath(QString::fromUtf8(f->filename)).toCaseFolded();
        if (key.isEmpty() || key.startsWith(QLatin1Char('#')) || key.startsWith(QLatin1Char('$')) || files.contains(key)) continue;
        if (key.endsWith(QStringLiteral(".hhc")) && toc.isEmpty()) toc = key;
        if (formatFromExtension(QFileInfo(key).suffix()) == BookFormat::Html) docs.append(key);
        files.insert(key, f);
    }
    if (docs.isEmpty()) throw BookLoadError(QStringLiteral("此 CHM 没有可读的 HTML 章节"));
    std::sort(docs.begin(), docs.end(), [&](const QString &a, const QString &b) { return files.value(a)->offset < files.value(b)->offset; });
    qsizetype consumed = 0;
    auto read = [&](const QString &key) -> QByteArray {
        auto *f = files.value(key.toCaseFolded());
        if (!f) return {};
        if ((consumed += f->length) > 384 * 1024 * 1024)
            throw BookLoadError(QStringLiteral("CHM 资源内容过大"));
        system.output.clear();
        if (reader->extract(reader, f, "entry") != MSPACK_ERR_OK || system.output.size() != f->length) return {};
        return std::move(system.output);
    };
    QHash<QString, QString> titles;
    QHash<QString, int> levels;
    QStringList order;
    QSet<QString> seen;
    const auto add = [&](const QString &key) {
        if (!seen.contains(key)) { order.append(key); seen.insert(key); }
    };
    if (!toc.isEmpty()) {
        const auto text = decodeText(read(toc));
        const QRegularExpression chunks(QStringLiteral("</?ul\\b[^>]*>|<object\\b.*?</object\\s*>"),
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpression params(QStringLiteral("<param\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
        int level = -1;
        auto items = chunks.globalMatch(text);
        while (items.hasNext()) {
            const auto value = items.next().captured();
            if (value.startsWith(QStringLiteral("<ul"), Qt::CaseInsensitive)) { ++level; continue; }
            if (value.startsWith(QStringLiteral("</ul"), Qt::CaseInsensitive)) { --level; continue; }
            auto values = params.globalMatch(value);
            QString name, key;
            while (values.hasNext()) {
                const auto param = values.next().captured();
                const auto field = attr(param, QStringLiteral("name")).toLower();
                if (field == QStringLiteral("name")) name = attr(param, QStringLiteral("value"));
                if (field == QStringLiteral("local")) key = attr(param, QStringLiteral("value"));
            }
            key = joinZipPath({}, key).toCaseFolded();
            if (!files.contains(key)) key = joinZipPath(dirName(toc), key);
            if (!files.contains(key) || formatFromExtension(QFileInfo(key).suffix()) != BookFormat::Html) continue;
            titles.insert(key, name);
            levels.insert(key, qBound(0, level, 8));
            add(key);
        }
    }
    for (const auto &key : std::as_const(docs)) add(key);
    BookData book;
    book.format = BookFormat::Chm;
    book.title = QFileInfo(path).completeBaseName();
    book.sourcePath = path;
    ResourcePool pool(book);
    QHash<QString, QString> images, styles;
    HtmlConvertOptions options;
    options.styleResolver = [&](const QString &name) {
        const auto key = name.toCaseFolded();
        if (!styles.contains(key)) styles.insert(key, decodeText(read(key)));
        return styles.value(key);
    };
    options.imageResolver = [&](const QString &name) {
        const auto key = name.toCaseFolded();
        if (!images.contains(key)) images.insert(key, pool.addImage(read(key)));
        return images.value(key);
    };
    options.imageBytesSink = [&](const QByteArray &v) { return pool.addImage(v); };
    for (const auto &key : std::as_const(order)) {
        const auto body = decodeText(read(key));
        if (body.isEmpty()) continue;
        options.baseDir = dirName(key);
        auto parsed = convertXhtml(body, options);
        if (!parsed.ok) {
            QTextDocument doc;
            doc.setLayoutEnabled(false);
            doc.setHtml(body);
            parsed = convertXhtml(doc.toHtml(), options);
            if (parsed.html.isEmpty()) parsed.html = doc.toPlainText().toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        }
        const auto plain = htmlToPlainText(parsed.html);
        if (plain.trimmed().isEmpty() && !parsed.html.contains(QStringLiteral("<img"))) continue;
        Chapter chapter;
        chapter.id = key;
        chapter.title = titles.value(key);
        if (chapter.title.isEmpty()) chapter.title = parsed.firstHeading.isEmpty() ? parsed.title : parsed.firstHeading;
        if (chapter.title.isEmpty()) chapter.title = fileStem(key);
        chapter.html = parsed.html;
        chapter.blockCount = parsed.blockCount;
        chapter.anchorBlocks = parsed.anchors;
        chapter.footnotes = parsed.footnotes;
        chapter.rightToLeft = parsed.rightToLeft;
        chapter.vertical = parsed.vertical;
        chapter.verticalLtr = parsed.verticalLtr;
        book.toc.append(TocEntry{chapter.title, levels.value(key), int(book.chapters.size())});
        book.wordCount += estimateWordCount(plain);
        book.chapters.append(std::move(chapter));
    }
    if (book.chapters.isEmpty()) throw BookLoadError(QStringLiteral("CHM 无法提取可读的章节"));
    return book;
#endif
}
} // namespace mread
