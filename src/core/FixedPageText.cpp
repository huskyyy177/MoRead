#include "MuHelpers.h"
#include <QByteArray>
#include <QHash>
#include <QScopeGuard>
#include <cmath>

namespace mread {
#ifdef MOREAD_HAS_MUPDF
namespace {
using namespace nativepdf;

// QPdfWriter emits one PDF text object per glyph. On a sparse page, viewers
// sometimes classify those single glyphs as vertical columns. Coalesce
// only Qt's own horizontal runs, retaining the exact positions it shaped.
QList<float> advances(fz_context *ctx, pdf_obj *font)
{
    if (name(ctx, font, "Encoding") != u"Identity-H") return {};
    auto *children = get(ctx, font, "DescendantFonts");
    auto *cid = MU(pdf_array_get(ctx, children, 0));
    auto *widths = get(ctx, cid, "W");
    const int size = MU(pdf_array_len(ctx, widths));
    QList<float> out;
    for (int i = 0; i + 1 < size;) {
        const int start = MU(pdf_array_get_int(ctx, widths, i));
        auto *values = MU(pdf_array_get(ctx, widths, i+1));
        if (start < out.size() || start > 65535) return {};
        out.resize(start, -1);
        if (MU(pdf_is_array(ctx, values))) {
            const int n = MU(pdf_array_len(ctx, values));
            if (n > 65536-start) return {};
            for (int j = 0; j < n; ++j) out.append(MU(pdf_array_get_real(ctx, values, j)));
            i += 2;
        } else {
            if (i+2 >= size || !MU(pdf_is_int(ctx, values))) return {};
            const int end = MU(pdf_to_int(ctx, values));
            if (end < start || end > 65535) return {};
            out.resize(end+1, MU(pdf_array_get_real(ctx, widths, i+2)));
            i += 3;
        }
    }
    return out;
}

QByteArray groupedRun(QByteArrayView body, const QList<float> &widths, double size)
{
    QByteArray output;
    int previous = -1;
    while (!body.isEmpty()) {
        const auto end = body.indexOf('\n');
        if (end < 0 || end > 96) return {};
        const auto row = body.first(end);
        body = body.sliced(end+1);
        const auto at = row.indexOf(" Td <");
        if (at < 3 || row.size() != at+13 || !row.endsWith("> Tj")) return {};
        const auto delta = row.first(at);
        const auto hex = row.sliced(at+5,4);
        bool ok = false;
        const int glyph = hex.toInt(&ok,16);
        if (!ok || glyph < 0 || glyph >= widths.size() || widths.at(glyph) < 0) return {};
        if (previous < 0) {
            if (body.isEmpty()) return {};
            output.append(delta).append(" Td [<");
        } else {
            if (!delta.endsWith(" 0")) return {};
            const double distance = delta.first(delta.size()-2).toDouble(&ok);
            if (!ok || !(distance > 0 && distance < size*3)) return {};
            const auto adjust = widths.at(previous) - distance * 1000 / size;
            if (!std::isfinite(adjust)) return {};
            if (std::abs(adjust) >= .00001)
                output.append("> ").append(QByteArray::number(adjust,'f',5)).append(" <");
        }
        output.append(hex);
        previous = glyph;
    }
    output.append(">] TJ\n");
    return output;
}

QByteArray rewriteText(fz_context *ctx, pdf_obj *fonts, QByteArrayView source, QHash<int,QList<float>> &cache)
{
    QByteArray out;
    qsizetype offset = 0, copied = 0;
    while ((offset = source.indexOf("BT\n/F", offset)) >= 0) {
        const auto header = source.indexOf('\n', offset+4);
        if (header < 0) break;
        const auto spec = source.sliced(offset+4, header-offset-4);
        offset = header+1;
        if (spec.size() > 128 || !spec.endsWith(" Tf 1 0 0 -1 0 0 Tm")) continue;
        const auto space = spec.indexOf(' ');
        if (space <= 1 || space > 10) continue;
        const auto next = spec.indexOf(' ', space+1);
        if (next <= space+1) continue;
        bool ok = false;
        const auto size = spec.sliced(space+1,next-space-1).toDouble(&ok);
        if (!ok || !(size > 0 && size < 10000)) continue;
        const auto end = source.indexOf("\nET\n", offset);
        if (end < 0) break;
        const auto run = source.sliced(offset,end+1-offset);
        offset = end+1;
        if (run.size() > (1 << 20)) continue;
        const auto key = spec.first(space).toByteArray();
        auto *font = get(ctx, fonts, key.constData());
        const int id = ref(ctx, font);
        if (!id) continue;
        if (!cache.contains(id)) cache.insert(id, advances(ctx,font));
        const auto group = groupedRun(run,cache.value(id),size);
        if (group.isEmpty()) continue;
        out.append(source.sliced(copied, header+1-copied)).append(group);
        copied = offset;
    }
    if (copied) out.append(source.sliced(copied));
    return out;
}
} // namespace
#endif

QByteArray groupFixedPageText(const QByteArray &pdf)
{
#ifdef MOREAD_HAS_MUPDF
    // Only called with an in-memory PDF just produced by printFixedPages.
    // Skip unusually large publications to avoid a second full-size buffer.
    if (pdf.isEmpty() || pdf.size() > (192 << 20)) return pdf;
    auto *ctx = fz_new_context(nullptr, nullptr, 32u << 20);
    if (!ctx) return pdf;
    const auto drop = qScopeGuard([&] { fz_drop_context(ctx); });
    try {
        auto *input = MU(fz_open_memory(ctx, reinterpret_cast<const unsigned char *>(pdf.constData()), pdf.size()));
        const auto close = qScopeGuard([&] { fz_drop_stream(ctx, input); });
        auto *doc = MU(pdf_open_document_with_stream(ctx, input));
        const auto release = qScopeGuard([&] { pdf_drop_document(ctx, doc); });
        const int pages = MU(pdf_count_pages(ctx, doc));
        bool edited = false;
        QHash<int,QList<float>> cache;
        for (int i = 0; i < pages; ++i) {
            auto *page = MU(pdf_lookup_page_obj(ctx, doc, i));
            auto *fonts = get(ctx, get(ctx, page, "Resources"), "Font");
            auto *stream = get(ctx, page, "Contents");
            if (!fonts || !MU(pdf_is_stream(ctx, stream))) continue;
            auto *buffer = MU(pdf_load_stream(ctx, stream));
            const auto free = qScopeGuard([&] { fz_drop_buffer(ctx, buffer); });
            unsigned char *ptr = nullptr;
            const auto bytes = MU(fz_buffer_storage(ctx, buffer, &ptr));
            if (bytes > (16u << 20)) continue;
            const auto changed = rewriteText(ctx, fonts, QByteArrayView(reinterpret_cast<const char *>(ptr), bytes), cache);
            if (changed.isEmpty()) continue;
            auto *updated = MU(fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char *>(changed.constData()), changed.size()));
            const auto cleanup = qScopeGuard([&] { fz_drop_buffer(ctx, updated); });
            MU(pdf_update_stream(ctx, doc, stream, updated, 0));
            edited = true;
        }
        if (!edited) return pdf;
        auto *result = MU(fz_new_buffer(ctx, pdf.size()));
        const auto free = qScopeGuard([&] { fz_drop_buffer(ctx, result); });
        auto *output = MU(fz_new_output_with_buffer(ctx, result));
        const auto destroy = qScopeGuard([&] { fz_drop_output(ctx, output); });
        auto options = pdf_default_write_options;
        options.do_compress = 1;
        MU(pdf_write_document(ctx, doc, output, &options));
        MU(fz_close_output(ctx, output));
        unsigned char *ptr = nullptr;
        const auto bytes = MU(fz_buffer_storage(ctx, result, &ptr));
        if (bytes > 0) return QByteArray(reinterpret_cast<const char *>(ptr), qsizetype(bytes));
    } catch (const QString &) { /* Keep the original Qt rendering. */ }
#endif
    return pdf;
}
} // namespace mread
