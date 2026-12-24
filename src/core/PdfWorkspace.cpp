#include "PdfWorkspace.h"
#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef MOREAD_HAS_MUPDF
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#endif

namespace mread {
#ifdef MOREAD_HAS_MUPDF
namespace {
// MuPDF uses longjmp. Each boundary below encloses one C call only, so no
// QString, vector or other non-trivial C++ lifetime is crossed by a jump.
template<typename F>
auto invoke(fz_context *ctx, F call)
{
    using R = std::invoke_result_t<F>;
    static_assert(std::is_trivially_destructible_v<F>);
    if constexpr (std::is_void_v<R>) {
        fz_try(ctx) { call(); }
        fz_catch(ctx) { int code; throw QString::fromUtf8(fz_convert_error(ctx, &code)); }
    } else {
        static_assert(std::is_trivially_copyable_v<R>);
        R result{};
        fz_var(result);
        fz_try(ctx) { result = call(); }
        fz_catch(ctx) { int code; throw QString::fromUtf8(fz_convert_error(ctx, &code)); }
        return result;
    }
}
#define MU(expr) invoke(ctx, [&] { return (expr); })

QString stringOf(const char *s) { return s ? QString::fromUtf8(s) : QString(); }

struct PageBox {
    float x, y, w, h;
    explicit PageBox(fz_rect r) : x(r.x0), y(r.y0), w(r.x1 - r.x0), h(r.y1 - r.y0)
    {
        if (!(w > 0 && h > 0 && std::isfinite(w) && std::isfinite(h)))
            throw QStringLiteral("PDF 页面的尺寸无效");
    }
    fz_point point(const QPointF &p) const
    {
        return {x + w * float(qBound(0.0, p.x(), 1.0)), y + h * float(qBound(0.0, p.y(), 1.0))};
    }
    fz_rect rect(const QRectF &r) const
    {
        const auto a = point(r.topLeft()), b = point(r.bottomRight());
        return {a.x, a.y, b.x, b.y};
    }
    QRectF relative(fz_rect r) const
    {
        return QRectF((r.x0 - x) / w, (r.y0 - y) / h, (r.x1 - r.x0) / w, (r.y1 - r.y0) / h)
            .intersected(QRectF(0, 0, 1, 1));
    }
};

QString kindLabel(const QString &type)
{
    static const QMap<QString, QString> labels = {
        {QStringLiteral("Highlight"), QStringLiteral("高亮")}, {QStringLiteral("Underline"), QStringLiteral("下划线")},
        {QStringLiteral("StrikeOut"), QStringLiteral("删除线")}, {QStringLiteral("Squiggly"), QStringLiteral("波浪线")},
        {QStringLiteral("Text"), QStringLiteral("便笺")}, {QStringLiteral("FreeText"), QStringLiteral("文本框")},
        {QStringLiteral("Ink"), QStringLiteral("手绘")}, {QStringLiteral("Square"), QStringLiteral("矩形")},
        {QStringLiteral("Circle"), QStringLiteral("圆形")}, {QStringLiteral("Line"), QStringLiteral("直线")},
        {QStringLiteral("Stamp"), QStringLiteral("印章")}, {QStringLiteral("FileAttachment"), QStringLiteral("附件")}
    };
    return labels.value(type, type);
}

struct Edit {
    int page, number;
    QString value;
};
} // namespace

struct PdfWorkspace::Impl {
    fz_context *ctx = nullptr;
    pdf_document *doc = nullptr;
    struct Display {
        int page;
        fz_display_list *list;
        fz_rect bounds;
    };
    QList<Display> displays;
    QString path, password, owner, bookId;
    qint64 fileSize = 0, modified = 0;
    int pages = 0, scanned = 0, unreadable = 0;
    bool signedPdf = false, canAnnotate = false, canFill = false, dirty = false;
    QMap<int, QVariantList> notes, widgets;
    QSet<int> ownPages;
    QSet<QString> managed;
    QList<Edit> edits;
    QVariantMap info;
    QVariantList layerList;

    void clearDisplays()
    {
        for (auto item : std::as_const(displays))
            fz_drop_display_list(ctx, item.list);
        displays.clear();
    }
    ~Impl()
    {
        clearDisplays();
        if (doc) pdf_drop_document(ctx, doc);
        if (ctx) fz_drop_context(ctx);
    }

    pdf_obj *get(pdf_obj *obj, const char *key) const { return MU(pdf_dict_gets(ctx, obj, key)); }
    QString text(pdf_obj *obj, const char *key) const
    {
        auto *v = get(obj, key);
        return v ? stringOf(MU(pdf_to_text_string(ctx, v))) : QString();
    }
    QString name(pdf_obj *obj, const char *key) const
    {
        auto *v = get(obj, key);
        return v ? stringOf(MU(pdf_to_name(ctx, v))) : QString();
    }
    int number(pdf_obj *obj) const { return MU(pdf_to_num(ctx, obj)); }
    fz_rect bounds(pdf_page *page) const { return MU(fz_bound_page(ctx, reinterpret_cast<fz_page *>(page))); }

    void load(const QString &source, const QString &pass, const QString &id)
    {
        path = source;
        password = pass;
        bookId = id;
        owner = QStringLiteral("MoRead/") + id + QLatin1Char('/');
        QFileInfo stat(path);
        fileSize = stat.size();
        modified = stat.lastModified().toMSecsSinceEpoch();
        ctx = fz_new_context(nullptr, nullptr, 48u << 20);
        if (!ctx) throw QStringLiteral("无法初始化 PDF 引擎");
        const auto filename = source.toUtf8(), secret = pass.toUtf8();
        doc = MU(pdf_open_document(ctx, filename.constData()));
        if (MU(pdf_needs_password(ctx, doc)) && !MU(pdf_authenticate_password(ctx, doc, secret.constData())))
            throw QStringLiteral("PDF 密码不正确");
        pages = MU(pdf_count_pages(ctx, doc));
        if (pages <= 0) throw QStringLiteral("PDF 没有可读页面");
        canAnnotate = MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_ANNOTATE));
        canFill = MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_FORM));
        info.insert(QStringLiteral("pageCount"), pages);
        info.insert(QStringLiteral("fileSize"), fileSize);
        info.insert(QStringLiteral("filePath"), source);
        info.insert(QStringLiteral("canAnnotate"), canAnnotate);
        info.insert(QStringLiteral("canFill"), canFill);
        info.insert(QStringLiteral("canCopy"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_COPY))));
        info.insert(QStringLiteral("objects"), MU(pdf_count_objects(ctx, doc)));
        const int version = MU(pdf_version(ctx, doc));
        info.insert(QStringLiteral("version"), QStringLiteral("PDF %1.%2").arg(version / 10).arg(version % 10));
        auto *trailer = MU(pdf_trailer(ctx, doc));
        auto *data = get(trailer, "Info");
        for (const auto key : {"Title", "Author", "Subject", "Keywords", "Creator", "Producer", "CreationDate", "ModDate"})
            info.insert(QString::fromLatin1(key), text(data, key));
        info.insert(QStringLiteral("encrypted"), get(trailer, "Encrypt") != nullptr);
        auto *catalog = get(trailer, "Root");
        auto *form = get(catalog, "AcroForm");
        signedPdf = get(get(catalog, "Perms"), "DocMDP") != nullptr;
        if (form)
            inspectSignatures(get(form, "Fields"), 0);
        const int count = MU(pdf_count_layers(ctx, doc));
        for (int i = 0; i < count; ++i) {
            layerList.append(QVariantMap{
                {QStringLiteral("name"), stringOf(MU(pdf_layer_name(ctx, doc, i)))},
                {QStringLiteral("enabled"), bool(MU(pdf_layer_is_enabled(ctx, doc, i)))}});
        }
    }

    QSet<int> signatureNodes;
    void inspectSignatures(pdf_obj *array, int depth)
    {
        if (!array || depth > 48) return;
        const int size = MU(pdf_array_len(ctx, array));
        for (int i = 0; i < size; ++i) {
            auto *obj = MU(pdf_array_get(ctx, array, i));
            int ref = number(obj);
            if (ref && signatureNodes.contains(ref)) continue;
            if (ref) signatureNodes.insert(ref);
            if (name(obj, "FT") == QStringLiteral("Sig") && get(obj, "V"))
                signedPdf = true;
            inspectSignatures(get(obj, "Kids"), depth + 1);
        }
    }

    bool manages(const QString &tag) const
    {
        return tag.startsWith(owner) && managed.contains(tag.mid(owner.size()));
    }

    bool ours(pdf_annot *a) const
    {
        auto *obj = MU(pdf_annot_obj(ctx, a));
        return manages(text(obj, "NM"));
    }
    QVariantMap annotation(pdf_annot *a, int page, const PageBox &box) const
    {
        const auto type = MU(pdf_annot_type(ctx, a));
        auto *obj = MU(pdf_annot_obj(ctx, a));
        const auto kind = stringOf(MU(pdf_string_from_annot_type(ctx, type)));
        const auto rect = box.relative(MU(pdf_bound_annot(ctx, a)));
        const QString tag = text(obj, "NM");
        const auto flags = MU(pdf_annot_flags(ctx, a));
        QVariantList lines;
        if (MU(pdf_annot_has_quad_points(ctx, a))) {
            const int count = qMin(4096, MU(pdf_annot_quad_point_count(ctx, a)));
            for (int i = 0; i < count; ++i) {
                const auto quad = MU(pdf_annot_quad_point(ctx, a, i));
                const auto line = box.relative(fz_rect_from_quad(quad));
                if (!line.isEmpty()) lines.append(line);
            }
        }
        return {{QStringLiteral("id"), tag}, {QStringLiteral("number"), number(obj)},
                {QStringLiteral("page"), page}, {QStringLiteral("rect"), rect},
                {QStringLiteral("regions"), lines}, {QStringLiteral("created"), text(obj, "CreationDate")},
                {QStringLiteral("hidden"), bool(flags & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_INVISIBLE))},
                {QStringLiteral("replyTo"), number(get(obj, "IRT"))},
                {QStringLiteral("type"), kind}, {QStringLiteral("label"), kindLabel(kind)},
                {QStringLiteral("author"), text(obj, "T")}, {QStringLiteral("note"), text(obj, "Contents")},
                {QStringLiteral("modified"), text(obj, "M")}, {QStringLiteral("subject"), text(obj, "Subj")}};
    }

    QVariantMap field(pdf_annot *widget, int page, const PageBox &box)
    {
        auto *obj = MU(pdf_annot_obj(ctx, widget));
        const auto type = MU(pdf_widget_type(ctx, widget));
        const auto rect = box.relative(MU(pdf_bound_widget(ctx, widget)));
        QString label = stringOf(MU(pdf_annot_field_label(ctx, widget)));
        if (label.isEmpty()) label = text(obj, "T");
        if (label.isEmpty()) label = QStringLiteral("字段 %1").arg(number(obj));
        bool readOnly = !canFill || MU(pdf_widget_is_readonly(ctx, widget));
        QString kind = QStringLiteral("other");
        QVariantMap entry = {{QStringLiteral("page"), page}, {QStringLiteral("number"), number(obj)},
                             {QStringLiteral("name"), label}, {QStringLiteral("rect"), rect}};
        const auto appearance = MU(pdf_annot_flags(ctx, widget));
        entry.insert(QStringLiteral("hidden"), bool(appearance & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_INVISIBLE)));
        if (type == PDF_WIDGET_TYPE_SIGNATURE) {
            kind = QStringLiteral("signature");
            auto *signature = MU(pdf_dict_gets_inheritable(ctx, obj, "V"));
            if (signature) signedPdf = true;
            entry.insert(QStringLiteral("signed"), bool(signature));
            entry.insert(QStringLiteral("signer"), text(signature, "Name"));
            entry.insert(QStringLiteral("time"), text(signature, "M"));
            entry.insert(QStringLiteral("reason"), text(signature, "Reason"));
            entry.insert(QStringLiteral("place"), text(signature, "Location"));
            entry.insert(QStringLiteral("subFilter"), name(signature, "SubFilter"));
            entry.insert(QStringLiteral("contact"), text(signature, "ContactInfo"));
            auto *ranges = get(signature, "ByteRange");
            const int count = qMin(32, MU(pdf_array_len(ctx, ranges)));
            QStringList spans;
            for (int i = 0; i + 1 < count; i += 2) {
                auto *offset = MU(pdf_array_get(ctx, ranges, i));
                auto *length = MU(pdf_array_get(ctx, ranges, i + 1));
                spans << QStringLiteral("%1 + %2 B").arg(MU(pdf_to_int64(ctx, offset))).arg(MU(pdf_to_int64(ctx, length)));
            }
            entry.insert(QStringLiteral("byteRanges"), spans);
            readOnly = true;
        } else if (type == PDF_WIDGET_TYPE_TEXT) {
            kind = QStringLiteral("text");
            entry.insert(QStringLiteral("limit"), MU(pdf_text_widget_max_len(ctx, widget)));
            const int flags = MU(pdf_annot_field_flags(ctx, widget));
            entry.insert(QStringLiteral("multiline"), (flags & (1 << 12)) != 0);
            if ((flags & (1 << 13)) || (flags & (1 << 20))) {
                readOnly = true;
                kind = QStringLiteral("private");
            }
        } else if (type == PDF_WIDGET_TYPE_CHECKBOX || type == PDF_WIDGET_TYPE_RADIOBUTTON) {
            kind = type == PDF_WIDGET_TYPE_CHECKBOX ? QStringLiteral("check") : QStringLiteral("radio");
            auto *on = MU(pdf_button_field_on_state(ctx, obj));
            entry.insert(QStringLiteral("on"), on ? stringOf(MU(pdf_to_name(ctx, on))) : QStringLiteral("Yes"));
            entry.insert(QStringLiteral("checked"), !name(obj, "AS").isEmpty() && name(obj, "AS") != QStringLiteral("Off"));
        } else if (type == PDF_WIDGET_TYPE_COMBOBOX || type == PDF_WIDGET_TYPE_LISTBOX) {
            kind = QStringLiteral("choice");
            const int count = MU(pdf_choice_widget_options(ctx, widget, 0, nullptr));
            if (count > 0 && count <= 10000) {
                std::vector<const char *> options(count);
                MU(pdf_choice_widget_options(ctx, widget, 0, options.data()));
                QStringList labels, values;
                for (auto s : options) labels.append(stringOf(s));
                MU(pdf_choice_widget_options(ctx, widget, 1, options.data()));
                for (auto s : options) values.append(stringOf(s));
                entry.insert(QStringLiteral("choices"), labels);
                entry.insert(QStringLiteral("values"), values);
            } else {
                readOnly = true;
            }
            if (MU(pdf_choice_widget_is_multiselect(ctx, widget))) readOnly = true;
        } else {
            readOnly = true;
        }
        if (type != PDF_WIDGET_TYPE_SIGNATURE && kind != QStringLiteral("private"))
            entry.insert(QStringLiteral("value"), stringOf(MU(pdf_annot_field_value(ctx, widget))));
        entry.insert(QStringLiteral("kind"), kind);
        entry.insert(QStringLiteral("readOnly"), readOnly || number(obj) < 1);
        return entry;
    }

    void readPage(int i)
    {
        auto *obj = MU(pdf_lookup_page_obj(ctx, doc, i));
        auto *array = get(obj, "Annots");
        if (!array || MU(pdf_array_len(ctx, array)) == 0) return;
        auto *page = MU(pdf_load_page(ctx, doc, i));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(page)); });
        const PageBox box(bounds(page));
        QVariantList pageNotes, pageFields;
        for (auto *a = MU(pdf_first_annot(ctx, page)); a; a = MU(pdf_next_annot(ctx, a))) {
            if (ours(a)) {
                ownPages.insert(i);
                continue;
            }
            pageNotes.append(annotation(a, i, box));
        }
        for (auto *a = MU(pdf_first_widget(ctx, page)); a; a = MU(pdf_next_widget(ctx, a)))
            pageFields.append(field(a, i, box));
        if (!pageNotes.isEmpty()) notes.insert(i, pageNotes);
        if (!pageFields.isEmpty()) widgets.insert(i, pageFields);
    }

    void edit(const Edit &change)
    {
        auto *page = MU(pdf_load_page(ctx, doc, change.page));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(page)); });
        for (auto *w = MU(pdf_first_widget(ctx, page)); w; w = MU(pdf_next_widget(ctx, w))) {
            auto *obj = MU(pdf_annot_obj(ctx, w));
            if (number(obj) != change.number) continue;
            const auto data = field(w, change.page, PageBox(bounds(page)));
            if (data.value(QStringLiteral("readOnly")).toBool()) throw QStringLiteral("此字段为只读");
            const auto type = data.value(QStringLiteral("kind")).toString();
            const auto &v = change.value;
            const int limit = data.value(QStringLiteral("limit")).toInt();
            if ((limit > 0 && v.toUcs4().size() > limit) || v.size() > 262144 || v.contains(QChar::Null))
                throw QStringLiteral("表单内容超过字段限制或含无效字符");
            if (type == QStringLiteral("choice") && !data.value(QStringLiteral("values")).toStringList().contains(v))
                throw QStringLiteral("请选择列表中的值");
            if ((type == QStringLiteral("check") || type == QStringLiteral("radio")) &&
                v != data.value(QStringLiteral("on")).toString() && !(v == QStringLiteral("Off") && type == QStringLiteral("check")))
                throw QStringLiteral("无效的表单选项");
            const auto value = v.toUtf8();
            // Do not execute document-provided scripts or submit form actions.
            if (!MU(pdf_set_annot_field_value(ctx, doc, w, value.constData(), 1)))
                throw QStringLiteral("表单拒绝此值");
            MU(pdf_update_page(ctx, page));
            return;
        }
        throw QStringLiteral("无法定位表单字段");
    }

    Display display(int i)
    {
        for (int k = 0; k < displays.size(); ++k) {
            if (displays.at(k).page != i) continue;
            displays.move(k, 0);
            return displays.first();
        }
        auto *page = MU(pdf_load_page(ctx, doc, i));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(page)); });
        const auto box = bounds(page);
        auto *list = MU(fz_new_display_list(ctx, box));
        auto discard = qScopeGuard([&] { fz_drop_display_list(ctx, list); });
        auto *dev = MU(fz_new_list_device(ctx, list));
        const auto close = qScopeGuard([&] { fz_drop_device(ctx, dev); });
        const fz_matrix identity{1, 0, 0, 1, 0, 0};
        MU(pdf_run_page_contents(ctx, page, dev, identity, nullptr));
        for (auto *a = MU(pdf_first_annot(ctx, page)); a; a = MU(pdf_next_annot(ctx, a))) {
            // The live SQLite overlay replaces this book's saved appearance.
            if (!ours(a))
                MU(pdf_run_annot(ctx, a, dev, identity, nullptr));
        }
        MU(pdf_run_page_widgets(ctx, page, dev, identity, nullptr));
        MU(fz_close_device(ctx, dev));
        displays.prepend({i, list, box});
        discard.dismiss();
        while (displays.size() > 3) fz_drop_display_list(ctx, displays.takeLast().list);
        return displays.first();
    }

    QImage render(int i, QSize size, int rotation, QRect clip)
    {
        auto cached = display(i);
        const auto r = fz_rotate(float(rotation));
        const auto box = fz_transform_rect(cached.bounds, r);
        const PageBox valid(box);
        const auto zero = fz_concat(r, fz_translate(-valid.x, -valid.y));
        const auto ctm = fz_concat(zero, fz_scale(size.width() / valid.w, size.height() / valid.h));
        QImage image(clip.size(), QImage::Format_RGBA8888_Premultiplied);
        if (image.isNull()) return {};
        image.fill(Qt::white);
        const fz_irect target{clip.x(), clip.y(), clip.x() + clip.width(), clip.y() + clip.height()};
        auto *rgb = MU(fz_device_rgb(ctx));
        auto *pixels = image.bits();
        auto *pixmap = MU(fz_new_pixmap_with_bbox_and_data(ctx, rgb, target, nullptr, 1, pixels));
        const auto drop = qScopeGuard([&] { fz_drop_pixmap(ctx, pixmap); });
        const fz_matrix identity{1, 0, 0, 1, 0, 0};
        auto *dev = MU(fz_new_draw_device(ctx, identity, pixmap));
        const auto close = qScopeGuard([&] { fz_drop_device(ctx, dev); });
        const auto scissor = fz_rect_from_irect(target);
        MU(fz_run_display_list(ctx, cached.list, dev, ctm, scissor, nullptr));
        MU(fz_close_device(ctx, dev));
        return image;
    }

    void writeOne(pdf_page *page, const PageBox &box, const AnnotationRecord &a, pdf_annot *existing)
    {
        const bool note = a.type == QStringLiteral("note");
        const auto type = a.isInk() ? PDF_ANNOT_INK
                          : note ? PDF_ANNOT_TEXT
                          : a.type == QStringLiteral("underline") ? PDF_ANNOT_UNDERLINE
                          : a.hasRects() ? PDF_ANNOT_HIGHLIGHT : PDF_ANNOT_SQUARE;
        if (existing && MU(pdf_annot_type(ctx, existing)) != type) {
            MU(pdf_delete_annot(ctx, page, existing));
            existing = nullptr;
        }
        auto *annot = existing ? existing : MU(pdf_create_annot(ctx, page, type));
        const auto drop = qScopeGuard([&] { if (!existing) pdf_drop_annot(ctx, annot); });
        auto *obj = MU(pdf_annot_obj(ctx, annot));
        const auto id = (owner + a.id).toUtf8();
        const auto contents = a.note.toUtf8();
        const auto subject = a.text.left(4096).toUtf8();
        MU(pdf_dict_put_text_string(ctx, obj, PDF_NAME(NM), id.constData()));
        MU(pdf_dict_put_text_string(ctx, obj, PDF_NAME(Subj), subject.constData()));
        MU(pdf_set_annot_author(ctx, annot, "MoRead"));
        MU(pdf_set_annot_contents(ctx, annot, contents.constData()));
        if (a.createdAt > 0) MU(pdf_set_annot_creation_date(ctx, annot, a.createdAt / 1000));
        const auto now = QDateTime::currentSecsSinceEpoch();
        MU(pdf_set_annot_modification_date(ctx, annot, now));
        const int flags = MU(pdf_annot_flags(ctx, annot)) | PDF_ANNOT_IS_PRINT;
        MU(pdf_set_annot_flags(ctx, annot, flags));
        const QColor c = a.color == QStringLiteral("pink") ? QColor(249, 119, 156)
                       : a.color == QStringLiteral("green") ? QColor(99, 194, 139)
                       : a.color == QStringLiteral("blue") ? QColor(87, 155, 238)
                       : a.color == QStringLiteral("red") ? QColor(200, 57, 57)
                       : a.color == QStringLiteral("black") ? QColor(35, 38, 42) : QColor(255, 213, 67);
        const float color[] = {float(c.redF()), float(c.greenF()), float(c.blueF())};
        MU(pdf_set_annot_color(ctx, annot, 3, color));
        if (type == PDF_ANNOT_INK) {
            std::vector<fz_point> points;
            points.reserve(a.points.size());
            for (const QPointF &pt : a.points) points.push_back(box.point(pt));
            const int count = int(points.size());
            MU(pdf_set_annot_ink_list(ctx, annot, 1, &count, points.data()));
            const float width = qBound(0.3f, float(a.stroke * box.w), 150.0f);
            MU(pdf_set_annot_border_width(ctx, annot, width));
        } else if (type == PDF_ANNOT_SQUARE || type == PDF_ANNOT_TEXT) {
            auto rect = box.rect({a.x, a.y, a.w, a.h});
            if (type == PDF_ANNOT_TEXT) {
                rect.x0 = qMax(box.x, qMin(rect.x0, box.x + box.w - 18));
                rect.y0 = qMax(box.y, qMin(rect.y0, box.y + box.h - 18));
                rect.x1 = rect.x0 + 18;
                rect.y1 = rect.y0 + 18;
            } else {
                MU(pdf_set_annot_border_width(ctx, annot, 1.6f));
            }
            MU(pdf_set_annot_rect(ctx, annot, rect));
        } else {
            std::vector<fz_quad> quads;
            for (auto line : a.rects) {
                const auto r = box.rect(line);
                quads.push_back(fz_make_quad(r.x0, r.y0, r.x1, r.y0, r.x0, r.y1, r.x1, r.y1));
            }
            if (quads.empty()) throw QStringLiteral("缺少文字位置，未写入 PDF");
            MU(pdf_set_annot_quad_points(ctx, annot, int(quads.size()), quads.data()));
            if (type == PDF_ANNOT_HIGHLIGHT) MU(pdf_set_annot_opacity(ctx, annot, 0.65f));
        }
        MU(pdf_update_annot(ctx, annot));
    }

    void write(const QString &out, const QList<AnnotationRecord> &records, const QSet<int> &previousPages)
    {
        if (!canAnnotate && (!records.empty() || !previousPages.empty()))
            throw QStringLiteral("这份 PDF 不允许写入批注");
        QMap<int, QMap<QString, const AnnotationRecord *>> groups;
        for (int i : previousPages) groups.insert(i, {});
        for (const auto &a : records) {
            if (a.page < 0 || a.page >= pages || a.id.isEmpty()) throw QStringLiteral("有标注缺少有效的 PDF 页码");
            groups[a.page].insert(owner + a.id, &a);
        }
        for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
            auto *page = MU(pdf_load_page(ctx, doc, it.key()));
            const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(page)); });
            const PageBox box(bounds(page));
            QMap<QString, pdf_annot *> kept;
            for (auto *a = MU(pdf_first_annot(ctx, page)); a;) {
                auto *next = MU(pdf_next_annot(ctx, a));
                auto *obj = MU(pdf_annot_obj(ctx, a));
                const auto id = text(obj, "NM");
                if (manages(id) || it->contains(id)) {
                    if (it->contains(id) && !kept.contains(id)) kept.insert(id, a);
                    else MU(pdf_delete_annot(ctx, page, a));
                }
                a = next;
            }
            for (auto a = it->cbegin(); a != it->cend(); ++a)
                writeOne(page, box, **a, kept.value(a.key()));
            MU(pdf_update_page(ctx, page));
        }
        pdf_write_options opts = pdf_default_write_options;
        opts.do_encrypt = PDF_ENCRYPT_KEEP;
        opts.do_compress = 1;
        const auto pathBytes = out.toUtf8();
        MU(pdf_save_document(ctx, doc, pathBytes.constData(), &opts));
    }
};

bool PdfWorkspace::open(const QString &path, const QString &password, const QString &bookId, QString *error,
                        const QSet<QString> &managed)
{
    try {
        auto opened = std::make_unique<Impl>();
        opened->load(path, password, bookId);
        opened->managed = managed;
        d = std::move(opened);
        scan(5);
        return true;
    } catch (const QString &e) {
        if (error) *error = e;
        return false;
    }
}

bool PdfWorkspace::available() const { return bool(d); }
bool PdfWorkspace::sourceUnchanged() const
{
    if (!d) return false;
    QFileInfo info(d->path);
    return info.isFile() && d->fileSize == info.size() && d->modified == info.lastModified().toMSecsSinceEpoch();
}
bool PdfWorkspace::scan(int milliseconds)
{
    if (!d) return true;
    QElapsedTimer time;
    time.start();
    while (d->scanned < d->pages) {
        try {
            d->readPage(d->scanned);
        } catch (const QString &) {
            ++d->unreadable;
        }
        ++d->scanned;
        if (milliseconds > 0 && time.elapsed() >= milliseconds) break;
    }
    return d->scanned >= d->pages;
}
QVariantMap PdfWorkspace::properties() const
{
    if (!d) return {};
    auto info = d->info;
    info.insert(QStringLiteral("signed"), d->signedPdf);
    info.insert(QStringLiteral("scanned"), d->scanned);
    info.insert(QStringLiteral("unreadable"), d->unreadable);
    info.insert(QStringLiteral("changed"), d->dirty);
    return info;
}
QVariantList PdfWorkspace::objects(int page) const
{
    QVariantList list;
    if (!d || page < 0 || page >= d->pages) return list;
    auto *ctx = d->ctx;
    try {
        auto *p = MU(pdf_load_page(ctx, d->doc, page));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(p)); });
        const PageBox box(d->bounds(p));
        auto *pageObj = MU(pdf_lookup_page_obj(ctx, d->doc, page));
        list.append(QVariantMap{{QStringLiteral("label"), QStringLiteral("页面 · %1 × %2 pt").arg(box.w, 0, 'f', 1).arg(box.h, 0, 'f', 1)},
                                {QStringLiteral("detail"), QStringLiteral("对象 %1").arg(d->number(pageObj))}});
        auto *resources = MU(pdf_page_resources(ctx, p));
        for (auto key : {"Font", "XObject", "ExtGState", "Shading", "Pattern", "ColorSpace", "Properties"}) {
            auto *dict = d->get(resources, key);
            const auto count = MU(pdf_dict_len(ctx, dict));
            for (int i = 0; i < count; ++i) {
                auto *obj = MU(pdf_dict_get_val(ctx, dict, i));
                auto *dictKey = MU(pdf_dict_get_key(ctx, dict, i));
                QString label = QString::fromLatin1(key) + QStringLiteral(" · ") + stringOf(MU(pdf_to_name(ctx, dictKey)));
                QStringList detail;
                if (d->number(obj)) detail.append(QStringLiteral("#%1").arg(d->number(obj)));
                auto subtype = d->name(obj, "Subtype");
                if (!subtype.isEmpty()) detail.append(subtype);
                auto font = d->name(obj, "BaseFont");
                if (!font.isEmpty()) detail.append(font);
                if (subtype == QStringLiteral("Image")) {
                    auto *w = d->get(obj, "Width"), *h = d->get(obj, "Height");
                    detail.append(QStringLiteral("%1 × %2 px").arg(MU(pdf_to_int(ctx, w))).arg(MU(pdf_to_int(ctx, h))));
                }
                list.append(QVariantMap{{QStringLiteral("label"), label}, {QStringLiteral("detail"), detail.join(QStringLiteral(" · "))}});
            }
        }
    } catch (const QString &e) {
        list.append(QVariantMap{{QStringLiteral("label"), QStringLiteral("部分对象无法读取")}, {QStringLiteral("detail"), e}});
    }
    return list;
}
QVariantList PdfWorkspace::annotations() const
{
    QVariantList result;
    if (d) for (const auto &list : std::as_const(d->notes)) result.append(list);
    return result;
}
QVariantMap PdfWorkspace::interactiveItem(int page, const QPointF &point) const
{
    if (!d || page < 0 || page >= d->pages) return {};
    for (const auto *group : {&d->widgets, &d->notes}) {
        const auto it = group->constFind(page);
        if (it == group->cend()) continue;
        // Respect the topmost visible widget and individual markup lines.
        // Blank space between two highlighted lines must remain clickable.
        for (auto v = it->crbegin(); v != it->crend(); ++v) {
            const auto item = v->toMap();
            if (item.value(QStringLiteral("hidden")).toBool() ||
                !item.value(QStringLiteral("rect")).toRectF().contains(point)) continue;
            const auto lines = item.value(QStringLiteral("regions")).toList();
            if (lines.isEmpty() || std::any_of(lines.cbegin(), lines.cend(),
                    [&](const QVariant &r) { return r.toRectF().contains(point); })) return item;
        }
    }
    return {};
}
QVariantList PdfWorkspace::fields() const
{
    QVariantList result;
    if (d) for (const auto &list : std::as_const(d->widgets)) result.append(list);
    return result;
}
QVariantList PdfWorkspace::layers() const { return d ? d->layerList : QVariantList(); }
QVariantList PdfWorkspace::edits() const
{
    QVariantList result;
    if (d) for (const auto &e : std::as_const(d->edits))
        result.append(QVariantMap{{QStringLiteral("page"), e.page}, {QStringLiteral("number"), e.number}, {QStringLiteral("value"), e.value}});
    return result;
}
bool PdfWorkspace::hasEdits() const { return d && d->dirty; }
void PdfWorkspace::markExported() { if (d) d->dirty = false; }

bool PdfWorkspace::setLayer(int index, bool enabled)
{
    if (!d || index < 0 || index >= d->layerList.size()) return false;
    auto *ctx = d->ctx;
    try {
        MU(pdf_enable_layer(ctx, d->doc, index, enabled));
        d->clearDisplays();
        auto layer = d->layerList.at(index).toMap();
        layer.insert(QStringLiteral("enabled"), enabled);
        d->layerList[index] = layer;
        return true;
    } catch (const QString &) {
        return false;
    }
}

bool PdfWorkspace::setField(int page, int number, const QString &value, QString *error)
{
    if (!d || !d->canFill || page < 0 || page >= d->pages || number <= 0) return false;
    try {
        const Edit change{page, number, value};
        d->edit(change);
        d->dirty = true;
        d->edits.removeIf([=](const Edit &old) { return old.number == number; });
        d->edits.append(change);
        d->clearDisplays();
        const auto keys = d->widgets.keys();
        for (int p : keys) d->readPage(p);
        if (!d->widgets.contains(page)) d->readPage(page);
        return true;
    } catch (const QString &e) {
        if (error) *error = e;
        return false;
    }
}
QImage PdfWorkspace::render(int page, const QSize &pagePixels, int rotation, const QRect &tile)
{
    if (!d || page < 0 || page >= d->pages || tile.isEmpty() || !QRect(QPoint(), pagePixels).contains(tile)) return {};
    try {
        return d->render(page, pagePixels, rotation, tile);
    } catch (const QString &) {
        return {};
    }
}
void PdfWorkspace::trim()
{
    if (!d) return;
    d->clearDisplays();
    fz_empty_store(d->ctx);
}

bool PdfWorkspace::writeCopy(const QString &path, const QList<AnnotationRecord> &records, QString *error) const
{
    try {
        if (!sourceUnchanged()) throw QStringLiteral("原文件已被其他程序修改，请重新打开后再保存");
        if (d->scanned < d->pages) throw QStringLiteral("正在读取原有批注，请稍后保存");
        if (d->unreadable > 0) throw QStringLiteral("有页面无法读取，已停止写入以保护原有批注");
        if (QFileInfo::exists(path) && QFileInfo(path).canonicalFilePath() == QFileInfo(d->path).canonicalFilePath())
            throw QStringLiteral("暂存路径不能与原件相同");
        // Mutate a separate native document. A failed operation cannot affect
        // the live view or consume pending form edits.
        Impl out;
        out.load(d->path, d->password, d->bookId);
        out.managed = d->managed;
        for (const auto &edit : std::as_const(d->edits)) out.edit(edit);
        out.write(path, records, d->ownPages);
        return true;
    } catch (const QString &e) {
        if (error) *error = e;
        return false;
    }
}
#undef MU
#else
struct PdfWorkspace::Impl {};
bool PdfWorkspace::open(const QString &, const QString &, const QString &, QString *error, const QSet<QString> &)
{
    if (error) *error = QStringLiteral("此构建未安装 MuPDF 组件");
    return false;
}
bool PdfWorkspace::available() const { return false; }
bool PdfWorkspace::sourceUnchanged() const { return false; }
bool PdfWorkspace::scan(int) { return true; }
QVariantMap PdfWorkspace::properties() const { return {}; }
QVariantList PdfWorkspace::objects(int) const { return {}; }
QVariantList PdfWorkspace::annotations() const { return {}; }
QVariantMap PdfWorkspace::interactiveItem(int, const QPointF &) const { return {}; }
QVariantList PdfWorkspace::fields() const { return {}; }
QVariantList PdfWorkspace::layers() const { return {}; }
bool PdfWorkspace::hasEdits() const { return false; }
QVariantList PdfWorkspace::edits() const { return {}; }
bool PdfWorkspace::setLayer(int, bool) { return false; }
bool PdfWorkspace::setField(int, int, const QString &, QString *) { return false; }
QImage PdfWorkspace::render(int, const QSize &, int, const QRect &) { return {}; }
bool PdfWorkspace::writeCopy(const QString &, const QList<AnnotationRecord> &, QString *) const { return false; }
void PdfWorkspace::markExported() {}
void PdfWorkspace::trim() {}
#endif
PdfWorkspace::PdfWorkspace() = default;
PdfWorkspace::~PdfWorkspace() = default;
} // namespace mread
