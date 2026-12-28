// PDFium runs in a short-lived process. The desktop opens one private pipe
// per document. PDF JavaScript gets no file, URI, mail or submission handlers.
#include "core/PdfProtocol.h"
#include "pdf_paragraph.h"
#include <fpdf_edit.h>
#include <qt_windows.h>
#include <fpdf_formfill.h>
#include <fpdf_save.h>
#include <fpdf_text.h>
#include <fpdfview.h>
#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>

namespace {
using Obj = QJsonObject;
void require(bool ok, const QString &why) { if (!ok) throw why; }
FPDF_WIDESTRING wide(const QString &s) { return reinterpret_cast<FPDF_WIDESTRING>(s.utf16()); }

template<class Fetch>
QString readWide(Fetch fetch)
{
    const auto n = fetch(nullptr, 0);
    if (n < 2 || n > 131074 || n % 2) return {};
    QString s(n / 2, Qt::Uninitialized);
    if (fetch(reinterpret_cast<FPDF_WCHAR *>(s.data()), n) != n) return {};
    s.chop(1);
    return s;
}

QSet<FPDF_PAGEOBJECT> generatedSpaces(FPDF_TEXTPAGE text)
{
    // PDFium can append an inferred word separator to the first of two
    // neighbouring objects. Ignore only such generated separators, keeping
    // authored whitespace and all non-space Unicode characters intact.
    QSet<FPDF_PAGEOBJECT> objects;
    const int n=text?FPDFText_CountChars(text):0;
    if (n>2500000) throw QStringLiteral("此页文字超过可编辑上限");
    for (int i=1;i<n;++i) {
        if (FPDFText_GetUnicode(text,i)!=' ' || FPDFText_IsGenerated(text,i)!=1) continue;
        const auto before=FPDFText_GetTextObject(text,i-1);
        const auto after=i+1<n?FPDFText_GetTextObject(text,i+1):nullptr;
        if (before && before!=after) objects.insert(before);
    }
    return objects;
}

QString extract(FPDF_PAGEOBJECT object, FPDF_TEXTPAGE text, const QSet<FPDF_PAGEOBJECT> &inferred)
{
    auto result=readWide([&](FPDF_WCHAR *out, unsigned long bytes) {
        return FPDFTextObj_GetText(object, text, out, bytes);
    });
    if (inferred.contains(object) && result.endsWith(u' ')) result.chop(1);
    return result;
}

bool matchesText(FPDF_PAGEOBJECT object, FPDF_TEXTPAGE text, const QString &expected,
                 const QSet<FPDF_PAGEOBJECT> &inferred)
{
    // Some TrueType fonts map SPACE and NBSP to one glyph. PDFium's reverse
    // map may choose NBSP. Only accept this one visual alias, character by
    // character, and keep the original extraction for the object inspector.
    const auto actual=extract(object,text,inferred);
    if (actual.size()!=expected.size()) return false;
    for (qsizetype i=0;i<actual.size();++i)
        if (actual[i]!=expected[i] && !(actual[i]==QChar(0xa0) && expected[i]==u' ')) return false;
    return true;
}

void attachReadOnly(QFile &file, qint64 value)
{
    const auto raw = reinterpret_cast<HANDLE>(value);
    require(GetFileType(raw) == FILE_TYPE_DISK, "无效的只读文档句柄");
    const auto fd = _open_osfhandle(value, _O_RDONLY | _O_BINARY);
    require(fd >= 0, "无法接收文档");
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        _close(fd);
        throw QString("无法打开只读文档");
    }
}

void reply(const Obj &object)
{
    const auto json = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (json.size() >= mread::pdfipc::maxReply || std::fwrite(json.data(), 1, json.size(), stdout) != size_t(json.size())
        || std::fputc('\n', stdout) == EOF) std::_Exit(2);
}

// Only the broker owns a writable file. Stream bounded chunks over the
// session pipe. No destination, file selector or path is accepted here.
struct Writer : FPDF_FILEWRITE {
    QByteArray pending;
    const int request;
    explicit Writer(int id) : request(id) {
        version = 1;
        pending.reserve(mread::pdfipc::blockSize);
        WriteBlock = [](FPDF_FILEWRITE *w, const void *block, unsigned long n) -> int {
            auto *self = static_cast<Writer *>(w);
            const auto *src = static_cast<const char *>(block);
            while (n) {
                const auto len = qMin<qsizetype>(n, mread::pdfipc::blockSize - self->pending.size());
                self->pending.append(src, len);
                src += len;
                n -= static_cast<unsigned long>(len);
                if (self->pending.size() == mread::pdfipc::blockSize) self->flush();
            }
            return 1;
        };
    }
    void flush() {
        if (pending.isEmpty()) return;
        reply(Obj{{"id", request}, {"block", QString::fromLatin1(pending.toBase64())}});
        pending.resize(0);
    }
};

struct Session : FPDF_FORMFILLINFO {
    IPDF_JSPLATFORM js{};
    FPDF_FILEACCESS fileApi{};
    QFile input;
    QMap<int, QByteArray> assets;
    QByteArray password;
    FPDF_DOCUMENT doc = nullptr;
    FPDF_FORMHANDLE form = nullptr, preview = nullptr;
    QMap<int, FPDF_PAGE> loaded;
    bool interactive = false, xfa = false, changed = false, copyText = false;
    int current = 0, selected = -1, field = -1;
    QStringList alerts;
    QList<Obj> undo, redo;
    int savedAt = 0;
    int imgW = 1, imgH = 1;
    int count() const { return doc ? FPDF_GetPageCount(doc) : 0; }
    FPDF_PAGE page() const { return loaded.value(current); }

    Session() : FPDF_FORMFILLINFO{} {
        version = 2;
        js.version = 3;
        js.m_pFormfillinfo = static_cast<FPDF_FORMFILLINFO *>(this);
        js.app_alert = [](IPDF_JSPLATFORM *api, FPDF_WIDESTRING msg, FPDF_WIDESTRING, int type, int) {
            auto &lines = static_cast<Session *>(static_cast<FPDF_FORMFILLINFO *>(api->m_pFormfillinfo))->alerts;
            if (msg && lines.size() < 8) lines.append(QString::fromUtf16(reinterpret_cast<const char16_t *>(msg)).left(512));
            return type == 0 ? JSPLATFORM_ALERT_RETURN_OK : type == 2 ? JSPLATFORM_ALERT_RETURN_NO : JSPLATFORM_ALERT_RETURN_CANCEL;
        };
        js.app_response = [](IPDF_JSPLATFORM *, FPDF_WIDESTRING, FPDF_WIDESTRING, FPDF_WIDESTRING,
                             FPDF_WIDESTRING, FPDF_BOOL, void *, int) { return -1; };
        FFI_GetPage = [](FPDF_FORMFILLINFO *s, FPDF_DOCUMENT, int i) { return static_cast<Session *>(s)->load(i); };
        FFI_GetCurrentPage = [](FPDF_FORMFILLINFO *s, FPDF_DOCUMENT) { return static_cast<Session *>(s)->page(); };
        FFI_GetCurrentPageIndex = [](FPDF_FORMFILLINFO *s, FPDF_DOCUMENT) { return static_cast<Session *>(s)->current; };
        FFI_GetRotation = [](FPDF_FORMFILLINFO *, FPDF_PAGE) { return 0; };
        FFI_OnChange = [](FPDF_FORMFILLINFO *s) { static_cast<Session *>(s)->changed = true; };
        FFI_GetPageViewRect = [](FPDF_FORMFILLINFO *, FPDF_PAGE p, double *left, double *top, double *right, double *bottom) {
            *left = *bottom = 0;
            *top = p ? FPDF_GetPageHeight(p) : 0;
            *right = p ? FPDF_GetPageWidth(p) : 0;
        };
        FFI_SetTimer = [](FPDF_FORMFILLINFO *, int, TimerCallback) { return 0; };
        FFI_KillTimer = [](FPDF_FORMFILLINFO *, int) {};
        FFI_Invalidate = [](FPDF_FORMFILLINFO *, FPDF_PAGE, double, double, double, double) {};
        FFI_SetCursor = [](FPDF_FORMFILLINFO *, int) {};
        FFI_GetLocalTime = [](FPDF_FORMFILLINFO *) {
            const auto now = QDateTime::currentDateTime();
            const auto d = now.date();
            const auto t = now.time();
            return FPDF_SYSTEMTIME{ushort(d.year() - 1900), ushort(d.month() - 1), ushort(d.dayOfWeek() % 7),
                                   ushort(d.day()), ushort(t.hour()), ushort(t.minute()), ushort(t.second()), ushort(t.msec())};
        };
        fileApi.m_Param = &input;
        fileApi.m_GetBlock = [](void *p, unsigned long offset, unsigned char *out, unsigned long size) -> int {
            auto *file = static_cast<QFile *>(p);
            return file->seek(offset) && file->read(reinterpret_cast<char *>(out), size) == size;
        };
    }
    ~Session() { close(); }

    void close() {
        const auto pages = std::exchange(loaded, {});
        for (auto p : pages) {
            if (form || preview) FORM_OnBeforeClosePage(p, form ? form : preview);
            FPDF_ClosePage(p);
        }
        if (form) FPDFDOC_ExitFormFillEnvironment(form);
        if (preview) FPDFDOC_ExitFormFillEnvironment(preview);
        preview = nullptr;
        if (doc) FPDF_CloseDocument(doc);
        form = nullptr;
        doc = nullptr;
    }

    FPDF_PAGE load(int i) {
        if (loaded.contains(i)) return loaded.value(i);
        if (!doc || i < 0 || i >= count() || loaded.size() >= 512) return nullptr;
        auto p = FPDF_LoadPage(doc, i);
        if (p) {
            loaded.insert(i, p);
            if (form || preview) FORM_OnAfterLoadPage(p, form ? form : preview);
        }
        return p;
    }

    void show(int i) {
        require(i >= 0 && i < count(), "页码无效");
        if (form && page() && i != current) {
            FORM_ForceToKillFocus(form);
            FORM_DoPageAAction(page(), form, FPDFPAGE_AACTION_CLOSE);
        }
        require(load(i), "无法读取此页，或本次打开的页数已达上限");
        current = i;
        selected = field = -1;
        if (form) FORM_DoPageAAction(page(), form, FPDFPAGE_AACTION_OPEN);
    }

    void start() {
        doc = FPDF_LoadCustomDocument(&fileApi, password.constData());
        require(doc, "无法打开文档，请检查 PDF 结构及密码");
        const auto perms = FPDF_GetDocPermissions(doc);
        copyText = (perms & 0x10) != 0;
        require((perms & (interactive ? 0x100 | 0x20 : 0x8)) != 0, "此文档限制修改或填表");
        const auto kind = FPDF_GetFormType(doc);
        xfa = kind == FORMTYPE_XFA_FULL || kind == FORMTYPE_XFA_FOREGROUND;
        require(!xfa || interactive, "请在交互表单中打开 XFA 文档");
        if (interactive) {
            m_pJsPlatform = &js;
            xfa_disabled = false;
            form = FPDFDOC_InitFormFillEnvironment(doc, this);
            require(form, "表单环境初始化失败");
            if (xfa) require(FPDF_LoadXFA(doc), "此 XFA 模板无法载入，未执行后续操作");
            FPDF_SetFormFieldHighlightColor(form, FPDF_FORMFIELD_UNKNOWN, 0x87c6ee);
            FPDF_SetFormFieldHighlightAlpha(form, 65);
            FORM_DoDocumentJSAction(form);
            FORM_DoDocumentOpenAction(form);
            // Document actions may change values without an FFI_OnChange event.
            changed = true;
        } else if (kind == FORMTYPE_ACRO_FORM) {
            m_pJsPlatform = nullptr;
            xfa_disabled = true;
            preview = FPDFDOC_InitFormFillEnvironment(doc, this);
        }
        require(count() > 0, "文档没有可读页面");
        show(std::clamp(current, 0, count() - 1));
    }
    void open(const Obj &arg) {
        require(!input.isOpen(), "已有打开的文档");
        attachReadOnly(input, arg["input"].toInteger());
        require(input.size() > 0 && input.size() <= 0xffffffffLL, "文件不可读或大于 4 GiB");
        fileApi.m_FileLen = static_cast<unsigned long>(input.size());
        password = arg["password"].toString().toUtf8();
        current = arg["page"].toInt();
        interactive = arg["trusted"].toBool(false);
        start();
    }

    QPointF toPage(double x, double y) const {
        double px = 0, py = 0;
        require(FPDF_DeviceToPage(page(), 0, 0, imgW, imgH, 0, qRound(x * imgW), qRound(y * imgH), &px, &py),
                "无法转换页面坐标");
        return QPointF(px, py);
    }

    QJsonArray objects() const {
        const auto p = page();
        const int n = FPDFPage_CountObjects(p);
        require(n >= 0 && n <= 20000, "此页对象过多，暂无法逐项编辑");
        auto text = copyText ? FPDFText_LoadPage(p) : nullptr;
        auto release = qScopeGuard([&] { if (text) FPDFText_ClosePage(text); });
        QJsonArray rows;
        const auto inferred=generatedSpaces(text);
        qsizetype chars = 0;
        for (int i = 0; i < n; ++i) {
            auto obj = FPDFPage_GetObject(p, i);
            float left, bottom, right, top;
            if (!obj || !FPDFPageObj_GetBounds(obj, &left, &bottom, &right, &top)) continue;
            int x, y, u, v;
            if (!FPDF_PageToDevice(p, 0, 0, imgW, imgH, 0, left, top, &x, &y)
                || !FPDF_PageToDevice(p, 0, 0, imgW, imgH, 0, right, bottom, &u, &v)) continue;
            const int type = FPDFPageObj_GetType(obj);
            Obj row{{"index", i}, {"type", type}, {"x", qMin(x, u) / double(imgW)}, {"y", qMin(y, v) / double(imgH)},
                    {"w", std::abs(double(x) - u) / imgW}, {"h", std::abs(double(y) - v) / imgH}};
            if (type == FPDF_PAGEOBJ_TEXT) {
                const auto str = text ? extract(obj, text, inferred) : QString();
                chars += str.size();
                require(chars < 2000000, "此页文字超过可编辑上限");
                row["text"] = str;
                float size;
                if (FPDFTextObj_GetFontSize(obj, &size)) row["size"] = size;
                char name[256]{};
                auto font = FPDFTextObj_GetFont(obj);
                if (font) {
                    const auto len=FPDFFont_GetBaseFontName(font,name,sizeof(name));
                    if (len>0 && len<=sizeof(name)) {
                        const auto face=QString::fromLatin1(name);
                        row["font"]=face;
                        row["subset"]=face.size()>7 && face.at(6)==u'+' &&
                            std::all_of(face.cbegin(),face.cbegin()+6,[](QChar c){return c>=u'A' && c<=u'Z';});
                    }
                    const int embedded=FPDFFont_GetIsEmbedded(font);
                    if (embedded>=0) row["embedded"]=embedded==1;
                }
            } else if (type == FPDF_PAGEOBJ_FORM) row["children"] = FPDFFormObj_CountObjects(obj);
            unsigned r, g, b, a;
            if (FPDFPageObj_GetFillColor(obj, &r, &g, &b, &a)) row["color"] = QColor(r, g, b).name();
            if (FPDFPageObj_GetStrokeColor(obj, &r, &g, &b, &a)) row["stroke"] = QColor(r, g, b).name();
            rows.append(row);
        }
        return rows;
    }

    static void paintObject(FPDF_PAGEOBJECT obj, const Obj &arg) {
        for (const auto &key : {QString("color"), QString("stroke")}) {
            if (!arg.contains(key)) continue;
            const auto c = QColor::fromString(arg[key].toString());
            require(c.isValid(), "请输入有效的颜色");
            unsigned r = 0, g = 0, b = 0, a = 255;
            if (key == "color") {
                FPDFPageObj_GetFillColor(obj, &r, &g, &b, &a);
                require(FPDFPageObj_SetFillColor(obj, c.red(), c.green(), c.blue(), a), "无法设置填充色");
            } else {
                FPDFPageObj_GetStrokeColor(obj, &r, &g, &b, &a);
                require(FPDFPageObj_SetStrokeColor(obj, c.red(), c.green(), c.blue(), a), "无法设置描边色");
            }
        }
        if (arg.contains("weight"))
            require(FPDFPageObj_SetStrokeWidth(obj, std::clamp(arg["weight"].toDouble(), .05, 96.)), "无法设置线宽");
    }

    void apply(const Obj &arg) {
        auto p = page();
        int index = arg["index"].toInt(-1);
        const auto op = arg["action"].toString();
        const bool add = op == "addText" || op == "addRect" || op == "addImage";
        auto obj = index >= 0 && !add && index < FPDFPage_CountObjects(p) ? FPDFPage_GetObject(p, index) : nullptr;
        require(obj || add, "请先选择一个页面对象");
        auto cleanup = qScopeGuard([&] { if (add && obj) FPDFPageObj_Destroy(obj); });
        const auto type = obj ? FPDFPageObj_GetType(obj) : 0;
        const auto size = float(std::clamp(arg["size"].toDouble(14), 0.5, 1000.));
        const auto content = arg["text"].toString();
        const auto center = toPage(.5, .5);
        const auto width = FPDF_GetPageWidth(p);
        const auto height = FPDF_GetPageHeight(p);
        bool checkText = false;
        if (op == "paragraph") {
            require(copyText && type == FPDF_PAGEOBJ_TEXT, "无法编辑该文字对象");
            const auto replacement=arg.contains("assetId") ?
                paragraph::embeddedFont(doc,assets.value(arg["assetId"].toInt())) : nullptr;
            const auto closeFont=qScopeGuard([&] { if (replacement) FPDFFont_Close(replacement); });
            const auto lines=paragraph::replace(doc,p,arg,replacement,[&](int offset){return load(current+offset);});
            for (int which=0;which<=lines.last().page;++which) {
                const auto output=load(current+which);
                require(FPDFPage_GenerateContent(output), "无法生成新的页面内容");
                const auto text = FPDFText_LoadPage(output);
                const auto release = qScopeGuard([&] { if (text) FPDFText_ClosePage(text); });
                const auto inferred=generatedSpaces(text);
                for (const auto &line : lines) if (line.page==which)
                    require(text && line.object && matchesText(line.object,text,line.contents,inferred),
                            "所选字体无法完整表示段落，已保留原文");
            }
            selected = index;
            return;
        } else if (op == "delete") {
            require(FPDFPage_RemoveObject(p, obj), "无法移除此对象");
            FPDFPageObj_Destroy(obj);
            obj = nullptr;
            index = -1;
        } else if (op == "addText" || op == "text") {
            require(add || (copyText && type == FPDF_PAGEOBJ_TEXT), "无法编辑该文字对象");
            require(!content.isEmpty() && content.size() <= 16384 && !content.contains(QChar::Null)
                    && !content.contains('\n') && !content.contains('\r'), "请输入一行文字");
            if (add) {
                if (!arg.contains("assetId")) {
                    obj = FPDFPageObj_NewTextObj(doc, "Helvetica", size);
                } else {
                    const auto font=paragraph::embeddedFont(doc,assets.value(arg["assetId"].toInt()));
                    obj = FPDFPageObj_CreateTextObj(doc, font, size);
                    FPDFFont_Close(font);
                }
                require(obj, "无法新建文字对象");
                FS_MATRIX at{1, 0, 0, 1, float(center.x() - width * .2), float(center.y())};
                require(FPDFPageObj_SetMatrix(obj, &at), "无法放置文字");
            } else if (arg.contains("size")) {
                require(FPDFTextObj_SetFontSize(obj, size), "无法修改字号");
            }
            require(FPDFText_SetText(obj, wide(content)), "原字体无法显示这些文字");
            paintObject(obj, arg);
            checkText = true;
        } else if (op == "image" || op == "addImage") {
            require(add || type == FPDF_PAGEOBJ_IMAGE, "请选择图片对象");
            QBuffer source;
            source.setData(assets.value(arg["assetId"].toInt()));
            source.open(QIODevice::ReadOnly);
            QImageReader reader(&source);
            reader.setAutoTransform(true);
            const auto dim = reader.size();
            require(dim.isValid() && qint64(dim.width()) * dim.height() <= 32000000, "图片无法打开或超过 3200 万像素");
            auto image = reader.read().convertToFormat(QImage::Format_ARGB32);
            require(!image.isNull(), "图片解码失败");
            if (add) {
                obj = FPDFPageObj_NewImageObj(doc);
                require(obj, "无法创建图片对象");
            }
            auto bm = FPDFBitmap_CreateEx(image.width(), image.height(), FPDFBitmap_BGRA, image.bits(), image.bytesPerLine());
            require(bm, "无法创建位图");
            auto drop = qScopeGuard([&] { FPDFBitmap_Destroy(bm); });
            require(FPDFImageObj_SetBitmap(&p, 1, obj, bm), "无法写入图片");
            if (add) {
                const double ratio = qMin(width * .5 / image.width(), height * .5 / image.height());
                const double w = image.width() * ratio, h = image.height() * ratio;
                FS_MATRIX at{float(w), 0, 0, float(h), float(center.x() - w/2), float(center.y() - h/2)};
                require(FPDFPageObj_SetMatrix(obj, &at), "无法放置图片");
            }
        } else if (op == "addRect") {
            obj = FPDFPageObj_CreateNewRect(center.x() - width * .1, center.y() - height * .05, width * .2, height * .1);
            require(obj && FPDFPath_SetDrawMode(obj, FPDF_FILLMODE_NONE, 1), "无法添加矩形");
            paintObject(obj, arg);
        } else if (op == "style") {
            require(type == FPDF_PAGEOBJ_TEXT || type == FPDF_PAGEOBJ_PATH, "请选择文字或路径");
            paintObject(obj, arg);
        } else if (op == "transform") {
            float l, b, r, t;
            require(FPDFPageObj_GetBounds(obj, &l, &b, &r, &t), "无法取得对象位置");
            const double scale = std::clamp(arg["scale"].toDouble(1), .01, 100.);
            const double angle = -qDegreesToRadians(std::clamp(arg["rotate"].toDouble(), -360., 360.));
            const double a = scale * std::cos(angle), s = scale * std::sin(angle);
            const double x = (l + r)*.5, y = (b + t)*.5;
            const double dx = std::clamp(arg["dx"].toDouble(), -10000., 10000.);
            const double dy = std::clamp(arg["dy"].toDouble(), -10000., 10000.);
            // The UI's positive axes point right and down, including rotated pages.
            const auto offset = toPage(.5 + dx / width, .5 + dy / height) - center;
            FS_MATRIX matrix{float(a), float(s), float(-s), float(a),
                             float(x - a*x + s*y + offset.x()), float(y - s*x - a*y + offset.y())};
            require(FPDFPageObj_TransformF(obj, &matrix), "此对象无法变换");
        } else throw QString("未知编辑操作");
        if (add) {
            FPDFPage_InsertObject(p, obj);
            cleanup.dismiss();
            index = FPDFPage_CountObjects(p) - 1;
            require(index >= 0 && FPDFPage_GetObject(p, index) == obj, "无法插入对象");
        }
        require(FPDFPage_GenerateContent(p), "无法生成新的页面内容");
        if (checkText) {
            auto text = FPDFText_LoadPage(p);
            auto release = qScopeGuard([&] { if (text) FPDFText_ClosePage(text); });
            require(text && matchesText(obj,text,content,generatedSpaces(text)),
                    "字体缺少所需字符或编码不兼容。可添加文字并选择支持这些字符的 TTF 字体。");
        }
        selected = index;
    }

    void restore() {
        const int last = current;
        close();
        start();
        for (const auto &item : std::as_const(undo)) {
            if (item["page"].toInt() != current) show(item["page"].toInt());
            renderSize();
            apply(item);
        }
        if (last != current) show(last);
    }

    void edit(Obj item) {
        require(!interactive && undo.size() < 250, "本次编辑已达上限，请导出后继续");
        if (item.contains("asset")) {
            QFile file;
            attachReadOnly(file, item.take("asset").toInteger());
            require(file.size() > 0 && file.size() <= (64 << 20), "无法读取素材");
            const auto value = file.readAll();
            require(value.size() == file.size(), "素材读取不完整");
            const auto id = item["id"].toInt();
            assets.insert(id, value);
            item["assetId"] = id;
        }
        item["page"] = current;
        try { apply(item); }
        catch (const QString &) { assets.remove(item["id"].toInt()); restore(); throw; }
        if (savedAt > undo.size()) savedAt = -1;
        undo.append(item);
        for (const auto &entry:std::as_const(redo)) assets.remove(entry["id"].toInt());
        redo.clear();
    }

    void click(const Obj &arg) {
        require(form, "请先开启交互表单");
        const auto at = toPage(arg["x"].toDouble(), arg["y"].toDouble());
        field = FPDFPage_HasFormFieldAtPoint(form, page(), at.x(), at.y());
        FORM_OnMouseMove(form, page(), 0, at.x(), at.y());
        const bool handled = FORM_OnLButtonDown(form, page(), 0, at.x(), at.y());
        FORM_OnLButtonUp(form, page(), 0, at.x(), at.y());
        // On a foreground XFA page PDFium can dispatch a click while its
        // AcroForm-only hit test returns -1. Confirm an editable selection.
        if (xfa && handled && field < 0 && FORM_SelectAllText(form, page()))
            field = FPDF_FORMFIELD_XFA_TEXTFIELD;
        if (field > 0 && !isText()) changed = true;
    }
    bool isText() const {
        return field == FPDF_FORMFIELD_TEXTFIELD || field == FPDF_FORMFIELD_COMBOBOX
            || field == FPDF_FORMFIELD_XFA_TEXTFIELD || field == FPDF_FORMFIELD_XFA_COMBOBOX;
    }

    void fill(const Obj &arg) {
        require(form && isText(), "请点击可输入的表单字段");
        const auto content = arg["text"].toString();
        require(content.size() <= 65535 && !content.contains(QChar::Null), "输入内容过长或无效");
        const auto focusedValue = [this] {
            return readWide([&](FPDF_WCHAR *out, unsigned long bytes) {
                return FORM_GetFocusedText(form, page(), out, bytes);
            });
        };
        const auto before = focusedValue();
        FORM_SelectAllText(form, page());
        FORM_ReplaceSelection(form, page(), wide(content));
        const auto after = focusedValue();
        if (after == before && !content.isEmpty() && content != before)
            throw QString("此字段未接受输入。请检查只读限制、格式或脚本条件。");
        FORM_ForceToKillFocus(form);
        if (after != content) alerts.append("字段实际值可能受长度、格式或文档脚本限制，请检查预览。");
        changed = true;
        field = -1;
    }

    void renderSize() {
        const double w = FPDF_GetPageWidth(page()), h = FPDF_GetPageHeight(page());
        require(w > 0 && h > 0 && w < 1e7 && h < 1e7, "无效的 PDF 页面大小");
        const auto scale = qMin(3., 1800. / qMax(w, h));
        imgW = qMax(1, qRound(w * scale));
        imgH = qMax(1, qRound(h * scale));
    }
    Obj snapshot() {
        renderSize();
        QImage img(imgW, imgH, QImage::Format_RGB32);
        img.fill(Qt::white);
        auto bm = FPDFBitmap_CreateEx(imgW, imgH, FPDFBitmap_BGRx, img.bits(), img.bytesPerLine());
        require(bm, "无法创建预览");
        auto free = qScopeGuard([&] { FPDFBitmap_Destroy(bm); });
        FPDF_RenderPageBitmap(bm, page(), 0, 0, imgW, imgH, 0, FPDF_ANNOT);
        if (form || preview) FPDF_FFLDraw(form ? form : preview, bm, page(), 0, 0, imgW, imgH, 0, FPDF_ANNOT);
        // Only packed BGRX pixels cross the pipe. The UI never invokes
        // an image decoder on bytes supplied by the document process.
        const auto plane=QByteArray::fromRawData(reinterpret_cast<const char*>(img.constBits()),img.sizeInBytes());
        Obj previewPixels{{"w",imgW},{"h",imgH},{"data",QString::fromLatin1(plane.toBase64())}};
        Obj result{{"image", previewPixels}, {"width", FPDF_GetPageWidth(page())},
                   {"height", FPDF_GetPageHeight(page())}, {"page", current}, {"count", count()},
                   {"xfa", xfa}, {"interactive", interactive}, {"canUndo", !undo.empty()}, {"canRedo", !redo.empty()},
                   {"selected", selected}, {"field", field}, {"textField", isText()}, {"copyText", copyText},
                   {"changed", interactive ? changed : savedAt != undo.size()}};
        if (!form) result["objects"] = objects();
        if (!alerts.isEmpty()) result["alert"] = alerts.join("\n");
        alerts.clear();
        return result;
    }

    Obj run(const Obj &arg) {
        const auto cmd = arg["cmd"].toString();
        if (cmd == "open") open(arg);
        else {
            require(doc && page(), "请重新打开文档");
            if (cmd == "page") show(arg["page"].toInt(-1));
            else if (cmd == "edit" && !form) edit(arg);
            else if (cmd == "undo" && !form && !undo.isEmpty()) {
                redo.append(undo.takeLast());
                current = redo.last()["page"].toInt();
                restore();
            } else if (cmd == "redo" && !form && !redo.isEmpty()) {
                current = redo.last()["page"].toInt();
                undo.append(redo.takeLast());
                restore();
            } else if (cmd == "click") click(arg);
            else if (cmd == "fill") fill(arg);
            else if (cmd == "save") {
                if (form) FORM_ForceToKillFocus(form);
                Writer writer(arg["id"].toInt());
                require(FPDF_SaveAsCopy(doc, &writer, FPDF_INCREMENTAL), "生成增量副本失败");
                writer.flush();
                return Obj{{"written", true}};
            } else if (cmd == "committed") {
                changed = false;
                savedAt = undo.size();
                return Obj{{"committed", true}};
            } else throw QString("操作不可用");
        }
        return snapshot();
    }
};
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setLibraryPaths({QCoreApplication::applicationDirPath()});
    QImageReader::setAllocationLimit(160);
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    FPDF_LIBRARY_CONFIG config{};
    config.version = 7;
    config.m_IsolatePerDocument = 1;
    FPDF_InitLibraryWithConfig(&config);
    auto shutdown = qScopeGuard([] { FPDF_DestroyLibrary(); });
    Session session;
    QFile in;
    in.open(stdin, QFile::ReadOnly);
    int previous = 0;
    for (;;) {
        const auto line = in.readLine(mread::pdfipc::maxRequest);
        if (line.isEmpty() || !line.endsWith('\n')) break;
        const auto arg = QJsonDocument::fromJson(line).object();
        if (!mread::pdfipc::request(arg) || arg["id"].toInt() <= previous ||
            ((previous == 0) != (arg["cmd"] == "open"))) break;
        previous = arg["id"].toInt();
        Obj out;
        try {
            out = session.run(arg);
        } catch (const QString &error) { out = Obj{{"error", error}}; }
        out["id"] = previous;
        reply(out);
        std::fflush(stdout);
    }
    // The standalone XFA SDK calls a V8 testing-only GC during teardown.
    // No V8 symbols are exported to enable that hook. All writes are closed
    // above, so release the isolated process as a unit when the session ends.
    if (session.xfa) std::_Exit(0);
}
