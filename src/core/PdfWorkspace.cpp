#include "core/UiText.h"
#include "PdfWorkspace.h"
#include "AnnotationColors.h"
#include "AnnotationGeometry.h"
#include "BookData.h"
#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFile>
#include <QSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef MOREAD_HAS_MUPDF
#include "MuHelpers.h"
#include "PdfApproval.h"
#include "PdfReview.h"
#include "PdfTextLayer.h"
#endif

namespace mread {
#ifdef MOREAD_HAS_MUPDF
namespace {
using nativepdf::stringOf;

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
        {QStringLiteral("Stamp"), QStringLiteral("印章")}, {QStringLiteral("FileAttachment"), QStringLiteral("附件")},
        {QStringLiteral("Polygon"), QStringLiteral("多边形")}, {QStringLiteral("PolyLine"), QStringLiteral("折线")},
        {QStringLiteral("Caret"), QStringLiteral("插入符")}, {QStringLiteral("Redact"), QStringLiteral("待涂黑")},
        {QStringLiteral("Popup"), QStringLiteral("弹出窗口")}, {QStringLiteral("Link"), QStringLiteral("链接")},
        {QStringLiteral("Sound"), QStringLiteral("声音")}, {QStringLiteral("Screen"), QStringLiteral("媒体")},
        {QStringLiteral("Watermark"), QStringLiteral("水印")}, {QStringLiteral("RichMedia"), QStringLiteral("富媒体")}
    };
    return labels.contains(type) ? translatedLabel(labels.value(type)) : type;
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
    QString path, password, owner, bookId, reviewAuthor;
    QByteArrayView mappedInput;
    qint64 fileSize = 0, modified = 0;
    int pages = 0, scanned = 0, unreadable = 0;
    bool signedPdf = false, canAnnotate = false, canFill = false, dirty = false;
    bool approvalRestricted = false;
    qint64 lastApproval = 0;
    QMap<int, QVariantList> notes, widgets;
    QSet<int> ownPages, reviewPages;
    QMap<int, QVariantList> associated;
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

    void load(const QString &source, const QString &pass, const QString &id, QByteArrayView mapping={})
    {
        path = source;
        mappedInput = mapping;
        password = pass;
        bookId = id;
        owner = QStringLiteral("MoRead/") + id + QLatin1Char('/');
        QFileInfo stat(path);
        fileSize = mapping.isEmpty() ? stat.size() : mapping.size();
        modified = mapping.isEmpty() ? stat.lastModified().toMSecsSinceEpoch() : 0;
        ctx = fz_new_context(nullptr, nullptr, 48u << 20);
        if (!ctx) throw uiTr("无法初始化 PDF 引擎");
        const auto filename = source.toUtf8(), secret = pass.toUtf8();
        if (mapping.isEmpty()) {
            doc = MU(pdf_open_document(ctx, filename.constData()));
        } else {
            auto *stream = MU(fz_open_memory(ctx, reinterpret_cast<const unsigned char *>(mapping.data()),
                                              size_t(mapping.size())));
            const auto close = qScopeGuard([&] { fz_drop_stream(ctx, stream); });
            doc = MU(pdf_open_document_with_stream(ctx, stream));
        }
        if (MU(pdf_needs_password(ctx, doc)) && !MU(pdf_authenticate_password(ctx, doc, secret.constData())))
            throw uiTr("PDF 密码不正确");
        pages = MU(pdf_count_pages(ctx, doc));
        if (pages <= 0) throw uiTr("PDF 没有可读页面");
        canAnnotate = MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_ANNOTATE));
        canFill = MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_FORM));
        info.insert(QStringLiteral("pageCount"), pages);
        info.insert(QStringLiteral("fileSize"), fileSize);
        info.insert(QStringLiteral("filePath"), source);
        info.insert(QStringLiteral("canAnnotate"), canAnnotate);
        info.insert(QStringLiteral("incremental"), bool(MU(pdf_can_be_saved_incrementally(ctx, doc))));
        info.insert(QStringLiteral("canEdit"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_EDIT))));
        info.insert(QStringLiteral("canFill"), canFill);
        info.insert(QStringLiteral("canCopy"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_COPY))));
        info.insert(QStringLiteral("canAccess"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_ACCESSIBILITY))));
        info.insert(QStringLiteral("canPrint"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_PRINT))));
        info.insert(QStringLiteral("canPrintHigh"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_PRINT_HQ))));
        info.insert(QStringLiteral("canAssemble"), bool(MU(pdf_has_permission(ctx, doc, FZ_PERMISSION_ASSEMBLE))));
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
        info.insert(QStringLiteral("xfa"), bool(get(form, "XFA")));
        info.insert(QStringLiteral("scripts"), bool(get(get(catalog, "Names"), "JavaScript") || get(catalog, "AA") ||
                    name(get(catalog, "OpenAction"), "S") == u"JavaScript"));
        signedPdf = get(get(catalog, "Perms"), "DocMDP") != nullptr;
        info.insert(QStringLiteral("certified"), signedPdf);
        info.insert(QStringLiteral("hasDss"), get(catalog, "DSS") != nullptr);
        approvalRestricted = signedPdf || get(trailer, "Encrypt") || get(form, "XFA");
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
    QMap<int, QVariantMap> independentSignatures;
    void signatureDetails(pdf_obj *signature, QVariantMap &entry) const
    {
        entry.insert(QStringLiteral("signatureRef"), number(signature));
        entry.insert(QStringLiteral("signer"), text(signature, "Name"));
        entry.insert(QStringLiteral("time"), text(signature, "M"));
        entry.insert(QStringLiteral("reason"), text(signature, "Reason"));
        entry.insert(QStringLiteral("place"), text(signature, "Location"));
        entry.insert(QStringLiteral("subFilter"), name(signature, "SubFilter"));
        entry.insert(QStringLiteral("timestamp"), name(signature, "Type") == u"DocTimeStamp" ||
                     name(signature, "SubFilter") == u"ETSI.RFC3161");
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
    }

    void inspectSignatures(pdf_obj *array, int depth)
    {
        if (!array) return;
        if (depth > 48) { approvalRestricted = true; return; }
        const int size = MU(pdf_array_len(ctx, array));
        for (int i = 0; i < size; ++i) {
            auto *obj = MU(pdf_array_get(ctx, array, i));
            int ref = number(obj);
            if (ref && signatureNodes.contains(ref)) continue;
            if (ref) signatureNodes.insert(ref);
            if (name(obj, "FT") == QStringLiteral("Sig") && get(obj, "V")) {
                signedPdf = true;
                const auto end = nativepdf::approvalEnd(ctx, obj, get(obj,"V"), fileSize);
                if (!end) approvalRestricted = true;
                lastApproval = qMax(lastApproval, end);
                if (ref) {
                    QVariantMap row{{QStringLiteral("page"), -1}, {QStringLiteral("number"), ref},
                                    {QStringLiteral("name"), text(obj, "T")}, {QStringLiteral("readOnly"), true},
                                    {QStringLiteral("kind"), QStringLiteral("signature")}, {QStringLiteral("signed"), true}};
                    signatureDetails(get(obj, "V"), row);
                    independentSignatures.insert(ref, row);
                }
            }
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
    QVariantMap annotation(pdf_obj *obj, int page, const PageBox &box, fz_matrix ctm, pdf_annot *a) const
    {
        QString kind = name(obj, "Subtype");
        if (kind.isEmpty()) kind = QStringLiteral("Unknown");
        auto *r = get(obj, "Rect");
        const auto raw = fz_transform_rect(MU(pdf_to_rect(ctx, r)), ctm);
        auto rect = box.relative(raw);
        const QString tag = text(obj, "NM");
        auto *f = get(obj, "F");
        const int flags = MU(pdf_to_int(ctx, f));
        QVariantList lines;
        auto *quads = get(obj, "QuadPoints");
        const int count = qMin(16384, MU(pdf_array_len(ctx, quads)) / 8);
        for (int i = 0; i < count; ++i) {
            const auto quad = fz_transform_quad(MU(pdf_to_quad(ctx, quads, i * 8)), ctm);
            const auto line = box.relative(fz_rect_from_quad(quad));
            if (!line.isEmpty()) lines.append(line);
        }
        if (a && rect.isEmpty()) rect = box.relative(MU(pdf_bound_annot(ctx, a)));
        QVariantMap result{{QStringLiteral("id"), tag}, {QStringLiteral("number"), number(obj)},
                {QStringLiteral("page"), page}, {QStringLiteral("rect"), rect},
                {QStringLiteral("regions"), lines}, {QStringLiteral("created"), text(obj, "CreationDate")},
                {QStringLiteral("hidden"), bool(flags & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_INVISIBLE))},
                {QStringLiteral("replyTo"), number(get(obj, "IRT"))},
                {QStringLiteral("type"), kind}, {QStringLiteral("label"), kindLabel(kind)},
                {QStringLiteral("author"), text(obj, "T")}, {QStringLiteral("note"), text(obj, "Contents")},
                {QStringLiteral("modified"), text(obj, "M")}, {QStringLiteral("subject"), text(obj, "Subj")}};
        nativepdf::describeReview(ctx, obj, result);
        return result;
    }

    QVariantMap field(pdf_annot *widget, int page, const PageBox &box)
    {
        auto *obj = MU(pdf_annot_obj(ctx, widget));
        const auto type = MU(pdf_widget_type(ctx, widget));
        const auto rect = box.relative(MU(pdf_bound_widget(ctx, widget)));
        QString label = stringOf(MU(pdf_annot_field_label(ctx, widget)));
        if (label.isEmpty()) label = text(obj, "T");
        if (label.isEmpty()) label = uiTr("字段 %1").arg(number(obj));
        bool readOnly = !canFill || MU(pdf_widget_is_readonly(ctx, widget));
        QString kind = QStringLiteral("other");
        QVariantMap entry = {{QStringLiteral("page"), page}, {QStringLiteral("number"), number(obj)},
                             {QStringLiteral("name"), label}, {QStringLiteral("rect"), rect}};
        auto *fullName = MU(pdf_load_field_name(ctx, obj));
        const auto freeName = qScopeGuard([&] { fz_free(ctx, fullName); });
        entry.insert(QStringLiteral("fullName"), stringOf(fullName));
        entry.insert(QStringLiteral("tooltip"), text(obj, "TU"));
        entry.insert(QStringLiteral("parent"), number(get(obj, "Parent")));
        const int flags = MU(pdf_annot_field_flags(ctx, widget));
        entry.insert(QStringLiteral("required"), bool(flags & PDF_FIELD_IS_REQUIRED));
        entry.insert(QStringLiteral("noExport"), bool(flags & PDF_FIELD_IS_NO_EXPORT));
        entry.insert(QStringLiteral("flags"), flags);
        entry.insert(QStringLiteral("scripted"), bool(get(obj, "AA") || get(get(obj, "Parent"), "AA")));
        if (entry.value(QStringLiteral("scripted")).toBool()) info.insert(QStringLiteral("scripts"), true);
        const auto appearance = MU(pdf_annot_flags(ctx, widget));
        entry.insert(QStringLiteral("hidden"), bool(appearance & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW | PDF_ANNOT_IS_INVISIBLE)));
        if (type == PDF_WIDGET_TYPE_SIGNATURE) {
            kind = QStringLiteral("signature");
            auto *signature = MU(pdf_dict_gets_inheritable(ctx, obj, "V"));
            if (signature) signedPdf = true;
            entry.insert(QStringLiteral("signed"), bool(signature));
            entry.insert(QStringLiteral("canSign"), bool(!signature && !readOnly && !get(obj, "SV") && !get(get(obj, "Parent"), "SV") && !get(obj, "Lock") && !get(get(obj, "Parent"), "Lock")));
            signatureDetails(signature, entry);
            readOnly = true;
        } else if (type == PDF_WIDGET_TYPE_TEXT) {
            kind = QStringLiteral("text");
            entry.insert(QStringLiteral("limit"), MU(pdf_text_widget_max_len(ctx, widget)));
            entry.insert(QStringLiteral("comb"), bool(flags & PDF_TX_FIELD_IS_COMB));
            entry.insert(QStringLiteral("richText"), bool(flags & PDF_TX_FIELD_IS_RICH_TEXT));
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
            const bool editable = type == PDF_WIDGET_TYPE_COMBOBOX && (flags & PDF_CH_FIELD_IS_EDIT);
            entry.insert(QStringLiteral("editable"), editable);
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
            } else if (!editable || count > 10000) {
                readOnly = true;
            }
            if (type == PDF_WIDGET_TYPE_LISTBOX && MU(pdf_choice_widget_is_multiselect(ctx, widget))) {
                kind = QStringLiteral("multi");
                QStringList selected;
                auto *values = MU(pdf_dict_gets_inheritable(ctx, obj, "V"));
                if (MU(pdf_is_string(ctx, values))) selected.append(stringOf(MU(pdf_to_text_string(ctx, values))));
                const int n = qMin(10000, MU(pdf_array_len(ctx, values)));
                for (int k = 0; k < n; ++k) {
                    auto *v = MU(pdf_array_get(ctx, values, k));
                    selected << stringOf(MU(pdf_to_text_string(ctx, v)));
                }
                entry.insert(QStringLiteral("selected"), selected);
                entry.insert(QStringLiteral("value"), selected.join(QStringLiteral("、")));
            }
        } else {
            readOnly = true;
        }
        if (type != PDF_WIDGET_TYPE_SIGNATURE && kind != u"private" && kind != u"multi")
            entry.insert(QStringLiteral("value"), stringOf(MU(pdf_annot_field_value(ctx, widget))));
        entry.insert(QStringLiteral("kind"), kind);
        entry.insert(QStringLiteral("readOnly"), readOnly || number(obj) < 1 ||
                     (flags & PDF_TX_FIELD_IS_RICH_TEXT && type == PDF_WIDGET_TYPE_TEXT) ||
                     info.value(QStringLiteral("xfa")).toBool());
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
        reviewPages.insert(i);
        QVariantList pageNotes, pageFields, links;
        fz_matrix ctm;
        MU(pdf_page_transform(ctx, page, nullptr, &ctm));
        QMap<int, pdf_annot *> native;
        for (auto *a = MU(pdf_first_annot(ctx, page)); a; a = MU(pdf_next_annot(ctx, a)))
            native.insert(number(MU(pdf_annot_obj(ctx, a))), a);
        // Walk /Annots itself. The native iterator deliberately skips links,
        // popups and some unfamiliar subtypes. Keep those associations too.
        const int count = MU(pdf_array_len(ctx, array));
        QSet<int> widgetNumbers;
        for (int n = 0; n < count; ++n) {
            auto *item = MU(pdf_array_get(ctx, array, n));
            if (!item) continue;
            if (!MU(pdf_is_dict(ctx, item))) throw uiTr("批注对象无效");
            const auto type = name(item, "Subtype");
            if (type == u"Widget") { widgetNumbers.insert(number(item)); continue; }
            if (manages(text(item, "NM"))) { ownPages.insert(i); continue; }
            if (type == u"Popup" && manages(text(get(item, "Parent"), "NM"))) continue;
            auto note = annotation(item, i, box, ctm, native.value(number(item)));
            if (type == u"Popup" || type == u"Link") links.append(note);
            else pageNotes.append(note);
        }
        for (auto *a = MU(pdf_first_widget(ctx, page)); a; a = MU(pdf_next_widget(ctx, a))) {
            auto data = field(a, i, box);
            widgetNumbers.remove(data.value(QStringLiteral("number")).toInt());
            pageFields.append(data);
        }
        if (!widgetNumbers.isEmpty()) throw uiTr("无法解析的表单控件");
        if (!pageNotes.isEmpty()) notes.insert(i, pageNotes);
        if (!pageFields.isEmpty()) widgets.insert(i, pageFields);
        if (!links.isEmpty()) associated.insert(i, links);
    }

    void edit(const Edit &change)
    {
        auto *page = MU(pdf_load_page(ctx, doc, change.page));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(page)); });
        for (auto *w = MU(pdf_first_widget(ctx, page)); w; w = MU(pdf_next_widget(ctx, w))) {
            auto *obj = MU(pdf_annot_obj(ctx, w));
            if (number(obj) != change.number) continue;
            const auto data = field(w, change.page, PageBox(bounds(page)));
            if (data.value(QStringLiteral("readOnly")).toBool()) throw uiTr("此字段为只读");
            const auto type = data.value(QStringLiteral("kind")).toString();
            const auto &v = change.value;
            const int limit = data.value(QStringLiteral("limit")).toInt();
            if ((limit > 0 && v.toUcs4().size() > limit) || v.size() > 262144 || v.contains(QChar::Null))
                throw uiTr("表单内容超过字段限制或含无效字符");
            if (type == u"text" && !data.value(QStringLiteral("multiline")).toBool() && (v.contains(QLatin1Char('\r')) || v.contains(QLatin1Char('\n'))))
                throw uiTr("单行字段不能含换行符");
            if (type == u"multi") {
                const auto selections = QJsonDocument::fromJson(v.toUtf8());
                if (!selections.isArray()) throw uiTr("多选值格式无效");
                const auto possible = data.value(QStringLiteral("values")).toStringList();
                QSet<int> selected;
                for (const auto &item : selections.array()) {
                    const int index = int(possible.indexOf(item.toString()));
                    if (!item.isString() || index < 0) throw uiTr("多选字段包含无效选项");
                    selected.insert(index);
                }
                // A widget without /T inherits the field's /V and /I.
                auto *fieldObj = get(obj, "T") || !get(obj, "Parent") ? obj : get(obj, "Parent");
                auto *values = MU(pdf_dict_put_array(ctx, fieldObj, PDF_NAME(V), int(selected.size())));
                auto *indices = MU(pdf_dict_put_array(ctx, fieldObj, PDF_NAME(I), int(selected.size())));
                for (int k = 0; k < possible.size(); ++k) {
                    if (!selected.contains(k)) continue;
                    const auto utf = possible.at(k).toUtf8();
                    MU(pdf_array_push_text_string(ctx, values, utf.constData()));
                    MU(pdf_array_push_int(ctx, indices, k));
                }
                if (selected.isEmpty()) {
                    MU(pdf_dict_dels(ctx, fieldObj, "I"));
                    MU(pdf_dict_dels(ctx, fieldObj, "V"));
                }
                MU(pdf_annot_request_resynthesis(ctx, w));
                MU(pdf_update_annot(ctx, w));
                nativepdf::markListSelection(ctx, doc, obj, selected);
                return;
            }
            if (type == QStringLiteral("choice") && !data.value(QStringLiteral("editable")).toBool()
                && !data.value(QStringLiteral("values")).toStringList().contains(v))
                throw uiTr("请选择列表中的值");
            if ((type == QStringLiteral("check") || type == QStringLiteral("radio")) &&
                v != data.value(QStringLiteral("on")).toString() && !(v == QStringLiteral("Off") && type == QStringLiteral("check")))
                throw uiTr("无效的表单选项");
            const auto value = v.toUtf8();
            if (type == u"check" || type == u"radio") {
                auto *ownerField = get(obj, "T") || !get(obj, "Parent") ? obj : get(obj, "Parent");
                auto *kids = get(ownerField, "Kids");
                const int count = MU(pdf_array_len(ctx, kids));
                const bool unison = data.value(QStringLiteral("flags")).toInt() & PDF_BTN_FIELD_IS_RADIOS_IN_UNISON;
                // Button values are names, not PDF text strings. Keep the
                // producer's existing /AP states and select the right /AS.
                MU(pdf_dict_put_name(ctx, ownerField, PDF_NAME(V), value.constData()));
                for (int k = 0; k < qMax(1, count); ++k) {
                    auto *child = count ? MU(pdf_array_get(ctx, kids, k)) : obj;
                    auto *states = get(get(child, "AP"), "N");
                    const bool match = number(child) == change.number ||
                        ((type == u"check" || unison) && get(states, value.constData()));
                    MU(pdf_dict_put_name(ctx, child, PDF_NAME(AS), match ? value.constData() : "Off"));
                }
                return;
            }
            // Do not execute document-provided scripts or submit form actions.
            if (!MU(pdf_set_annot_field_value(ctx, doc, w, value.constData(), 1)))
                throw uiTr("表单拒绝此值");
            if (type == u"choice") {
                auto *ownerField = get(obj, "T") || !get(obj, "Parent") ? obj : get(obj, "Parent");
                const auto index = data.value(QStringLiteral("values")).toStringList().indexOf(v);
                if (index < 0) MU(pdf_dict_dels(ctx, ownerField, "I"));
                else {
                    auto *indices = MU(pdf_dict_put_array(ctx, ownerField, PDF_NAME(I), 1));
                    MU(pdf_array_push_int(ctx, indices, index));
                }
            }
            MU(pdf_update_annot(ctx, w));
            return;
        }
        throw uiTr("无法定位表单字段");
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

    // Keep standard /Underline and /QuadPoints for editing, with a normal
    // appearance that remains legible when a small-font page is fitted to
    // the window. Coordinates here are in the PDF's original user space,
    // so rotated pages and pages with an offset crop box work as well.
    void underlineAppearance(pdf_annot *annot, pdf_obj *obj, const QColor &color)
    {
        auto *rect = get(obj, "Rect");
        auto *points = get(obj, "QuadPoints");
        const auto box = MU(pdf_to_rect(ctx, rect));
        const int count = MU(pdf_array_len(ctx, points)) / 8;
        if (count < 1 || fz_is_empty_rect(box)) return;
        auto *data = MU(fz_new_buffer(ctx, 256));
        const auto release = qScopeGuard([&] { fz_drop_buffer(ctx, data); });
        const auto draw = [&](bool edge) {
            if (edge) MU(fz_append_string(ctx, data, ".46 G\n"));
            else MU(fz_append_printf(ctx, data, "%g %g %g RG\n", color.redF(), color.greenF(), color.blueF()));
            for (int i = 0; i < count; ++i) {
                const auto q = MU(pdf_to_quad(ctx, points, i * 8));
                const auto height = std::hypot(q.ul.x - q.ll.x, q.ul.y - q.ll.y);
                const auto width = qBound(1.25f, height * .077f, 3.0f) + (edge ? .85f : 0.f);
                const auto baseline = [](fz_point bottom, fz_point top) {
                    return fz_make_point(bottom.x + (top.x - bottom.x) / 7.f,
                                         bottom.y + (top.y - bottom.y) / 7.f);
                };
                const auto a = baseline(q.ll, q.ul), b = baseline(q.lr, q.ur);
                MU(fz_append_printf(ctx, data, "%g w %g %g m %g %g l S\n", width, a.x, a.y, b.x, b.y));
            }
        };
        if (qGray(color.rgb()) > 200) draw(true);
        draw(false);
        MU(pdf_set_annot_appearance(ctx, annot, "N", nullptr, fz_identity, box, nullptr, data));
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
        if (!existing) {
            const auto author = (reviewAuthor.isEmpty() ?
                QSettings().value(QStringLiteral("preferences/pdfAuthor"), QStringLiteral("MoRead")).toString() : reviewAuthor).toUtf8();
            MU(pdf_set_annot_author(ctx, annot, author.constData()));
        }
        MU(pdf_set_annot_contents(ctx, annot, contents.constData()));
        if (!existing && a.createdAt > 0) MU(pdf_set_annot_creation_date(ctx, annot, a.createdAt / 1000));
        const auto now = QDateTime::currentSecsSinceEpoch();
        MU(pdf_set_annot_modification_date(ctx, annot, now));
        const int flags = MU(pdf_annot_flags(ctx, annot)) | PDF_ANNOT_IS_PRINT;
        MU(pdf_set_annot_flags(ctx, annot, flags));
        const QColor c = AnnotationColors::pdf(a.color);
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
            const auto lines = type == PDF_ANNOT_UNDERLINE ? annotationLines(a.rects, QSizeF(box.w, box.h)) : a.rects;
            for (auto line : lines) {
                auto r = box.rect(line);
                if (type == PDF_ANNOT_UNDERLINE) {
                    // PDF text selection boxes are tight around the glyphs.
                    // MuPDF paints an underline 1/7 of the quad height above
                    // its lower edge. Reserve a descent so it clears the text.
                    const auto h = r.y1 - r.y0;
                    r.y1 = qMin(box.y + box.h, r.y1 + h / 6.0f + qBound(1.22f, h * .09f, 1.9f));
                }
                quads.push_back(fz_make_quad(r.x0, r.y0, r.x1, r.y0, r.x0, r.y1, r.x1, r.y1));
            }
            if (quads.empty()) throw uiTr("缺少文字位置，未写入 PDF");
            MU(pdf_set_annot_quad_points(ctx, annot, int(quads.size()), quads.data()));
            if (type == PDF_ANNOT_HIGHLIGHT) MU(pdf_set_annot_opacity(ctx, annot, 0.65f));
        }
        MU(pdf_update_annot(ctx, annot));
        if (type == PDF_ANNOT_UNDERLINE) underlineAppearance(annot, obj, c);
    }

    void write(const QString &out, const QList<AnnotationRecord> &records, const QSet<int> &previousPages)
    {
        if (!canAnnotate && (!records.empty() || !previousPages.empty()))
            throw uiTr("这份 PDF 不允许写入批注");
        QMap<int, QMap<QString, const AnnotationRecord *>> groups;
        for (int i : previousPages) groups.insert(i, {});
        for (const auto &a : records) {
            if (a.page < 0 || a.page >= pages || a.id.isEmpty()) throw uiTr("有标注缺少有效的 PDF 页码");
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
        }
        pdf_write_options opts = pdf_default_write_options;
        opts.do_encrypt = PDF_ENCRYPT_KEEP;
        opts.do_incremental = 1;
        opts.do_appearance = 0;
        opts.do_garbage = 0;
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

bool PdfWorkspace::openMemory(QByteArrayView mapping, const QString &password, const QString &bookId,
                              QString *error, const QSet<QString> &managed)
{
    if (mapping.isEmpty()) return false;
    try {
        auto opened = std::make_unique<Impl>();
        opened->load({},password,bookId,mapping);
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
    if (!d->mappedInput.isEmpty()) return true;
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
    info.insert(QStringLiteral("canAppendSignature"), d->signedPdf && !d->approvalRestricted &&
                d->lastApproval == d->fileSize && d->fileSize > 0 && d->fileSize <= (512LL << 20));
    info.insert(QStringLiteral("scanned"), d->scanned);
    info.insert(QStringLiteral("unreadable"), d->unreadable);
    info.insert(QStringLiteral("changed"), d->dirty);
    return info;
}
WordLayer PdfWorkspace::selectionLayer(int page) const
{
    if (!d || page < 0 || page >= d->pages || !d->info.value(QStringLiteral("canCopy")).toBool()) return {};
    auto *ctx = d->ctx;
    try {
        auto *p = MU(pdf_load_page(ctx, d->doc, page));
        const auto drop = qScopeGuard([&] { fz_drop_page(ctx, reinterpret_cast<fz_page *>(p)); });
        const auto bounds = d->bounds(p);
        const PageBox box(bounds);
        auto *text = MU(fz_new_stext_page(ctx, bounds));
        const auto freeText = qScopeGuard([&] { fz_drop_stext_page(ctx, text); });
        fz_stext_options opts{};
        auto *dev = MU(fz_new_stext_device(ctx, text, &opts));
        const auto close = qScopeGuard([&] { fz_drop_device(ctx, dev); });
        const fz_matrix identity{1, 0, 0, 1, 0, 0};
        // Exclude annotation appearances and form values from the reading order.
        MU(pdf_run_page_contents(ctx, p, dev, identity, nullptr));
        MU(fz_close_device(ctx, dev));
        WordLayer layer;
        fz_font *font = nullptr;
        bool glyphless = false;
        for (auto *block = text->first_block; block; block = block->next) {
            if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
            for (auto *line = block->u.t.first_line; line; line = line->next) {
                if (!layer.text.isEmpty()) layer.text += QLatin1Char('\n');
                const bool vertical = std::abs(line->dir.y) > std::abs(line->dir.x);
                int word = int(layer.spans.size());
                for (auto *ch = line->first_char; ch; ch = ch->next) {
                    if (layer.text.size() >= 100000) return {};
                    if (ch->c <= 0 || ch->c > 0x10ffff || (ch->c >= 0xd800 && ch->c <= 0xdfff)) continue;
                    const auto rect = box.relative(fz_rect_from_quad(ch->quad));
                    if (rect.isEmpty()) continue;
                    if (ch->font != font) {
                        font = ch->font;
                        glyphless = font && stringOf(MU(fz_font_name(ctx, font))).contains(
                            QStringLiteral("GlyphLessFont"), Qt::CaseInsensitive);
                        word = int(layer.spans.size());
                    }
                    const auto first = int(layer.text.size());
                    layer.text += QChar::fromUcs4(char32_t(ch->c));
                    if (QChar::isSpace(char32_t(ch->c))) {
                        // Some OCR writers stretch "word " across the ink of
                        // "word". The real gap follows the synthetic space.
                        // Share that last advance over the word, never beyond
                        // the next glyph, and keep the space for copying only.
                        const int count = int(layer.spans.size()) - word;
                        if (glyphless && line->dir.x > .98f && count > 0) {
                            const auto left = layer.spans.at(word).box.left();
                            auto right = rect.right();
                            if (ch->next) right = qMin(right, box.relative(fz_rect_from_quad(ch->next->quad)).left());
                            if (right > layer.spans.last().box.right()) {
                                const auto step = (right-left)/count;
                                for (int k=0; k<count; ++k) {
                                    auto &r = layer.spans[word+k].box;
                                    r.setX(left + k*step);
                                    r.setWidth(step);
                                }
                            }
                        }
                        word = int(layer.spans.size());
                        continue;
                    }
                    layer.spans.append({first, int(layer.text.size()), rect, vertical});
                }
            }
        }
        return layer;
    } catch (const QString &) { return {}; }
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
        list.append(QVariantMap{{QStringLiteral("label"), uiTr("页面 · %1 × %2 pt").arg(box.w, 0, 'f', 1).arg(box.h, 0, 'f', 1)},
                                {QStringLiteral("detail"), uiTr("对象 %1").arg(d->number(pageObj))}});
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
                // Structured descriptors let the comparison service ignore
                // regenerated object numbers and localized labels.
                QVariantMap row{{QStringLiteral("label"), label}, {QStringLiteral("detail"), detail.join(QStringLiteral(" · "))},
                                {QStringLiteral("resource"), QString::fromLatin1(key)},
                                {QStringLiteral("subtype"), subtype}, {QStringLiteral("font"), font}};
                if (subtype == u"Image") {
                    row.insert(QStringLiteral("width"), MU(pdf_to_int(ctx, d->get(obj, "Width"))));
                    row.insert(QStringLiteral("height"), MU(pdf_to_int(ctx, d->get(obj, "Height"))));
                }
                list.append(row);
            }
        }
    } catch (const QString &e) {
        list.append(QVariantMap{{QStringLiteral("label"), uiTr("部分对象无法读取")}, {QStringLiteral("detail"), e},
                                {QStringLiteral("incomplete"), true}});
    }
    return list;
}
QVariantList PdfWorkspace::annotations() const
{
    QVariantList result;
    if (d) for (const auto &list : std::as_const(d->notes)) result.append(list);
    return result;
}
QVariantList PdfWorkspace::associatedObjects() const
{
    QVariantList result;
    if (d) for (const auto &list : std::as_const(d->associated)) result.append(list);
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
    if (!d) return result;
    QSet<int> displayed, signatures;
    for (const auto &list : std::as_const(d->widgets)) {
        result.append(list);
        for (const auto &item : list) {
            const auto row = item.toMap();
            if (row.value(QStringLiteral("kind")).toString() != u"signature") continue;
            displayed.insert(row.value(QStringLiteral("number")).toInt());
            displayed.insert(row.value(QStringLiteral("parent")).toInt());
            signatures.insert(row.value(QStringLiteral("signatureRef")).toInt());
        }
    }
    if (d->scanned == d->pages) {
        for (auto it = d->independentSignatures.cbegin(); it != d->independentSignatures.cend(); ++it) {
            const int value = it->value(QStringLiteral("signatureRef")).toInt();
            if (!displayed.contains(it.key()) && (!value || !signatures.contains(value))) result.append(*it);
        }
    }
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

bool PdfWorkspace::writeCopy(const QString &path, const QList<AnnotationRecord> &records, QString *error,
                             const QSet<int> &ocrPages, const QString &ocrStamp,
                             const QMap<int,WordLayer> *supplied, const QString &author) const
{
    try {
        if (!sourceUnchanged()) throw uiTr("原文件已被其他程序修改，请重新打开后再保存");
        if (d->scanned < d->pages) throw uiTr("正在读取原有批注，请稍后保存");
        if (d->unreadable > 0) throw uiTr("有页面无法读取，已停止写入以保护原有批注");
        if (QFileInfo::exists(path) && QFileInfo(path).canonicalFilePath() == QFileInfo(d->path).canonicalFilePath())
            throw uiTr("暂存路径不能与原件相同");
        // Mutate a separate native document. A failed operation cannot affect
        // the live view or consume pending form edits.
        if (QFileInfo::exists(path)) throw uiTr("PDF 暂存文件已经存在");
        if (!d->info.value(QStringLiteral("incremental")).toBool())
            throw uiTr("文件需要修复，无法无损增量保存。已保留原件。");
        bool done = false, created = false;
        const auto removeFailed = qScopeGuard([&] { if (created && !done) QFile::remove(path); });
        if (!d->mappedInput.isEmpty()) {
            QFile temp(path);
            if (!temp.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw uiTr("无法建立 PDF 暂存副本");
            created = true;
            for (qsizetype start = 0; start < d->mappedInput.size();) {
                const auto n = qMin<qsizetype>(4<<20,d->mappedInput.size()-start);
                if (temp.write(d->mappedInput.data()+start,n)!=n) throw uiTr("无法建立 PDF 暂存副本");
                start+=n;
            }
            if (!temp.flush()) throw uiTr("无法建立 PDF 暂存副本");
        } else {
            if (!QFile::copy(d->path,path)) throw uiTr("无法建立 PDF 暂存副本");
            created = true;
            QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::WriteOwner);
        }
        Impl out;
        out.load(path, d->password, d->bookId);
        out.managed = d->managed;
        out.reviewAuthor = author.left(80);
        for (const auto &edit : std::as_const(d->edits)) out.edit(edit);
        if (!ocrPages.isEmpty()) {
            if (d->signedPdf || d->info.value(QStringLiteral("encrypted")).toBool() ||
                !d->info.value(QStringLiteral("canEdit")).toBool() || !d->info.value(QStringLiteral("canCopy")).toBool() ||
                (d->mappedInput.isEmpty() ? (ocrStamp.isEmpty() || LibraryStore::ocrRevision(d->path) != ocrStamp)
                                          : (!supplied || supplied->size() != ocrPages.size())))
                throw uiTr("受保护、已签名或已变化的文件不能嵌入识别结果");
            nativepdf::addTextLayers(out.ctx, out.doc, d->bookId, ocrStamp, ocrPages, supplied);
        }
        out.write(path, records, d->ownPages);
        QSet<QString> managed = d->managed;
        for (const auto &a : records) managed.insert(a.id);
        nativepdf::preserveReviews(d->ctx, d->path, path, d->password, d->reviewPages, d->owner, managed, d->mappedInput);
        done = true;
        return true;
    } catch (const QString &e) {
        if (error) *error = e;
        return false;
    }
}
#undef MU
#else
struct PdfWorkspace::Impl {};
bool PdfWorkspace::openMemory(QByteArrayView, const QString &, const QString &, QString *, const QSet<QString> &) { return false; }
bool PdfWorkspace::open(const QString &, const QString &, const QString &, QString *error, const QSet<QString> &)
{
    if (error) *error = uiTr("此构建未安装 MuPDF 组件");
    return false;
}
bool PdfWorkspace::available() const { return false; }
bool PdfWorkspace::sourceUnchanged() const { return false; }
bool PdfWorkspace::scan(int) { return true; }
QVariantMap PdfWorkspace::properties() const { return {}; }
QVariantList PdfWorkspace::objects(int) const { return {}; }
WordLayer PdfWorkspace::selectionLayer(int) const { return {}; }
QVariantList PdfWorkspace::annotations() const { return {}; }
QVariantList PdfWorkspace::associatedObjects() const { return {}; }
QVariantMap PdfWorkspace::interactiveItem(int, const QPointF &) const { return {}; }
QVariantList PdfWorkspace::fields() const { return {}; }
QVariantList PdfWorkspace::layers() const { return {}; }
bool PdfWorkspace::hasEdits() const { return false; }
QVariantList PdfWorkspace::edits() const { return {}; }
bool PdfWorkspace::setLayer(int, bool) { return false; }
bool PdfWorkspace::setField(int, int, const QString &, QString *) { return false; }
QImage PdfWorkspace::render(int, const QSize &, int, const QRect &) { return {}; }
bool PdfWorkspace::writeCopy(const QString &, const QList<AnnotationRecord> &, QString *, const QSet<int> &, const QString &, const QMap<int,WordLayer> *, const QString &) const { return false; }
void PdfWorkspace::markExported() {}
void PdfWorkspace::trim() {}
#endif
PdfWorkspace::PdfWorkspace() = default;
PdfWorkspace::~PdfWorkspace() = default;
} // namespace mread
