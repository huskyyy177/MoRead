#include "core/UiText.h"
#include "PdfTextLayer.h"
#ifdef MOREAD_HAS_MUPDF
#include "BookData.h"
#include "LibraryStore.h"
#include <QFile>
#include <QMap>
#include <QImage>
#include <QTransform>
#include <QScopeGuard>
#include <algorithm>
#include <cmath>
#include <memory>

static QByteArray glyphlessFont()
{
    QFile file(QStringLiteral(":/assets/GlyphLessFont.ttf"));
    if (!file.open(QFile::ReadOnly)) throw mread::uiTr("找不到 PDF 文字层字体");
    return file.readAll();
}

namespace mread::nativepdf {
namespace {
struct DropObject {
    fz_context *ctx;
    void operator()(pdf_obj *value) const { pdf_drop_obj(ctx, value); }
};
using Object = std::unique_ptr<pdf_obj, DropObject>;

QByteArray hex4(int n) { return QByteArray::number(n, 16).rightJustified(4, '0'); }

// A single embedded blank glyph and a ToUnicode map keep the scan as the
// visual source. Only the characters used by this book receive CIDs.
struct TextLayer {
    fz_context *ctx;
    pdf_document *doc;
    QMap<char32_t, int> codes;
    Object hold(pdf_obj *obj) const { return Object(obj, DropObject{ctx}); }

    Object stream(const QByteArray &data, pdf_obj *dict = nullptr) const
    {
        auto *buf = MU(fz_new_buffer_from_copied_data(ctx,
                         reinterpret_cast<const unsigned char *>(data.constData()), data.size()));
        const auto drop = qScopeGuard([&] { fz_drop_buffer(ctx, buf); });
        return hold(MU(pdf_add_stream(ctx, doc, buf, dict, 0)));
    }

    QByteArray encoded(QStringView text)
    {
        QByteArray bytes;
        for (auto scalar : text.toUcs4()) {
            auto found = codes.constFind(scalar);
            if (found == codes.cend()) {
                if (codes.size() >= 65534) throw uiTr("单份 PDF 的识别字符种类过多");
                found = codes.insert(scalar, int(codes.size()) + 1);
            }
            bytes += hex4(found.value());
        }
        return bytes;
    }

    void embed(pdf_obj *font)
    {
        static const auto bytes = glyphlessFont();
        auto desc = hold(MU(pdf_new_dict(ctx, doc, 12)));
        MU(pdf_dict_put_name(ctx, desc.get(), PDF_NAME(Type), "FontDescriptor"));
        MU(pdf_dict_put_name(ctx, desc.get(), PDF_NAME(FontName), "GlyphLessFont"));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(Flags), 4));
        auto *box = MU(pdf_dict_put_array(ctx, desc.get(), PDF_NAME(FontBBox), 4));
        for (int n : {0, -200, 500, 800}) MU(pdf_array_push_int(ctx, box, n));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(Ascent), 800));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(Descent), -200));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(CapHeight), 800));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(ItalicAngle), 0));
        MU(pdf_dict_put_int(ctx, desc.get(), PDF_NAME(StemV), 80));
        auto info = hold(MU(pdf_new_dict(ctx, doc, 1)));
        MU(pdf_dict_put_int(ctx, info.get(), PDF_NAME(Length1), bytes.size()));
        auto file = stream(bytes, info.get());
        MU(pdf_dict_put(ctx, desc.get(), PDF_NAME(FontFile2), file.get()));
        auto descriptor = hold(MU(pdf_add_object(ctx, doc, desc.get())));

        auto cid = hold(MU(pdf_new_dict(ctx, doc, 7)));
        MU(pdf_dict_put_name(ctx, cid.get(), PDF_NAME(Type), "Font"));
        MU(pdf_dict_put_name(ctx, cid.get(), PDF_NAME(Subtype), "CIDFontType2"));
        MU(pdf_dict_put_name(ctx, cid.get(), PDF_NAME(BaseFont), "GlyphLessFont"));
        MU(pdf_dict_put(ctx, cid.get(), PDF_NAME(FontDescriptor), descriptor.get()));
        MU(pdf_dict_put_int(ctx, cid.get(), PDF_NAME(DW), 500));
        auto *system = MU(pdf_dict_put_dict(ctx, cid.get(), PDF_NAME(CIDSystemInfo), 3));
        MU(pdf_dict_put_string(ctx, system, PDF_NAME(Registry), "Adobe", 5));
        MU(pdf_dict_put_string(ctx, system, PDF_NAME(Ordering), "Identity", 8));
        MU(pdf_dict_put_int(ctx, system, PDF_NAME(Supplement), 0));
        QByteArray glyphs((codes.size()+1)*2, '\0');
        for (int i = 1; i <= codes.size(); ++i) glyphs[i*2+1] = 1;
        auto glyphMap = stream(glyphs);
        MU(pdf_dict_put(ctx, cid.get(), PDF_NAME(CIDToGIDMap), glyphMap.get()));
        auto descendant = hold(MU(pdf_add_object(ctx, doc, cid.get())));

        QByteArray unicode = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
            "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
            "/CMapName /MoRead-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
        auto it = codes.cbegin();
        for (int offset = 0; offset < codes.size(); offset += 100) {
            const int n = qMin(100, int(codes.size()) - offset);
            unicode += QByteArray::number(n) + " beginbfchar\n";
            for (int i = 0; i < n; ++i, ++it) {
                const auto scalar = it.key();
                unicode += '<' + hex4(it.value()) + "> <";
                if (scalar > 0xffff) unicode += hex4(QChar::highSurrogate(scalar)) + hex4(QChar::lowSurrogate(scalar));
                else unicode += hex4(int(scalar));
                unicode += ">\n";
            }
            unicode += "endbfchar\n";
        }
        unicode += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
        auto map = stream(unicode);
        MU(pdf_dict_put_name(ctx, font, PDF_NAME(Type), "Font"));
        MU(pdf_dict_put_name(ctx, font, PDF_NAME(Subtype), "Type0"));
        MU(pdf_dict_put_name(ctx, font, PDF_NAME(BaseFont), "GlyphLessFont"));
        MU(pdf_dict_put_name(ctx, font, PDF_NAME(Encoding), "Identity-H"));
        auto *children = MU(pdf_dict_put_array(ctx, font, PDF_NAME(DescendantFonts), 1));
        MU(pdf_array_push(ctx, children, descendant.get()));
        MU(pdf_dict_put(ctx, font, PDF_NAME(ToUnicode), map.get()));
    }

    void addPage(int page, pdf_obj *font, const WordLayer &layer)
    {
        if (layer.spans.isEmpty()) throw uiTr("第 %1 页的识别坐标不可用，请重新识别").arg(page+1);
        auto *entry = MU(pdf_lookup_page_obj(ctx, doc, page));
        auto *base = MU(pdf_dict_gets_inheritable(ctx, entry, "Resources"));
        auto resources = hold(base ? MU(pdf_copy_dict(ctx, base)) : MU(pdf_new_dict(ctx, doc, 1)));
        auto *fonts = get(ctx, resources.get(), "Font");
        auto local = hold(fonts ? MU(pdf_copy_dict(ctx, fonts)) : MU(pdf_new_dict(ctx, doc, 1)));
        QByteArray key = "MoReadOCR";
        for (int i = 1; get(ctx, local.get(), key.constData()); ++i) key = "MoReadOCR" + QByteArray::number(i);
        MU(pdf_dict_puts(ctx, local.get(), key.constData(), font));
        MU(pdf_dict_put(ctx, resources.get(), PDF_NAME(Font), local.get()));
        MU(pdf_dict_put(ctx, entry, PDF_NAME(Resources), resources.get()));

        fz_rect box;
        fz_matrix view;
        MU(pdf_page_obj_transform(ctx, entry, &box, &view));
        const auto pageBox = fz_transform_rect(box, view);
        const auto inverse = fz_invert_matrix(view);
        const float w = pageBox.x1-pageBox.x0, h = pageBox.y1-pageBox.y0;
        if (!(w > 0 && h > 0 && std::isfinite(w) && std::isfinite(h))) throw uiTr("无效的 PDF 页面尺寸");
        QByteArray data = "q\nBT\n3 Tr\n/" + key + " 1 Tf\n";
        // OCR boxes are stored in source-page coordinates. Position words in
        // the recognized reading direction before projecting the baseline and
        // cap height back through the PDF page's own Rotate and CropBox.
        const int turn = layer.rotation;
        if (turn != 0 && turn != 90 && turn != 180 && turn != 270)
            throw uiTr("第 %1 页的识别坐标不可用，请重新识别").arg(page + 1);
        const auto pageFromText = QImage::trueMatrix(QTransform().rotate(turn), 1, 1);
        const auto textFromPage = pageFromText.inverted();
        const auto point = [&](qreal x, qreal y) {
            const auto pos = pageFromText.map(QPointF(x, y));
            return fz_make_point(pageBox.x0 + float(w * pos.x()), pageBox.y0 + float(h * pos.y()));
        };
        const QStringView text(layer.text);
        for (int i = 0; i < layer.spans.size(); ++i) {
            const auto &span = layer.spans.at(i);
            auto words = encoded(text.mid(span.start, span.end - span.start));
            const auto rect = textFromPage.mapRect(span.box);
            auto width = rect.width();
            if (i+1 < layer.spans.size() && span.vertical == bool(turn % 180)) {
                const auto &next = layer.spans.at(i+1);
                const auto following = textFromPage.mapRect(next.box);
                auto gap = text.mid(span.end, qMax(0, next.start-span.end));
                if (gap.contains(QLatin1Char(' ')) && !gap.contains(QLatin1Char('\n')) && following.left() > rect.left()) {
                    words += encoded(u" ");
                    width = following.left() - rect.left();
                }
            }
            if (words.isEmpty()) continue;
            const auto baseline = rect.y() + .8 * rect.height();
            const auto origin = point(rect.left(), baseline);
            const auto advance = point(rect.left() + 2 * width / (words.size()/4), baseline);
            const auto top = point(rect.left(), baseline - rect.height());
            const auto transform = fz_concat(fz_make_matrix(advance.x - origin.x, advance.y - origin.y,
                                    top.x - origin.x, top.y - origin.y, origin.x, origin.y), inverse);
            for (auto n : {transform.a, transform.b, transform.c, transform.d, transform.e, transform.f})
                data += QByteArray::number(n, 'f', 4) + ' ';
            data += "Tm <" + words + "> Tj\n";
            if (data.size() > (32 << 20)) throw uiTr("单页识别结果过大");
        }
        data += "ET\nQ\n";
        auto extra = stream(data);
        // Prepend a self-contained stream. Existing streams, graphics state,
        // inherited font resources and annotation appearances remain intact.
        auto *old = get(ctx, entry, "Contents");
        auto contents = hold(MU(pdf_new_array(ctx, doc, 2)));
        MU(pdf_array_push(ctx, contents.get(), extra.get()));
        if (old && MU(pdf_is_array(ctx, old))) {
            const int n = MU(pdf_array_len(ctx, old));
            for (int i = 0; i < n; ++i) {
                auto *s = MU(pdf_array_get(ctx, old, i));
                MU(pdf_array_push(ctx, contents.get(), s));
            }
        } else if (old) MU(pdf_array_push(ctx, contents.get(), old));
        MU(pdf_dict_put(ctx, entry, PDF_NAME(Contents), contents.get()));
    }
};
} // namespace

void addTextLayers(fz_context *ctx, pdf_document *doc, const QString &bookId,
                   const QString &stamp, const QSet<int> &pages, const QMap<int,WordLayer> *supplied)
{
    TextLayer writer{ctx, doc};
    auto font = writer.hold(MU(pdf_new_dict(ctx, doc, 6)));
    auto reference = writer.hold(MU(pdf_add_object(ctx, doc, font.get())));
    auto order = pages.values();
    std::sort(order.begin(), order.end());
    for (int page : std::as_const(order))
        writer.addPage(page, reference.get(), supplied ? supplied->value(page) : LibraryStore::ocrLayer(bookId, stamp, page));
    writer.embed(font.get());
}
} // namespace mread::nativepdf
#endif
