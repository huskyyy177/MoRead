#include "../core/BookLoader.h"

#include <QBuffer>
#include <QCache>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPdfDocument>
#include <QScopeGuard>
#include <QThread>
#include <memory>

#ifdef MOREAD_HAS_DJVU
#include <ddjvuapi.h>
#include <miniexp.h>
#endif
#ifdef MOREAD_HAS_MUPDF
#include <mupdf/fitz.h>
#endif

namespace mread {
#ifdef MOREAD_HAS_DJVU
namespace {
class DjvuPages {
public:
    ddjvu_context_t *context = ddjvu_context_create("MoRead");
    ddjvu_document_t *document = nullptr;
    QCache<int, WordLayer> words{4};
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
            while (ddjvu_message_peek(context)) ddjvu_message_pop(context);
            if (timer.elapsed() > 15000) return false;
            QThread::msleep(3);
        }
        while (ddjvu_message_peek(context)) ddjvu_message_pop(context);
        return true;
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

BookData parseDjvu(const QString &path)
{
#ifndef MOREAD_HAS_DJVU
    Q_UNUSED(path);
    throw BookLoadError(QStringLiteral("此安装包缺少 DjVuLibre"));
#else
    auto data = std::make_shared<DjvuPages>();
    if (!data->context) throw BookLoadError(QStringLiteral("DjVu 组件初始化失败"));
    ddjvu_cache_set_size(data->context, 32u * 1024 * 1024);
    data->document = ddjvu_document_create_by_filename_utf8(data->context, path.toUtf8().constData(), false);
    if (!data->document || !data->waitUntil([&] { return ddjvu_document_decoding_done(data->document); })
        || ddjvu_document_decoding_error(data->document)) throw BookLoadError(QStringLiteral("无法读取 DjVu 页面目录"));
    const int count = ddjvu_document_get_pagenum(data->document);
    if (count < 1 || count > 100000) throw BookLoadError(QStringLiteral("DjVu 文档页数无效"));
    if (ddjvu_document_get_type(data->document) == DDJVU_DOCTYPE_INDIRECT)
        throw BookLoadError(QStringLiteral("请使用合并为单一文件的 DjVu 文档"));
    BookData book;
    book.format = BookFormat::Djvu;
    book.title = QFileInfo(path).completeBaseName();
    book.fixedLayout = true;
    book.sourcePath = path;
    for (int i = 0; i < count; ++i) book.comicPages.append(QString::number(i));
    book.imagePage = [data](int index) { return data->render(index, 4096); };
    book.wordPage = [data](int index) { return data->wordLayer(index); };
    book.pdfPageCount = count;
    const auto first = data->render(0, 1000);
    if (first.isNull()) throw BookLoadError(QStringLiteral("DjVu 首页解码失败"));
    QBuffer buffer(&book.cover);
    buffer.open(QIODevice::WriteOnly);
    first.save(&buffer, "PNG");
    return book;
#endif
}

BookData parseXps(const QString &path)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(path);
    throw BookLoadError(QStringLiteral("此安装包缺少 XPS 解码组件"));
#else
    BookData book;
    book.format = BookFormat::Xps;
    book.title = QFileInfo(path).completeBaseName();
    book.sourcePath = path;
    book.fixedLayout = true;
    book.fixedWorkspace = QSharedPointer<QTemporaryDir>::create();
    if (!book.fixedWorkspace->isValid()) throw BookLoadError(QStringLiteral("无法创建 XPS 临时工作目录"));
    book.fixedDocumentFile = book.fixedWorkspace->filePath(QStringLiteral("pages.pdf"));
    const auto src = path.toUtf8(), dst = book.fixedDocumentFile.toUtf8();
    fz_context *ctx = fz_new_context(nullptr, nullptr, 48u << 20);
    if (!ctx) throw BookLoadError(QStringLiteral("无法初始化 XPS 引擎"));
    fz_document *doc = nullptr;
    fz_document_writer *writer = nullptr;
    fz_var(doc);
    fz_var(writer);
    bool ok = false;
    fz_var(ok);
    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        doc = fz_open_document(ctx, src.constData());
        const int count = fz_count_pages(ctx, doc);
        if (count > 0 && count <= 50000 && !fz_needs_password(ctx, doc)) {
            writer = fz_new_document_writer(ctx, dst.constData(), "pdf", "compress");
            fz_write_document(ctx, writer, doc);
            fz_close_document_writer(ctx, writer);
            ok = true;
        }
    }
    fz_always(ctx) {
        fz_drop_document_writer(ctx, writer);
        fz_drop_document(ctx, doc);
    }
    fz_catch(ctx) { ok = false; }
    fz_drop_context(ctx);
    if (!ok) throw BookLoadError(QStringLiteral("XPS 文档无法转换为可阅读页面"));
    QPdfDocument pdf;
    if (pdf.load(book.fixedDocumentFile) != QPdfDocument::Error::None || pdf.pageCount() < 1)
        throw BookLoadError(QStringLiteral("XPS 页面未能生成"));
    book.pdfPageCount = pdf.pageCount();
    const auto cover = pdf.render(0, pdf.pagePointSize(0).scaled(680, 1020, Qt::KeepAspectRatio).toSize());
    QBuffer image(&book.cover);
    image.open(QIODevice::WriteOnly);
    cover.save(&image, "PNG");
    return book;
#endif
}
} // namespace mread
