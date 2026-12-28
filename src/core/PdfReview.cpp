#include "core/UiText.h"
#include "PdfReview.h"
#ifdef MOREAD_HAS_MUPDF
#include <QScopeGuard>
#include <QRegularExpression>
#include <QList>
#include <QMap>
#include <array>
#include <cstring>
#include <utility>

namespace mread::nativepdf {
namespace {
QVariantList numericArray(fz_context *ctx, pdf_obj *array, int limit)
{
    const int length = qMin(limit, MU(pdf_array_len(ctx, array)));
    QVariantList values;
    for (int i = 0; i < length; ++i) {
        auto *value = MU(pdf_array_get(ctx, array, i));
        values.append(MU(pdf_to_real(ctx, value)));
    }
    return values;
}

QByteArray dictionaryBytes(fz_context *ctx, pdf_obj *obj)
{
    if (!obj) return {};
    auto *direct = MU(pdf_resolve_indirect(ctx, obj));
    size_t size = 0;
    auto *bytes = MU(pdf_sprint_obj(ctx, nullptr, 0, &size, direct, 1, 1));
    const auto free = qScopeGuard([&] { fz_free(ctx, bytes); });
    if (size > (32u << 20)) throw uiTr("批注字典过大，已停止写入");
    return QByteArray(bytes, qsizetype(size));
}

// Compare the encoded appearance data in bounded blocks, including normal,
// rollover and down states. This never asks a renderer to recreate appearances.
bool sameStream(fz_context *ctx, pdf_obj *a, pdf_obj *b)
{
    auto *left = MU(pdf_open_raw_stream(ctx, a));
    const auto dropLeft = qScopeGuard([&] { fz_drop_stream(ctx, left); });
    auto *right = MU(pdf_open_raw_stream(ctx, b));
    const auto dropRight = qScopeGuard([&] { fz_drop_stream(ctx, right); });
    std::array<unsigned char, 16384> x{}, y{};
    for (;;) {
        const auto n = MU(fz_read(ctx, left, x.data(), x.size()));
        const auto m = MU(fz_read(ctx, right, y.data(), y.size()));
        if (n != m || std::memcmp(x.data(), y.data(), n) != 0) return false;
        if (!n) return true;
    }
}

struct ReviewGuard {
    fz_context *ctx;
    const QString &owner;
    const QSet<QString> &managed;
    QSet<int> visited;
    int budget = 500000;

    bool controlled(pdf_obj *obj) const
    {
        if (name(ctx, obj, "Subtype") == u"Popup") obj = get(ctx, obj, "Parent");
        const auto tag = text(ctx, obj, "NM");
        return tag.startsWith(owner) && managed.contains(tag.mid(owner.size()));
    }

    bool sameObject(pdf_obj *a, pdf_obj *b, int depth)
    {
        if (!a || !b) return !a && !b;
        if (--budget < 0 || depth > 48) throw uiTr("批注关联层级或资源数量超出安全范围");
        const auto id = ref(ctx, a);
        if (id != ref(ctx, b) || MU(pdf_to_gen(ctx, a)) != MU(pdf_to_gen(ctx, b))) return false;
        if (id && visited.contains(id)) return true;
        if (id) visited.insert(id);
        if (dictionaryBytes(ctx, a) != dictionaryBytes(ctx, b)) return false;
        const bool stream = MU(pdf_is_stream(ctx, a));
        if (stream != bool(MU(pdf_is_stream(ctx, b))) || (stream && !sameStream(ctx, a, b))) return false;
        if (MU(pdf_is_dict(ctx, a))) {
            const int n = MU(pdf_dict_len(ctx, a));
            for (int k = 0; k < n; ++k) {
                auto *key = MU(pdf_dict_get_key(ctx, a, k));
                const auto which = QByteArray(MU(pdf_to_name(ctx, key)));
                // Parent page, destination and reply targets can legitimately
                // acquire new content. Their references are checked above.
                if (which == "P" || which == "Parent" || which == "IRT" || which == "Dest"
                    || (which == "D" && name(ctx, a, "S") == u"GoTo")) continue;
                auto *v = MU(pdf_dict_get_val(ctx, a, k));
                auto *other = get(ctx, b, which.constData());
                if (!sameObject(v, other, depth + 1)) return false;
            }
        } else if (MU(pdf_is_array(ctx, a))) {
            const int n = MU(pdf_array_len(ctx, a));
            for (int i = 0; i < n; ++i) {
                auto *v = MU(pdf_array_get(ctx, a, i));
                auto *other = MU(pdf_array_get(ctx, b, i));
                if (!sameObject(v, other, depth + 1)) return false;
            }
        }
        return true;
    }

    QList<pdf_obj *> reviews(pdf_document *doc, int page, QSet<int> &included) const
    {
        QList<pdf_obj *> result;
        auto *entry = MU(pdf_lookup_page_obj(ctx, doc, page));
        auto *items = get(ctx, entry, "Annots");
        const int size = MU(pdf_array_len(ctx, items));
        for (int i = 0; i < size; ++i) {
            auto *item = MU(pdf_array_get(ctx, items, i));
            if (!item) continue;
            included.insert(ref(ctx, item));
            if (name(ctx, item, "Subtype") != u"Widget" && !controlled(item)) result.append(item);
        }
        return result;
    }
};


// PDFium may synthesize appearance streams or resize an annotation when it
// renders a page. For an incremental copy, the original indirect references
// still exist. Bind the original object's dictionary to those same numbers
// in the new document, including pre-existing appearance states/resources.
struct Restore {
    fz_context *ctx;
    pdf_document *doc;
    QSet<int> seen;
    int budget = 750000;
    qint64 bytes = 0;
    bool changed = false;

    void check(int depth) {
        if (--budget < 0 || depth > 48) throw uiTr("原批注关联资源过多，未能还原");
    }
    pdf_obj *bind(pdf_obj *obj, int depth)
    {
        check(depth);
        if (!obj) return nullptr;
        if (MU(pdf_is_indirect(ctx, obj))) {
            const int number = ref(ctx, obj);
            const auto gen = MU(pdf_to_gen(ctx, obj));
            return MU(pdf_new_indirect(ctx, doc, number, gen));
        }
        const bool dict = MU(pdf_is_dict(ctx, obj));
        if (!dict && !MU(pdf_is_array(ctx, obj))) return MU(pdf_keep_obj(ctx, obj));
        const int size = dict ? MU(pdf_dict_len(ctx, obj)) : MU(pdf_array_len(ctx, obj));
        auto *copy = dict ? MU(pdf_new_dict(ctx, doc, size)) : MU(pdf_new_array(ctx, doc, size));
        auto cleanup = qScopeGuard([&] { pdf_drop_obj(ctx, copy); });
        for (int i = 0; i < size; ++i) {
            auto *child = dict ? MU(pdf_dict_get_val(ctx, obj, i)) : MU(pdf_array_get(ctx, obj, i));
            auto *value = bind(child, depth + 1);
            const auto free = qScopeGuard([&] { pdf_drop_obj(ctx, value); });
            if (dict) {
                auto *key = MU(pdf_dict_get_key(ctx, obj, i));
                MU(pdf_dict_put(ctx, copy, key, value));
            } else MU(pdf_array_push(ctx, copy, value));
        }
        cleanup.dismiss();
        return copy;
    }

    void resource(pdf_obj *old, int depth)
    {
        if (!old) return;
        check(depth);
        const auto id = ref(ctx, old);
        if (id) {
            if (seen.contains(id)) return;
            seen.insert(id);
        }
        // Never restore a page, its page tree, document catalogue or a form
        // widget reached through an action or a related-object reference.
        const auto type = name(ctx, old, "Type");
        if (type == u"Page" || type == u"Pages" || type == u"Catalog" || name(ctx, old, "Subtype") == u"Widget") return;
        if (id) {
            auto *dest = bind(old, 0);
            const auto dropRef = qScopeGuard([&] { pdf_drop_obj(ctx, dest); });
            auto *source = MU(pdf_resolve_indirect(ctx, old));
            const bool stream = MU(pdf_is_stream(ctx, old));
            if (!source || id >= MU(pdf_xref_len(ctx, doc)) || stream != bool(MU(pdf_is_stream(ctx, dest))))
                throw uiTr("原批注的对象引用不再有效");
            if (dictionaryBytes(ctx, old) != dictionaryBytes(ctx, dest) || (stream && !sameStream(ctx, old, dest))) {
                auto *copy = bind(source, 0);
                const auto dropCopy = qScopeGuard([&] { pdf_drop_obj(ctx, copy); });
                MU(pdf_update_object(ctx, doc, id, copy));
                if (stream) {
                    auto *length = get(ctx, old, "Length");
                    const auto size = MU(pdf_to_int64(ctx, length));
                    if (size < 0 || size > (64 << 20) || (bytes += size) > (256 << 20))
                        throw uiTr("需还原的原始外观或附件过大");
                    auto *buf = MU(pdf_load_raw_stream(ctx, old));
                    const auto dropBuffer = qScopeGuard([&] { fz_drop_buffer(ctx, buf); });
                    MU(pdf_update_stream(ctx, doc, dest, buf, 1));
                }
                changed = true;
            }
        }
        if (MU(pdf_is_dict(ctx, old))) {
            const int n = MU(pdf_dict_len(ctx, old));
            for (int i = 0; i < n; ++i) {
                auto *key = MU(pdf_dict_get_key(ctx, old, i));
                const auto k = QByteArray(MU(pdf_to_name(ctx, key)));
                if (k == "P" || k == "Parent" || k == "IRT" || k == "Dest"
                    || (k == "D" && name(ctx, old, "S") == u"GoTo")) continue;
                resource(MU(pdf_dict_get_val(ctx, old, i)), depth + 1);
            }
        } else if (MU(pdf_is_array(ctx, old))) {
            const int n = MU(pdf_array_len(ctx, old));
            for (int i = 0; i < n; ++i) resource(MU(pdf_array_get(ctx, old, i)), depth + 1);
        }
    }
};

pdf_document *openReview(fz_context *ctx, const QString &path, const QString &password, QByteArrayView mapping = {})
{
    const auto file = path.toUtf8(), key = password.toUtf8();
    pdf_document *doc = nullptr;
    if (!mapping.isEmpty()) {
        auto *stream = MU(fz_open_memory(ctx, reinterpret_cast<const unsigned char *>(mapping.data()), size_t(mapping.size())));
        const auto close = qScopeGuard([&] { fz_drop_stream(ctx,stream); });
        doc = MU(pdf_open_document_with_stream(ctx,stream));
    } else doc = MU(pdf_open_document(ctx, file.constData()));
    auto failed = qScopeGuard([&] { pdf_drop_document(ctx, doc); });
    if (MU(pdf_needs_password(ctx, doc)) && !MU(pdf_authenticate_password(ctx, doc, key.constData())))
        throw uiTr("无法读取增量保存后的文档");
    failed.dismiss();
    return doc;
}
} // namespace

// MuPDF serializes the list options but leaves the selection unpainted.
// Add a backdrop only to a newly synthesized list appearance and only when
// it follows the expected layout. The original PDF appearance is never parsed
// as instructions or modified for an untouched field.
void markListSelection(fz_context *ctx, pdf_document *doc, pdf_obj *widget, const QSet<int> &selected)
{
    if (selected.isEmpty()) return;
    auto *ap = get(ctx, widget, "AP");
    auto *stream = get(ctx, ap, "N");
    if (!MU(pdf_is_stream(ctx, stream))) return;
    auto *buf = MU(pdf_load_stream(ctx, stream));
    const auto cleanup = qScopeGuard([&] { fz_drop_buffer(ctx, buf); });
    unsigned char *data{};
    const auto size = MU(fz_buffer_storage(ctx, buf, &data));
    if (size > 4u * 1024 * 1024) return;
    QByteArray contents(reinterpret_cast<const char *>(data), qsizetype(size));
    const auto at = contents.indexOf("BT\n");
    if (at < 0) return;
    static const QRegularExpression origin(QStringLiteral("\\n([\\d.]+) ([\\d.]+) Td\\n0 -([\\d.]+) Td\\n"));
    const auto match = origin.match(QString::fromLatin1(contents.left(at + 200)));
    if (!match.hasMatch()) return;
    const double top = match.captured(2).toDouble(), step = match.captured(3).toDouble();
    auto *bbox = get(ctx, stream, "BBox");
    const auto bounds = MU(pdf_to_rect(ctx, bbox));
    if (step <= 0 || !(bounds.x1 > bounds.x0)) return;
    auto *first = get(ctx, widget, "TI");
    const int initial = MU(pdf_to_int(ctx, first));
    QByteArray marks("q .35 .68 .87 rg\n");
    for (int index : selected) {
        const auto y = top - (index - initial + 1) * step - .18 * step;
        if (index < initial || y > bounds.y1 || y + step < bounds.y0) continue;
        marks += "0 " + QByteArray::number(y, 'f', 3) + ' ' + QByteArray::number(bounds.x1, 'f', 3) + ' '
                 + QByteArray::number(step, 'f', 3) + " re f\n";
    }
    contents.insert(at, marks + "Q\n");
    auto *changed = MU(fz_new_buffer_from_copied_data(ctx, reinterpret_cast<const unsigned char *>(contents.constData()), contents.size()));
    const auto release = qScopeGuard([&] { fz_drop_buffer(ctx, changed); });
    MU(pdf_update_stream(ctx, doc, stream, changed, 0));
}

void describeReview(fz_context *ctx, pdf_obj *item, QVariantMap &out)
{
    auto *appearance = get(ctx, item, "AP");
    auto *normal = get(ctx, appearance, "N");
    auto *popup = get(ctx, item, "Popup");
    auto *reply = get(ctx, item, "IRT");
    auto *attachment = get(ctx, item, "FS");
    auto *flags = get(ctx, item, "F");
    auto *opacity = get(ctx, item, "CA");
    out.insert(QStringLiteral("flags"), MU(pdf_to_int(ctx, flags)));
    out.insert(QStringLiteral("opacity"), opacity ? MU(pdf_to_real(ctx, opacity)) : 1.0f);
    out.insert(QStringLiteral("color"), numericArray(ctx, get(ctx, item, "C"), 4));
    out.insert(QStringLiteral("fill"), numericArray(ctx, get(ctx, item, "IC"), 4));
    out.insert(QStringLiteral("rawRect"), numericArray(ctx, get(ctx, item, "Rect"), 4));
    out.insert(QStringLiteral("quadPoints"), numericArray(ctx, get(ctx, item, "QuadPoints"), 131072));
    out.insert(QStringLiteral("vertices"), numericArray(ctx, get(ctx, item, "Vertices"), 131072));
    auto *strokes = get(ctx, item, "InkList");
    QVariantList ink;
    const int count = qMin(4096, MU(pdf_array_len(ctx, strokes)));
    int room = 262144;
    for (int j = 0; j < count && room > 0; ++j) {
        auto *stroke = MU(pdf_array_get(ctx, strokes, j));
        auto points = numericArray(ctx, stroke, room);
        room -= int(points.size());
        ink.append(QVariant(points));
    }
    if (!ink.isEmpty()) out.insert(QStringLiteral("ink"), ink);
    out.insert(QStringLiteral("icon"), name(ctx, item, "Name"));
    out.insert(QStringLiteral("intent"), name(ctx, item, "IT"));
    out.insert(QStringLiteral("state"), text(ctx, item, "State"));
    out.insert(QStringLiteral("stateModel"), text(ctx, item, "StateModel"));
    out.insert(QStringLiteral("richText"), text(ctx, item, "RC"));
    out.insert(QStringLiteral("hasAppearance"), normal != nullptr);
    out.insert(QStringLiteral("appearance"), ref(ctx, normal));
    out.insert(QStringLiteral("appearanceState"), name(ctx, item, "AS"));
    out.insert(QStringLiteral("replyType"), name(ctx, item, "RT"));
    out.insert(QStringLiteral("replyAuthor"), text(ctx, reply, "T"));
    out.insert(QStringLiteral("replyId"), text(ctx, reply, "NM"));
    out.insert(QStringLiteral("replyExcerpt"), text(ctx, reply, "Contents").left(300));
    out.insert(QStringLiteral("popup"), ref(ctx, popup));
    out.insert(QStringLiteral("parent"), ref(ctx, get(ctx, item, "Parent")));
    out.insert(QStringLiteral("optionalContent"), ref(ctx, get(ctx, item, "OC")));
    out.insert(QStringLiteral("fileSpec"), ref(ctx, attachment));
    auto filename = text(ctx, attachment, "UF");
    if (filename.isEmpty()) filename = text(ctx, attachment, "F");
    out.insert(QStringLiteral("attachment"), filename);
    out.insert(QStringLiteral("action"), name(ctx, get(ctx, item, "A"), "S"));
}

QString restorePdfiumReviews(fz_context *ctx, const QString &original, const QString &written, const QString &password)
{
    auto *before = openReview(ctx, original, password);
    const auto dropBefore = qScopeGuard([&] { pdf_drop_document(ctx, before); });
    auto *after = openReview(ctx, written, password);
    const auto dropAfter = qScopeGuard([&] { pdf_drop_document(ctx, after); });
    Restore restore{ctx, after};
    const auto count = MU(pdf_count_pages(ctx, before));
    if (count != MU(pdf_count_pages(ctx, after))) throw uiTr("页面数量已变化");
    for (int i = 0; i < count; ++i) {
        auto *source = get(ctx, MU(pdf_lookup_page_obj(ctx, before, i)), "Annots");
        auto *target = get(ctx, MU(pdf_lookup_page_obj(ctx, after, i)), "Annots");
        const auto n = MU(pdf_array_len(ctx, source));
        if (n != MU(pdf_array_len(ctx, target))) throw uiTr("原始批注或表单数量发生变化");
        for (int j = 0; j < n; ++j) {
            auto *obj = MU(pdf_array_get(ctx, source, j));
            if (!obj || name(ctx, obj, "Subtype") == u"Widget") continue;
            auto *dest = MU(pdf_array_get(ctx, target, j));
            if (ref(ctx, obj) != ref(ctx, dest) || name(ctx, obj, "Subtype") != name(ctx, dest, "Subtype"))
                throw uiTr("原始批注编号或类型发生变化");
            if (!ref(ctx, obj) && dictionaryBytes(ctx, obj) != dictionaryBytes(ctx, dest)) {
                auto *copy = restore.bind(obj, 0);
                const auto dropCopy = qScopeGuard([&] { pdf_drop_obj(ctx, copy); });
                MU(pdf_array_put(ctx, target, j, copy));
                restore.changed = true;
            }
            restore.resource(obj, 0);
        }
    }
    if (!restore.changed) return written;
    if (!MU(pdf_can_be_saved_incrementally(ctx, after))) throw uiTr("副本无法增量还原批注");
    const auto path = written + QStringLiteral(".review.pdf");
    const auto bytes = path.toUtf8();
    pdf_write_options options = pdf_default_write_options;
    options.do_incremental = 1;
    options.do_encrypt = PDF_ENCRYPT_KEEP;
    options.do_appearance = 0;
    MU(pdf_save_document(ctx, after, bytes.constData(), &options));
    return path;
}

void preserveReviews(fz_context *ctx, const QString &original, const QString &written, const QString &password,
                     const QSet<int> &pages, const QString &owner, const QSet<QString> &managed, QByteArrayView mapping)
{
    if (pages.isEmpty()) return;
    auto *before = openReview(ctx, original, password, mapping);
    const auto releaseBefore = qScopeGuard([&] { pdf_drop_document(ctx, before); });
    auto *after = openReview(ctx, written, password);
    const auto releaseAfter = qScopeGuard([&] { pdf_drop_document(ctx, after); });
    ReviewGuard guard{ctx, owner, managed};
    QSet<int> oldRefs, newRefs, parents;
    for (int page : pages) {
        const auto left = guard.reviews(before, page, oldRefs);
        const auto right = guard.reviews(after, page, newRefs);
        if (left.size() != right.size()) throw uiTr("第 %1 页原批注数量变化，未替换文件").arg(page + 1);
        for (int k = 0; k < left.size(); ++k) {
            auto *item = left.at(k);
            if (!guard.sameObject(item, right.at(k), 0))
                throw uiTr("第 %1 页批注 #%2 的内容、外观或关联资源发生变化，未替换文件")
                    .arg(page + 1).arg(ref(ctx, item));
            for (const auto key : {"IRT", "Parent", "Popup"}) {
                const int target = ref(ctx, get(ctx, item, key));
                if (target) parents.insert(target);
            }
        }
    }
    for (int id : std::as_const(parents))
        if (oldRefs.contains(id) && !newRefs.contains(id))
            throw uiTr("批注 #%1 仍被第三方回复或弹窗引用，已停止删除").arg(id);
}
} // namespace mread::nativepdf
#endif
