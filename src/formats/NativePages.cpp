#include "core/UiText.h"
#include "../core/BookLoader.h"

#include <QBuffer>
#include <QCache>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QTemporaryFile>
#include <cstdio>
#include <QScopeGuard>
#include <QThread>
#include <memory>

#ifdef MOREAD_HAS_DJVU
#include <ddjvuapi.h>
#include <miniexp.h>
#endif
#ifdef MOREAD_HAS_MUPDF
#include "../core/MuHelpers.h"
#endif

namespace mread {
#ifdef MOREAD_HAS_DJVU
namespace {
class DjvuPages {
public:
    ddjvu_context_t *context = ddjvu_context_create("MoRead");
    ddjvu_document_t *document = nullptr;
    QCache<int, WordLayer> words{4};
    QString indexFile;
    QString failure;
    QMap<QString, QString> parts;
    qint64 totalBytes = 0;
    bool indirect = false;
    CompanionData fetch;

    QString allowedPart(const QString &name) const {
        if (name.isEmpty() || name.size() > 255 || name.startsWith(QLatin1Char('.'))
            || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':'))
            || name.contains(QChar::Null) || name != name.trimmed() || QDir::isAbsolutePath(name)) return {};
        const QDir directory = QFileInfo(indexFile).absoluteDir();
        QFileInfo info(directory.filePath(name));
        if (!info.exists() && fetch) {
            const auto bytes = fetch(QStringLiteral("djvu"), name);
            if (bytes.isEmpty()) return {};
            QFile component(info.absoluteFilePath());
            if (!component.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
                component.write(bytes) != bytes.size() || !component.flush()) return {};
            component.close();
            info.refresh();
        }
        if (!info.isFile() || info.isSymLink() || info.canonicalPath() != directory.canonicalPath()
            || info.size() < 12 || info.size() > (512LL << 20) || info == QFileInfo(indexFile)) return {};
        QFile part(info.absoluteFilePath());
        if (!part.open(QFile::ReadOnly)) return {};
        auto head = part.read(16);
        if (head.startsWith("AT&T")) head.remove(0, 4);
        if (!head.startsWith("FORM")) return {};
        const auto kind = head.mid(8, 4);
        if (kind != "DJVU" && kind != "DJVI" && kind != "THUM" && kind != "BM44" && kind != "PM44") return {};
        return info.absoluteFilePath();
    }

    bool components() {
        indirect = ddjvu_document_get_type(document) == DDJVU_DOCTYPE_INDIRECT;
        if (!indirect) return true;
        const int n = ddjvu_document_get_filenum(document);
        if (n <= 0 || n > 100000) return false;
        for (int i = 0; i < n; ++i) {
            ddjvu_fileinfo_t info{};
            if (ddjvu_document_get_fileinfo(document, i, &info) != DDJVU_JOB_OK) return false;
            const auto id = QString::fromUtf8(info.id ? info.id : "");
            const auto name = info.name && *info.name ? QString::fromUtf8(info.name) : id;
            const auto file = allowedPart(name);
            if (file.isEmpty()) {
                failure = uiTr("分离式 DjVu 组件缺失或不在同一目录 · ") + name.left(160);
                return false;
            }
            if ((totalBytes += QFileInfo(file).size()) > (2LL << 30)) {
                failure = uiTr("DjVu 组件合计超过 2 GB");
                return false;
            }
            parts.insert(name, file);
            if (!id.isEmpty()) parts.insert(id, file);
        }
        return true;
    }

    void feed(int stream, const QString &name) {
        auto fileName = indexFile;
        if (stream) {
            fileName = parts.value(name);
            if (fileName.isEmpty() && parts.isEmpty()) fileName = allowedPart(name);
            if (fileName.isEmpty() || allowedPart(QFileInfo(fileName).fileName()) != fileName) {
                failure = uiTr("DjVu 组件缺失或不受支持 · ") + name.left(150);
                ddjvu_stream_close(document, stream, true);
                return;
            }
        }
        QFile file(fileName);
        bool ok = file.open(QFile::ReadOnly);
        while (ok && !file.atEnd()) {
            const auto data = file.read(256 << 10);
            if (data.isEmpty()) { ok = false; break; }
            ddjvu_stream_write(document, stream, data.constData(), static_cast<unsigned long>(data.size()));
        }
        if (!ok) failure = uiTr("无法读取 DjVu 组件 · ") + QFileInfo(fileName).fileName();
        ddjvu_stream_close(document, stream, !ok);
    }
    void drain() {
        while (auto *m = ddjvu_message_peek(context)) {
            if (m->m_any.tag == DDJVU_NEWSTREAM) {
                const auto &s = m->m_newstream;
                feed(s.streamid, s.name ? QString::fromUtf8(s.name) : QString());
            }
            ddjvu_message_pop(context);
        }
    }
    bool bundle(const QString &target) {
        if (!indirect || QFileInfo::exists(target)) return false;
        QTemporaryFile output(QFileInfo(target).dir().filePath(QStringLiteral(".moread-djvu-XXXXXX")));
        if (!output.open()) return false;
        const auto staged = output.fileName();
        output.close();
#ifdef Q_OS_WIN
        FILE *out = _wfopen(reinterpret_cast<const wchar_t *>(staged.utf16()), L"w+b");
#else
        FILE *out = std::fopen(QFile::encodeName(staged).constData(), "w+b");
#endif
        if (!out) return false;
        auto close = qScopeGuard([&] { std::fclose(out); });
        auto *job = ddjvu_document_save(document, out, 0, nullptr);
        if (!job) return false;
        const auto release = qScopeGuard([&] { ddjvu_job_release(job); });
        QElapsedTimer timer;
        timer.start();
        bool cancel = false;
        while (!ddjvu_job_done(job)) {
            drain();
            if (!cancel && (!failure.isEmpty() || timer.elapsed() > 120000)) {
                ddjvu_job_stop(job);
                cancel = true;
            }
            QThread::msleep(2);
        }
        drain();
        if (cancel || ddjvu_job_error(job) || !failure.isEmpty() || std::ferror(out)) return false;
        close.dismiss();
        if (std::fclose(out) || QFileInfo(staged).size() < 16) return false;
        if (!output.rename(target)) return false;
        output.setAutoRemove(false);
        return true;
    }

    ~DjvuPages()
    {
        if (document) ddjvu_document_release(document);
        if (context) ddjvu_context_release(context);
    }
    template<class Predicate> bool waitUntil(Predicate ready)
    {
        QElapsedTimer timer;
        timer.start();
        while (!ready()) {
            drain();
            if (!failure.isEmpty()) return false;
            if (timer.elapsed() > 15000) return false;
            QThread::msleep(3);
        }
        drain();
        return failure.isEmpty();
    }
    WordLayer wordLayer(int index)
    {
        if (const auto *page = words.object(index)) return *page;
        ddjvu_pageinfo_t info{};
        ddjvu_status_t state{};
        if (!waitUntil([&] { state = ddjvu_document_get_pageinfo(document, index, &info); return state >= DDJVU_JOB_OK; })
            || state != DDJVU_JOB_OK || info.width < 1 || info.height < 1) return {};
        miniexp_t tree = miniexp_dummy;
        if (!waitUntil([&] { tree = ddjvu_document_get_pagetext(document, index, nullptr); return tree != miniexp_dummy; })) return {};
        const auto release = qScopeGuard([&] { ddjvu_miniexp_release(document, tree); });
        const qreal width = info.rotation & 1 ? info.height : info.width;
        const qreal height = info.rotation & 1 ? info.width : info.height;
        QTransform rotation;
        rotation.translate(0.5, 0.5);
        rotation.rotate(-90 * (info.rotation & 3));
        rotation.translate(-0.5, -0.5);
        WordLayer layer;
        bool newLine = false, newWord = false;
        auto visit = [&](auto &&self, miniexp_t node, int depth) -> void {
            if (depth > 12 || !miniexp_consp(node) || layer.spans.size() > 200000 || layer.text.size() > 4000000) return;
            const auto tag = QByteArray(miniexp_to_name(miniexp_car(node)));
            int v[4]{};
            auto next = miniexp_cdr(node);
            for (auto &value : v) {
                if (!miniexp_numberp(miniexp_car(next))) return;
                value = miniexp_to_int(miniexp_car(next));
                next = miniexp_cdr(next);
            }
            for (; miniexp_consp(next); next = miniexp_cdr(next)) {
                auto child = miniexp_car(next);
                if (!miniexp_stringp(child)) { self(self, child, depth + 1); continue; }
                const auto part = QString::fromUtf8(miniexp_to_str(child)).trimmed();
                if (part.isEmpty()) continue;
                const QRectF raw(QPointF(v[0] / width, 1.0 - v[3] / height), QPointF(v[2] / width, 1.0 - v[1] / height));
                const auto box = rotation.mapRect(raw.normalized()).intersected(QRectF(0, 0, 1, 1));
                if (box.isEmpty()) continue;
                if (!layer.text.isEmpty()) {
                    if (newLine) layer.text += QLatin1Char('\n');
                    else if (newWord && (layer.text.back().script() != QChar::Script_Han || part.front().script() != QChar::Script_Han))
                        layer.text += QLatin1Char(' ');
                }
                newLine = newWord = false;
                const auto start = int(layer.text.size());
                layer.text += part;
                layer.spans.append({start, int(layer.text.size()), box});
            }
            if (tag == "word") newWord = true;
            if (tag == "line" || tag == "para" || tag == "column" || tag == "region") newLine = true;
        };
        visit(visit, tree, 0);
        words.insert(index, new WordLayer(layer));
        return layer;
    }

    QImage render(int index, int limit)
    {
        ddjvu_page_t *page = ddjvu_page_create_by_pageno(document, index);
        if (!page) return {};
        const auto freePage = qScopeGuard([&] { ddjvu_page_release(page); });
        if (!waitUntil([&] { return ddjvu_page_decoding_done(page); }) || ddjvu_page_decoding_error(page)) return {};
        QSize size(ddjvu_page_get_width(page), ddjvu_page_get_height(page));
        if (size.isEmpty()) return {};
        if (size.width() > limit || size.height() > limit)
            size = size.scaled(limit, limit, Qt::KeepAspectRatio).expandedTo(QSize(1,1));
        QImage image(size, QImage::Format_RGB888);
        if (image.isNull()) return {};
        ddjvu_rect_t rect{0, 0, unsigned(size.width()), unsigned(size.height())};
        ddjvu_format_t *format = ddjvu_format_create(DDJVU_FORMAT_RGB24, 0, nullptr);
        if (!format) return {};
        const auto freeFormat = qScopeGuard([&] { ddjvu_format_release(format); });
        ddjvu_format_set_row_order(format, true);
        ddjvu_format_set_y_direction(format, true);
        if (!ddjvu_page_render(page, DDJVU_RENDER_COLOR, &rect, &rect, format,
                               static_cast<unsigned long>(image.bytesPerLine()), reinterpret_cast<char *>(image.bits()))) return {};
        return image;
    }
};
}
#endif

BookData parseDjvu(const QString &path, CompanionData fetch)
{
#ifndef MOREAD_HAS_DJVU
    Q_UNUSED(path);
    throw BookLoadError(uiTr("此安装包缺少 DjVuLibre"));
#else
    auto data = std::make_shared<DjvuPages>();
    if (!data->context) throw BookLoadError(uiTr("DjVu 组件初始化失败"));
    ddjvu_cache_set_size(data->context, 32u * 1024 * 1024);
    data->indexFile = QFileInfo(path).absoluteFilePath();
    data->fetch = std::move(fetch);
    // Supply only local DjVu streams ourselves, never let an index open its
    // own paths or network URLs.
    data->document = ddjvu_document_create(data->context, "moread://book/index.djvu", false);
    if (!data->document || !data->waitUntil([&] { return ddjvu_document_decoding_done(data->document); })
        || ddjvu_document_decoding_error(data->document)) throw BookLoadError(uiTr("无法读取 DjVu 页面目录"));
    const int count = ddjvu_document_get_pagenum(data->document);
    if (count < 1 || count > 100000) throw BookLoadError(uiTr("DjVu 文档页数无效"));
    if (!data->components())
        throw BookLoadError(data->failure.isEmpty() ? uiTr("DjVu 组件目录无效") : data->failure);
    data->fetch = {}; // All indirect parts have been admitted before opening the session.
    BookData book;
    book.format = BookFormat::Djvu;
    book.title = QFileInfo(path).completeBaseName();
    book.fixedLayout = true;
    book.sourcePath = path;
    for (int i = 0; i < count; ++i) book.comicPages.append(QString::number(i));
    if (data->indirect) book.copyForLibrary = [data](const QString &target) { return data->bundle(target); };
    book.previewPage = [data](int index, int limit) { return data->render(index, qBound(16, limit, 4096)); };
    book.rasterSize = [data](int index) {
        ddjvu_pageinfo_t info{};
        ddjvu_status_t state{};
        if (!data->waitUntil([&] { state = ddjvu_document_get_pageinfo(data->document, index, &info); return state >= DDJVU_JOB_OK; })
            || state != DDJVU_JOB_OK) return QSizeF();
        return QSizeF(info.width, info.height);
    };
    book.imagePage = [data](int index) { return data->render(index, 4096); };
    book.wordPage = [data](int index) { return data->wordLayer(index); };
    book.pdfPageCount = count;
    const auto first = data->render(0, 1000);
    if (first.isNull()) throw BookLoadError(uiTr("DjVu 首页解码失败"));
    QBuffer buffer(&book.cover);
    buffer.open(QIODevice::WriteOnly);
    first.save(&buffer, "PNG");
    return book;
#endif
}

#ifdef MOREAD_HAS_MUPDF
namespace {
class XpsPages {
    fz_context *ctx = fz_new_context(nullptr, nullptr, 48u << 20);
    fz_document *doc = nullptr;
    QCache<int, WordLayer> textCache{5};
    QMap<int, QSizeF> pageSizes;
    static QSizeF extent(fz_rect r) { return QSizeF(r.x1 - r.x0, r.y1 - r.y0); }
    static bool valid(const QSizeF &s) {
        return s.width() > 0 && s.height() > 0 && s.width() < 1000000 && s.height() < 1000000;
    }
public:
    ~XpsPages() {
        if (doc) fz_drop_document(ctx, doc);
        if (ctx) fz_drop_context(ctx);
    }

    void load(const QString &path, BookData &book) {
        if (!ctx) throw uiTr("无法初始化 XPS 引擎");
        MU(fz_register_document_handlers(ctx));
        const auto name = path.toUtf8();
        auto *source = MU(fz_open_file(ctx, name.constData()));
        const auto release = qScopeGuard([&] { fz_drop_stream(ctx, source); });
        doc = MU(fz_open_document_with_stream(ctx, "application/vnd.ms-xpsdocument", source));
        char format[80]{};
        MU(fz_lookup_metadata(ctx, doc, FZ_META_FORMAT, format, sizeof(format)));
        if (!QByteArray(format).toLower().contains("xps")) throw uiTr("不是有效的 XPS 或 OXPS 文档");
        const int n = MU(fz_count_pages(ctx, doc));
        if (n <= 0 || n > 50000) throw uiTr("文档页数无效");
        book.pdfPageCount = n;
        for (int i = 0; i < n; ++i) book.comicPages.append(QString::number(i));
        try {
            auto *root = MU(fz_load_outline(ctx, doc));
            const auto free = qScopeGuard([&] { fz_drop_outline(ctx, root); });
            auto visit = [&](auto &&self, fz_outline *node, int depth) -> void {
                if (depth > 48) return;
                for (auto *it = node; it && book.toc.size() < 50000; it = it->next) {
                    int p = it->page.page;
                    if (it->title && p >= 0 && p < n)
                        book.toc.append(TocEntry{QString::fromUtf8(it->title), depth, p, {}, -1, p});
                    self(self, it->down, depth + 1);
                }
            };
            visit(visit, root, 0);
        } catch (const QString &) { book.toc.clear(); }
    }

    QSizeF size(int index) {
        if (pageSizes.contains(index)) return pageSizes.value(index);
        try {
            auto *page = MU(fz_load_page(ctx, doc, index));
            const auto free = qScopeGuard([&] { fz_drop_page(ctx, page); });
            const auto dim = extent(MU(fz_bound_page(ctx, page)));
            if (!valid(dim)) return {};
            pageSizes.insert(index, dim);
            return dim;
        } catch (const QString &) { return {}; }
    }

    QImage render(int index, int edge) {
        try {
            auto *page = MU(fz_load_page(ctx, doc, index));
            const auto free = qScopeGuard([&] { fz_drop_page(ctx, page); });
            const auto dim = extent(MU(fz_bound_page(ctx, page)));
            if (!valid(dim)) return {};
            pageSizes.insert(index, dim);
            const auto scale = float(qBound(16, edge, 4096) / qMax(dim.width(), dim.height()));
            auto *pixels = MU(fz_new_pixmap_from_page(ctx, page, fz_scale(scale, scale), fz_device_rgb(ctx), 0));
            const auto drop = qScopeGuard([&] { fz_drop_pixmap(ctx, pixels); });
            QImage image(fz_pixmap_samples(ctx, pixels), fz_pixmap_width(ctx, pixels),
                         fz_pixmap_height(ctx, pixels), fz_pixmap_stride(ctx, pixels), QImage::Format_RGB888);
            return image.copy();
        } catch (const QString &) { return {}; }
    }

    WordLayer words(int index) {
        if (auto *layer = textCache.object(index)) return *layer;
        WordLayer result;
        try {
            auto *page = MU(fz_load_page(ctx, doc, index));
            const auto free = qScopeGuard([&] { fz_drop_page(ctx, page); });
            const auto rect = MU(fz_bound_page(ctx, page));
            const auto dim = extent(rect);
            if (!valid(dim)) return {};
            fz_stext_options opts{};
            auto *text = MU(fz_new_stext_page_from_page(ctx, page, &opts));
            const auto drop = qScopeGuard([&] { fz_drop_stext_page(ctx, text); });
            for (auto *block = text->first_block; block; block = block->next) {
                if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
                for (auto *line = block->u.t.first_line; line; line = line->next) {
                    if (!result.text.isEmpty()) result.text += QLatin1Char('\n');
                    for (auto *ch = line->first_char; ch; ch = ch->next) {
                        if (result.spans.size() >= 400000) throw uiTr("文字层过大");
                        if (ch->c <= 0 || ch->c > 0x10ffff) continue;
                        const auto bounds = fz_rect_from_quad(ch->quad);
                        const QRectF box((bounds.x0 - rect.x0) / dim.width(), (bounds.y0 - rect.y0) / dim.height(),
                                         (bounds.x1 - bounds.x0) / dim.width(), (bounds.y1 - bounds.y0) / dim.height());
                        const auto begin = int(result.text.size());
                        result.text += QChar::fromUcs4(char32_t(ch->c));
                        const auto clipped = box.intersected(QRectF(0, 0, 1, 1));
                        if (!clipped.isEmpty()) result.spans.append({begin, int(result.text.size()), clipped});
                    }
                }
            }
            textCache.insert(index, new WordLayer(result));
        } catch (const QString &) { return {}; }
        return result;
    }
};
} // namespace
#endif

BookData parseXps(const QString &path)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(path);
    throw BookLoadError(uiTr("此安装包缺少 XPS 解码组件"));
#else
    BookData book;
    book.format = BookFormat::Xps;
    book.title = QFileInfo(path).completeBaseName();
    book.sourcePath = path;
    book.fixedLayout = true;
    auto data = std::make_shared<XpsPages>();
    try { data->load(path, book); }
    catch (const QString &error) { throw BookLoadError(uiTr("XPS 打开失败 · ") + error); }
    book.rasterSize = [data](int index) { return data->size(index); };
    book.previewPage = [data](int index, int edge) { return data->render(index, edge); };
    book.imagePage = [data](int index) { return data->render(index, 3200); };
    book.wordPage = [data](int index) { return data->words(index); };
    const auto cover = data->render(0, 1000);
    if (cover.isNull()) throw BookLoadError(uiTr("无法绘制 XPS 首页"));
    QBuffer image(&book.cover);
    image.open(QIODevice::WriteOnly);
    cover.save(&image, "PNG");
    return book;
#endif
}
} // namespace mread
