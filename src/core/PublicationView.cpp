#include "PublicationView.h"
#include "AnnotationColors.h"
#include "PublicationTextMap.h"
#include "ReaderEngine.h"
#include "ReaderDocument_p.h"
#include <QFile>
#include <QJsonObject>
#include <QRegularExpression>
#include "ZipArchive.h"
#include "ReadChannel.h"
#include "UiText.h"
#include "TextUtils.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QTextBlock>
#include <QUuid>
#include <QUrl>
#include <QWindow>
#include <cmath>
#ifdef MOREAD_WEBVIEW
#include <qt_windows.h>
#include <shlwapi.h>
#include <wrl.h>
#include <WebView2.h>
#if defined(_MSC_VER) && !defined(__clang__)
// Qt supplies a fallback __has_attribute for MSVC. WebView2 treats its
// mere presence as support for clang annotation syntax.
#pragma push_macro("__has_attribute")
#undef __has_attribute
#include <WebView2EnvironmentOptions.h>
#pragma pop_macro("__has_attribute")
#else
#include <WebView2EnvironmentOptions.h>
#endif
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Callback;
#endif

namespace mread {
using namespace Qt::StringLiterals;
namespace {
#ifdef MOREAD_WEBVIEW
QString fromCom(LPWSTR value)
{
    const auto result=QString::fromWCharArray(value);
    CoTaskMemFree(value);
    return result;
}

QString resourceType(const QString &path)
{
    const auto ext=path.section(QLatin1Char('.'),-1).toLower();
    static const QMap<QString,QString> known={
        {QStringLiteral("xhtml"),QStringLiteral("application/xhtml+xml")},
        {QStringLiteral("xht"),QStringLiteral("application/xhtml+xml")},
        {QStringLiteral("html"),QStringLiteral("text/html")},
        {QStringLiteral("htm"),QStringLiteral("text/html")},
        {QStringLiteral("css"),QStringLiteral("text/css")},
        {QStringLiteral("svg"),QStringLiteral("image/svg+xml")},
        {QStringLiteral("svgz"),QStringLiteral("image/svg+xml")},
        {QStringLiteral("ttf"),QStringLiteral("font/ttf")},
        {QStringLiteral("ttc"),QStringLiteral("font/collection")},
        {QStringLiteral("otf"),QStringLiteral("font/otf")},
        {QStringLiteral("woff"),QStringLiteral("font/woff")},
        {QStringLiteral("woff2"),QStringLiteral("font/woff2")}};
    if (known.contains(ext)) return known.value(ext);
    const auto type=QMimeDatabase().mimeTypeForFile(path,QMimeDatabase::MatchExtension).name();
    if (type.startsWith(QStringLiteral("image/")) || type.startsWith(QStringLiteral("font/"))) return type;
    return {};
}

// Translate the EPUB 3 prefixed names Chromium no longer recognises.
// Restrict substitutions to CSS declarations, never prose or data URLs.
QString epubCss(QString css)
{
    if (!css.contains(QStringLiteral("-epub-"),Qt::CaseInsensitive)) return css;
    static const auto flags=QRegularExpression::CaseInsensitiveOption;
    static const QRegularExpression combine(
        QStringLiteral(R"(((?:^|[{;])\s*)-epub-text-combine\s*:\s*horizontal\b)"),flags);
    static const QRegularExpression aliases(QStringLiteral(
        R"(((?:^|[{;])\s*)-epub-(writing-mode|text-orientation|text-emphasis(?:-style|-color|-position)?|hyphens|line-break|word-break|text-align-last|ruby-position|text-underline-position)(\s*:))"),flags);
    static const QRegularExpression orientation(
        QStringLiteral(R"(((?:^|[{;])\s*)text-orientation\s*:\s*vertical-right\b)"),flags);
    css.replace(combine,QStringLiteral("\\1text-combine-upright:all"));
    css.replace(aliases,QStringLiteral("\\1\\2\\3"));
    return css.replace(orientation,QStringLiteral("\\1text-orientation:mixed"));
}

QString inlineEpubCss(QString text)
{
    if (!text.contains(QStringLiteral("-epub-"),Qt::CaseInsensitive)) return text;
    static const QRegularExpression styles(QStringLiteral(
        R"re((<style\b[^>]*>)(.*?)(</style\s*>)|(\sstyle\s*=\s*")([^"]*)(")|(\sstyle\s*=\s*')([^']*)('))re"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    QString converted;
    qsizetype start=0;
    auto matches=styles.globalMatch(text);
    while (matches.hasNext()) {
        const auto m=matches.next();
        const int group=m.hasCaptured(2)?2:m.hasCaptured(5)?5:8;
        converted+=QStringView(text).mid(start,m.capturedStart(group)-start);
        converted+=epubCss(m.captured(group));
        start=m.capturedEnd(group);
    }
    converted+=QStringView(text).mid(start);
    return converted;
}

constexpr auto headers=L"\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n"
    L"Referrer-Policy: no-referrer\r\nX-DNS-Prefetch-Control: off\r\n"
    L"Content-Security-Policy: default-src 'none'; script-src 'none'; style-src 'self' 'unsafe-inline'; "
    L"img-src 'self' data:; font-src 'self' data:; base-uri 'none'; object-src 'none'; "
    L"form-action 'none'; frame-src 'none'; connect-src 'none'; worker-src 'none'; frame-ancestors 'none'\r\n";

#endif
}

struct PublicationView::Session : std::enable_shared_from_this<Session> {
    QPointer<PublicationView> owner;
    QPointer<QWindow> window;
    QStringList names, paths;
    QList<bool> fixed;
    QHash<QString,QString> types;
    QList<QSizeF> viewports;
    QJsonArray bookmark;
    QString excerpt;
    using Range = PublicationTextMap::Range;
    PublicationTextMap mapping;
    TextProjection projection;
    Range selection, focus;
    int sourceOffset=-1, painted=0;
    QString feedback, selected;
    bool indexDirty=true, marksDirty=true, explicitFocus=false, clearSelection=false, selectFocus=false;
    int readerChapter=0, readerPage=0;
    qint64 readerOffset=-1;
    bool spinePage=true, outstanding=false, vertical=false, rtl=false, rightToLeft=false;
    bool readerStyle=false, canBack=false;
    void remember() const {
        if (!ready || !spinePage) return;
        QSettings prefs;
        prefs.setValue(key+QStringLiteral("chapter"),chapter);
        prefs.setValue(key+QStringLiteral("position"),position);
        prefs.setValue(key+QStringLiteral("path"),QJsonDocument(bookmark).toJson(QJsonDocument::Compact));
        prefs.setValue(key+QStringLiteral("readerChapter"),readerChapter);
        prefs.setValue(key+QStringLiteral("readerPage"),readerPage);
        prefs.setValue(key+u"readerOffset"_s,readerOffset);
    }
    int chapter=0, leaf=1, leaves=1, header=0;
    double zoom=1, position=0;
    bool paged=true, ready=false, loading=false;
    QString key, host;
    ZipArchive archive;
    std::shared_ptr<ReadChannel> source;
    qint64 entrySize(const QString &name) const {
        if (!source) return archive.entrySize(name);
        return source->call({{u"cmd"_s,u"entrySize"_s},{u"key"_s,name}}).value(u"length"_s,-1).toLongLong();
    }
#ifdef MOREAD_WEBVIEW
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    quint64 serial=0;
    UINT64 navigation=0;
    qint64 budget=0;
    QTimer watch;
    ~Session() {
        if (controller) controller->Close();
    }
    void notify() { if (owner) emit owner->changed(); }
    void interactions() { if (owner) emit owner->interactionChanged(); }
    void resetIndex(bool keepFocus=false) {
        mapping={};
        projection={};
        indexDirty=marksDirty=true;
        selection={};
        selected.clear();
        feedback.clear();
        sourceOffset=-1;
        painted=0;
        clearSelection=false;
        if (!keepFocus) {
            focus={};
            explicitFocus=false;
            selectFocus=false;
        }
        interactions();
    }
    bool loadProjection() {
        if (!owner || !spinePage || isFixed()) return false;
        auto *reader=owner->m_reader;
        if (!reader->m_book || reader->fixedLayout() || chapter<0 || chapter>=int(reader->m_docs.size())) return false;
        if (reader->m_incremental && reader->layoutChapter(chapter)) reader->updatePaginationIndex(true);
        if (!owner || !reader->m_docs[chapter]) return false;
        projection=reader->m_docs[chapter]->projection;
        return true;
    }
    QJsonArray highlights() const {
        QJsonArray list;
        if (!owner || !mapping.available()) return list;
        const auto *reader=owner->m_reader;
        auto append=[&](int first, int last, int style, const QString &rgb = {}) {
            if (list.size()>=800 || first<0 || last<=first || last>projection.text().size()) return;
            const auto span=mapping.toDom(first,last);
            if (span.valid()) list.append(QJsonArray{span.first,span.last,style,rgb});
        };
        auto searchHit=[&](int i, int style) {
            if (i<0 || i>=reader->m_hits.size()) return;
            const auto &hit=reader->m_hits.at(i);
            if (hit.chapter!=chapter || hit.imageText || hit.pos<0) return;
            append(projection.toSource(hit.pos),projection.toSource(hit.pos+hit.length),style);
        };
        searchHit(reader->m_currentSearchIndex,7);
        for (const auto &mark:reader->m_annotations) {
            if (mark.chapter!=chapter || mark.isInk() || mark.page>=0) continue;
            const int style=mark.type==u"note"?5:mark.type==u"underline"?4:
                mark.color==u"pink"?3:mark.color==u"blue"?2:mark.color==u"green"?1:0;
            const auto rgb = style >= 4 || AnnotationColors::isRgb(mark.color)
                ? reader->annotationColor(mark.color).name() : QString();
            if (!mark.sourceRanges.isEmpty()) {
                for (const auto &[a,b]:mark.sourceRanges) append(a,b,style,rgb);
            } else if (mark.locator.textOffset>=0 && mark.locator.textOffset<=projection.text().size() &&
                       mark.locator.sourceLength>0 && mark.locator.sourceLength<=projection.text().size()-mark.locator.textOffset) {
                const int start=int(mark.locator.textOffset);
                append(start,start+mark.locator.sourceLength,style,rgb);
            } else if (mark.pos>=0 && mark.length>0 && mark.length<=INT_MAX-mark.pos) {
                append(projection.toSource(mark.pos),projection.toSource(mark.pos+mark.length),style,rgb);
            }
        }
        for (int i=0;i<reader->m_hits.size() && list.size()<800;++i)
            if (i!=reader->m_currentSearchIndex) searchHit(i,6);
        return list;
    }
    bool consumeIndex(const QJsonObject &result) {
        if (!indexDirty || !result.contains(u"chapterText"_s)) return false;
        indexDirty=false;
        const auto text=result.value(u"chapterText"_s).toString();
        if (!text.isEmpty() && text.size()<=1500000 && loadProjection()) {
            const auto *reader=owner->m_reader;
            QVector<PublicationTextMap::Landmark> anchors;
            const auto raw=result.value(u"chapterAnchors"_s).toArray();
            if (raw.size()<=4096 && reader->m_book && chapter<reader->m_book->chapters.size()) {
                const auto &blocks=reader->m_book->chapters.at(chapter).anchorBlocks;
                for (const auto &entry:raw) {
                    const auto data=entry.toArray();
                    if (data.size()!=3 || !data[0].isString()) continue;
                    const int index=blocks.value(data[0].toString(),-1);
                    if (index<0) continue;
                    const auto block=reader->m_docs[chapter]->findBlockByNumber(index);
                    if (!block.isValid() || block.length()<=1) continue;
                    anchors.append(PublicationTextMap::Landmark{{projection.toSource(block.position()),
                                     projection.toSource(block.position()+block.length()-1)},
                                    {data[1].toInt(-1),data[2].toInt(-1)}});
                }
            }
            mapping.build(projection.text(),text,anchors);
        }
        marksDirty=true;
        return true;
    }
    void consumeSelection(const QJsonObject &result, bool force) {
        const auto raw=result.value(u"selection"_s).toArray();
        Range range;
        if (raw.size()==2) {
            const int start=raw.at(0).toInt(-1), end=raw.at(1).toInt(-1);
            if (start>=0 && end>start && end-start<=16384)
                range=mapping.toSource(start,end);
        }
        const int count=result.value(u"markCount"_s).toInt();
        const int offset=result.value(u"offset"_s).toInt(-1);
        sourceOffset=-1;
        if (offset>=0 && offset<1500000) {
            for (int n=1;n<=6 && sourceOffset<0;++n)
                sourceOffset=mapping.toSource(offset,offset+n).first;
        }
        if (force || range!=selection || painted!=count || (!raw.isEmpty() && !range.valid() && feedback.isEmpty())) {
            if (range!=selection) feedback.clear();
            selection=range;
            painted=count;
            selected=range.valid()?projection.text().mid(range.first,range.last-range.first).trimmed():QString{};
            if (!raw.isEmpty() && !range.valid())
                feedback=uiTr("无法唯一定位选区，请缩短选区或改选相邻文字");
            interactions();
        }
    }
    void error(const QString &message) {
        if (!owner) return;
        ++serial;
        ready=loading=outstanding=false;
        if (controller) controller->put_IsVisible(FALSE);
        owner->m_error=message;
        notify();
    }
    QString path(const QString &uri) const {
        const QUrl url(uri,QUrl::StrictMode);
        if (!url.isValid() || url.host()!=host || url.scheme()!=u"https" || !url.userInfo().isEmpty() ||
            url.port()!=-1 || !url.path().startsWith(QLatin1Char('/'))) return {};
        const auto local=url.path(QUrl::FullyDecoded).mid(1);
        if (local.isEmpty() || local.size()>2048 || local.contains(QLatin1Char('\\')) ||
            local.contains(QChar::Null) || local.startsWith(QLatin1Char('/')) ||
            local.contains(QLatin1Char(':')) || QDir::cleanPath(local)!=local ||
            local.startsWith(QStringLiteral("../"))) return {};
        return local;
    }
    QString media(const QString &resource) const {
        // OPF media types take precedence for extensionless resources. Only
        // recognised, canonical MIME strings ever enter a response header.
        const auto declared=types.value(resource);
        if (declared==u"application/vnd.ms-opentype" || declared==u"application/x-font-opentype")
            return QStringLiteral("font/otf");
        if (declared==u"application/font-woff") return QStringLiteral("font/woff");
        if (declared==u"application/x-font-truetype" || declared==u"application/x-font-ttf")
            return QStringLiteral("font/ttf");
        static const QRegularExpression allowed(QStringLiteral(
            "^(?:application/xhtml\\+xml|text/(?:html|css)|image/(?:png|jpeg|gif|webp|svg\\+xml|avif|bmp|tiff)|font/(?:woff2?|otf|ttf|collection))\\z"));
        if (declared.size()<=40 && allowed.match(declared).hasMatch()) return declared;
        return resourceType(resource);
    }
    bool page(const QString &name) const {
        if (name.isEmpty() || entrySize(name)<=0) return false;
        const auto type=media(name);
        return type==u"application/xhtml+xml" || type==u"text/html" ||
            (type.startsWith(u"image/") && paths.contains(name));
    }
    HRESULT serve(ICoreWebView2WebResourceRequestedEventArgs *args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        LPWSTR raw=nullptr, method=nullptr;
        QString resource;
        if (SUCCEEDED(args->get_Request(&request)) && request && SUCCEEDED(request->get_Uri(&raw))) {
            resource=path(fromCom(raw));
            if (FAILED(request->get_Method(&method)) || fromCom(method)!=u"GET") resource.clear();
        }
        auto type=media(resource);
        const auto size=resource.isEmpty()?-1:entrySize(resource);
        bool valid=false;
        QByteArray data;
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
        args->get_ResourceContext(&context);
        const bool main=context==COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT;
        if (!resource.isEmpty() && !type.isEmpty() && size>0 && size<=(48<<20) && size+budget<=(240<<20)) {
            if (main && type.startsWith(u"image/") && paths.contains(resource)) {
                // Use the same fitting algorithm for raster and standalone
                // SVG spine items. A nested SVG is treated as an image.
                data=QByteArrayLiteral("<!doctype html><html><head><style>body{margin:0}img{width:100%;height:100%;"
                                       "display:block;object-fit:contain}</style></head><body><img alt='' src='?asset'></body></html>");
                type=QStringLiteral("text/html; charset=utf-8");
                valid=true;
            } else {
                if (source) {
                    const auto result=source->call({{u"cmd"_s,u"entry"_s},{u"key"_s,resource}},&data);
                    valid=data.size()==size && result.value(u"length"_s).toLongLong()==size;
                } else data=archive.read(resource,&valid);
                budget+=data.size();
                if (valid && (type==u"text/css" || type==u"text/html" || type==u"application/xhtml+xml")) {
                    auto decoded=decodeText(data);
                    if (type==u"application/xhtml+xml" &&
                        (!decoded.left(4096).contains(QStringLiteral("http://www.w3.org/1999/xhtml")) ||
                         decoded.contains(QStringLiteral("&nbsp;"))))
                        type=QStringLiteral("text/html");
                    if (type==u"text/css") decoded=epubCss(decoded);
                    else decoded=inlineEpubCss(std::move(decoded));
                    data=decoded.toUtf8();
                    type+=QStringLiteral("; charset=utf-8");
                }
            }
        }
        if (!valid) { data.clear(); type=QStringLiteral("text/plain"); }
        ComPtr<IStream> stream;
        if (valid) stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.constData()),UINT(data.size())));
        const std::wstring response=L"Content-Type: "+type.toStdWString()+headers;
        ComPtr<ICoreWebView2WebResourceResponse> reply;
        const auto hr=environment->CreateWebResourceResponse(stream.Get(),valid?200:403,
            valid?L"OK":L"Forbidden",response.c_str(),&reply);
        if (FAILED(hr) || !reply) { view->Stop(); return E_FAIL; }
        return args->put_Response(reply.Get());
    }
    void bounds() {
        if (!window || !controller) return;
        RECT area{};
        GetClientRect(reinterpret_cast<HWND>(window->winId()),&area);
        area.top=qMin<LONG>(area.bottom,qRound(header*window->devicePixelRatio()));
        controller->put_Bounds(area);
        controller->NotifyParentWindowPositionChanged();
    }

    bool isFixed() const { return spinePage && fixed.value(chapter); }
    QString readerSheet() const {
        if (!owner || !readerStyle || isFixed()) return {};
        const auto *reader=owner->m_reader;
        const auto colors=reader->themeColors();
        auto family=reader->fontCssFamily();
        family.remove(QLatin1Char('}')).remove(QLatin1Char('{')).remove(QLatin1Char(';'));
        const auto sheet=QStringLiteral(
            "html,body{background-color:%1!important;color:%2!important;}"
            "html{font-size:%3px!important}body{font-family:%4!important;font-size:1rem!important;line-height:%5!important;}"
            "a{color:%6!important}\n")
            .arg(colors.value(QStringLiteral("paper")).value<QColor>().name(),
                 colors.value(QStringLiteral("text")).value<QColor>().name())
            .arg(reader->fontSize()).arg(family).arg(reader->lineHeight(),0,'f',2)
            .arg(colors.value(QStringLiteral("accent")).value<QColor>().name());
        return epubCss(sheet + reader->m_extensionCss + QLatin1Char('\n') + reader->customCss());
    }
    void scale() {
        if (controller) controller->put_ZoomFactor(isFixed()?1.:zoom);
    }
    // Only the fixed resource bundled with the application is executed.
    // The parameters (including optional stylesheet text) are JSON values.
    void layout(int command=0, bool reflow=false, bool anchor=false, int destination=0) {
        if (!owner || !view || !ready || loading) return;
        static const auto program=[] {
            QFile file(QStringLiteral(":/moread/epub/PublicationLayout.js"));
            return file.open(QIODevice::ReadOnly)?QString::fromUtf8(file.readAll()):QString();
        }();
        if (program.isEmpty()) return error(uiTr("无法载入原书排版组件"));
        const bool action=command || reflow || anchor || destination || focus.valid() || clearSelection;
        if (!action && outstanding) return;
        QString mode;
        if (readerStyle && !isFixed()) {
            const auto &preference=owner->m_reader->writingMode();
            if (preference==u"vertical") mode=QStringLiteral("vertical-rl");
            else if (preference==u"vertical-lr") mode=preference;
            else if (preference==u"horizontal") mode=QStringLiteral("horizontal-tb");
        }
        const auto viewport=viewports.value(chapter);
        QJsonObject options{{QStringLiteral("reflow"),reflow},{QStringLiteral("paged"),paged},
            {QStringLiteral("fixed"),isFixed()},{QStringLiteral("move"),command},
            {QStringLiteral("anchor"),anchor},{QStringLiteral("position"),position},
            {QStringLiteral("path"),bookmark},{QStringLiteral("seek"),destination},
            {QStringLiteral("zoom"),zoom},{QStringLiteral("width"),viewport.width()},
            {QStringLiteral("height"),viewport.height()},{QStringLiteral("mode"),mode}};
        if (reflow) options.insert(QStringLiteral("css"),readerSheet());
        if (indexDirty && !isFixed() && spinePage) {
            options.insert(u"index"_s,true);
        } else if (mapping.available()) {
            if (marksDirty) {
                options.insert(u"marks"_s,highlights());
                marksDirty=false;
            }
            if (focus.valid()) {
                const auto target=mapping.toDom(focus.first,focus.last);
                if (target.valid()) {
                    options.insert(u"focus"_s,QJsonArray{target.first,target.last});
                    options.insert(u"selectFocus"_s,selectFocus);
                } else if (explicitFocus) {
                    feedback=uiTr("无法在原书中唯一定位该段，已保留常规阅读器中的位置");
                    interactions();
                }
                focus={};
                explicitFocus=false;
            }
        } else if (focus.valid()) {
            if (explicitFocus) {
                feedback=uiTr("本节没有可映射的原书文字");
                interactions();
            }
            focus={};
            explicitFocus=false;
        }
        if (clearSelection) {
            options.insert(u"clearSelection"_s,true);
            clearSelection=false;
        }
        const auto js=program + QLatin1Char('(') + QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact)) + QLatin1Char(')');
        const auto ticket=++serial;
        outstanding=true;
        const auto hr=view->ExecuteScript(reinterpret_cast<LPCWSTR>(js.utf16()),
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>([weak=weak_from_this(),ticket,command,reflow]
                (HRESULT hr,LPCWSTR value)->HRESULT {
            const auto self=weak.lock();
            if (!self || !self->owner || self->serial!=ticket) return S_OK;
            self->outstanding=false;
            QJsonObject result;
            if (SUCCEEDED(hr) && value)
                result=QJsonDocument::fromJson(QString::fromWCharArray(value).toUtf8()).object();
            const auto leaf=result.value(QStringLiteral("leaf")).toInt();
            const auto pages=result.value(QStringLiteral("pages")).toInt();
            if (leaf<1 || pages<leaf || pages>10000000) {
                if (reflow) self->error(uiTr("此章节无法分页，请返回常规阅读模式"));
                return S_OK;
            }
            const auto vertical=result.value(QStringLiteral("vertical")).toBool();
            const auto rtl=result.value(QStringLiteral("rtl")).toBool();
            const bool changed=self->leaf!=leaf || self->leaves!=pages || self->vertical!=vertical;
            const auto previousOffset=self->sourceOffset;
            self->leaf=leaf;
            self->leaves=pages;
            self->vertical=vertical;
            self->rtl=rtl;
            self->rightToLeft=result.value(QStringLiteral("rightToLeft")).toBool();
            self->position=qBound(0.,result.value(QStringLiteral("position")).toDouble(),1.);
            self->bookmark=result.value(QStringLiteral("path")).toArray();
            if (self->bookmark.size()>48) self->bookmark={};
            self->excerpt=result.value(QStringLiteral("excerpt")).toString().left(48);
            const bool indexed=self->consumeIndex(result);
            self->consumeSelection(result,indexed);
            if (changed || reflow) self->notify();
            if (self->owner && self->spinePage && (reflow || previousOffset!=self->sourceOffset))
                emit self->owner->anchorChanged();
            if (reflow && self->owner) emit self->owner->loaded();
            if (result.value(QStringLiteral("edge")).toBool() && command && self->owner) {
                if (!self->spinePage && self->canBack) self->owner->back();
                else self->owner->jump(self->chapter+command,command<0);
            } else if (indexed && self->owner && self->serial==ticket) {
                self->layout();
            }
            return S_OK;
        }).Get());
        if (FAILED(hr)) {
            outstanding=false;
            error(uiTr("此章节无法分页，请返回常规阅读模式"));
        }
    }
    void navigate(int target,bool last,bool restore=false) {
        if (!view || target<0 || target>=paths.size()) return;
        QUrl url;
        url.setScheme(QStringLiteral("https")); url.setHost(host);
        url.setPath(QLatin1Char('/')+paths.at(target),QUrl::DecodedMode);
        if (!restore) {
            remember();
            position=last?1.:0.;
            bookmark={};
            excerpt.clear();
        }
        ++serial;
        resetIndex(restore);
        outstanding=false;
        chapter=target;
        spinePage=true;
        ready=false;
        loading=true;
        scale();
        notify();
        const auto u=url.toString(QUrl::FullyEncoded).toStdWString();
        if (FAILED(view->Navigate(u.c_str()))) error(uiTr("无法打开 EPUB 章节"));
    }
    bool setup(ICoreWebView2Controller *ctrl) {
        controller=ctrl;
        if (!controller || FAILED(controller->get_CoreWebView2(&view))) return false;
        ComPtr<ICoreWebView2Settings> settings;
        if (FAILED(view->get_Settings(&settings)) || FAILED(settings->put_IsScriptEnabled(FALSE)) ||
            FAILED(settings->put_IsWebMessageEnabled(FALSE)) || FAILED(settings->put_AreHostObjectsAllowed(FALSE)) ||
            FAILED(settings->put_AreDevToolsEnabled(FALSE)) || FAILED(settings->put_AreDefaultContextMenusEnabled(FALSE)) ||
            FAILED(settings->put_AreDefaultScriptDialogsEnabled(FALSE))) return false;
        settings->put_IsZoomControlEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        ComPtr<ICoreWebView2Settings3> keys;
        if (SUCCEEDED(settings.As(&keys))) keys->put_AreBrowserAcceleratorKeysEnabled(FALSE);
        ComPtr<ICoreWebView2Settings4> forms;
        if (SUCCEEDED(settings.As(&forms))) {
            forms->put_IsGeneralAutofillEnabled(FALSE);
            forms->put_IsPasswordAutosaveEnabled(FALSE);
        }
        ComPtr<ICoreWebView2_4> downloads;
        if (FAILED(view.As(&downloads))) return false;
        EventRegistrationToken token{};
        const auto weak=weak_from_this();
        ComPtr<ICoreWebView2Controller4> controller4;
        if (SUCCEEDED(controller.As(&controller4))) controller4->put_AllowExternalDrop(FALSE);
        ComPtr<ICoreWebView2_22> modern;
        const auto filter=SUCCEEDED(view.As(&modern)) ?
            modern->AddWebResourceRequestedFilterWithRequestSourceKinds(L"*",COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
                COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL) :
            view->AddWebResourceRequestedFilter(L"*",COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        if (FAILED(filter) ||
            FAILED(view->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
             [weak](ICoreWebView2*,ICoreWebView2WebResourceRequestedEventArgs *args)->HRESULT {
                if (auto self=weak.lock()) return self->serve(args);
                return E_ABORT;
             }).Get(),&token)) ||
            FAILED(view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
             [weak](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs *args)->HRESULT {
                 const auto self=weak.lock();
                 LPWSTR uri=nullptr;
                 if (!self || FAILED(args->get_Uri(&uri))) return args->put_Cancel(TRUE);
                 const auto local=self->path(fromCom(uri));
                 if (!self->page(local)) return args->put_Cancel(TRUE);
                 args->get_NavigationId(&self->navigation);
                 int index=self->paths.indexOf(local);
                 if (self->paths.value(self->chapter)==local) index=self->chapter;
                 if (!self->loading) {
                     self->remember();
                     self->resetIndex();
                     self->position=0.;
                     self->bookmark={};
                     self->excerpt.clear();
                 }
                 self->spinePage=index>=0;
                 if (index>=0) self->chapter=index;
                 ++self->serial;
                 self->outstanding=false;
                 self->loading=true;
                 self->ready=false;
                 self->budget=0;
                 self->scale();
                 self->notify();
                 return S_OK;
             }).Get(),&token)) ||
            FAILED(view->add_FrameNavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
              [](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs *a){return a->put_Cancel(TRUE);}).Get(),&token)) ||
            FAILED(view->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
              [](ICoreWebView2*,ICoreWebView2PermissionRequestedEventArgs *a){return a->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);}).Get(),&token)) ||
            FAILED(view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
              [](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs *a){return a->put_Handled(TRUE);}).Get(),&token)) ||
            FAILED(downloads->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
              [](ICoreWebView2*,ICoreWebView2DownloadStartingEventArgs *a){return a->put_Cancel(TRUE);}).Get(),&token))) return false;
        view->add_HistoryChanged(Callback<ICoreWebView2HistoryChangedEventHandler>(
          [weak](ICoreWebView2 *web,IUnknown*)->HRESULT {
              const auto self=weak.lock();
              BOOL back=FALSE;
              if (self && SUCCEEDED(web->get_CanGoBack(&back)) && self->canBack!=bool(back)) {
                  self->canBack=bool(back);
                  self->notify();
              }
              return S_OK;
          }).Get(),&token);
        view->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>(
          [weak](ICoreWebView2*,ICoreWebView2SourceChangedEventArgs *args)->HRESULT {
              BOOL document=TRUE;
              if (SUCCEEDED(args->get_IsNewDocument(&document)) && !document) {
                  if (const auto self=weak.lock(); self && self->owner) {
                      QTimer::singleShot(0,self->owner,[weak] {
                          if (const auto live=weak.lock()) live->layout(0,false,true);
                      });
                  }
              }
              return S_OK;
          }).Get(),&token);
        controller->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
          [weak](ICoreWebView2Controller*,ICoreWebView2AcceleratorKeyPressedEventArgs *args)->HRESULT {
              const auto self=weak.lock();
              COREWEBVIEW2_KEY_EVENT_KIND kind{};
              UINT code=0;
              if (!self || !self->owner || FAILED(args->get_KeyEventKind(&kind)) ||
                  kind!=COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || FAILED(args->get_VirtualKey(&code))) return S_OK;
              const bool ctrl=GetKeyState(VK_CONTROL)<0;
              if (GetKeyState(VK_MENU)<0 || GetKeyState(VK_SHIFT)<0) return S_OK;
              int turn=0;
              if (ctrl) {
                  if (code!=VK_OEM_PLUS && code!=VK_ADD && code!=VK_OEM_MINUS && code!=VK_SUBTRACT && code!='0' && code!='F')
                      return S_OK;
              } else if (code==VK_NEXT || code==VK_PRIOR) turn=code==VK_NEXT?1:-1;
              else if (self->paged && !self->isFixed() && (code==VK_LEFT || code==VK_RIGHT)) {
                  const bool reverse=self->vertical?self->rightToLeft:self->rtl;
                  turn=((code==VK_LEFT)==reverse)?1:-1;
              } else if (code!=VK_ESCAPE) return S_OK;
              args->put_Handled(TRUE);
              // WebView2 blocks synchronous API calls inside this event.
              QTimer::singleShot(0,self->owner,[weak,turn,code] {
                  const auto live=weak.lock();
                  if (!live || !live->owner) return;
                  if (turn) live->owner->step(turn);
                  else if (code=='F') emit live->owner->findRequested();
                  else if (code==VK_ESCAPE) {
                      if (live->window && !QMetaObject::invokeMethod(live->window,"dismiss"))
                          live->window->close();
                  }
                  else live->owner->configure(live->paged,code=='0'?1.:
                      live->zoom+((code==VK_ADD || code==VK_OEM_PLUS)?.1:-.1));
              });
              return S_OK;
          }).Get(),&token);
        view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
          [weak](ICoreWebView2*,ICoreWebView2ProcessFailedEventArgs*)->HRESULT {
              if (auto self=weak.lock()) self->error(uiTr("排版进程已退出，请关闭后重新打开"));
              return S_OK;
          }).Get(),&token);
        view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
          [weak](ICoreWebView2 *web,ICoreWebView2NavigationCompletedEventArgs *args)->HRESULT {
              const auto self=weak.lock();
              UINT64 id=0;
              if (!self || FAILED(args->get_NavigationId(&id)) || id!=self->navigation) return S_OK;
              BOOL ok=FALSE;
              args->get_IsSuccess(&ok);
              COREWEBVIEW2_WEB_ERROR_STATUS status{};
              args->get_WebErrorStatus(&status);
              if (!ok && status==COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) return S_OK;
              if (!ok) { self->error(uiTr("无法打开 EPUB 章节")); return S_OK; }
              LPWSTR raw=nullptr;
              const QUrl url(SUCCEEDED(web->get_Source(&raw)) ? fromCom(raw) : QString());
              self->loading=false;
              self->ready=true;
              self->controller->put_IsVisible(TRUE);
              if (self->owner) self->owner->m_error.clear();
              self->layout(0,true,url.hasFragment());
              self->notify();
              return S_OK;
          }).Get(),&token);
        scale();
        bounds();
        controller->put_IsVisible(TRUE);
        QObject::connect(&watch,&QTimer::timeout,&watch,[weak] {
            if (const auto self=weak.lock(); self && self->window && self->window->isVisible() &&
                (self->window->isActive() || (self->window->parent() && self->window->parent()->isActive())))
                self->layout();
        });
        watch.start(300);
        navigate(chapter,false,true);
        return true;
    }

    bool begin() {
        const auto folder=QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+QStringLiteral("/OriginalLayout");
        if (!QDir().mkpath(folder)) return false;
        const auto dir=QDir::toNativeSeparators(folder).toStdWString();
        auto options=Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
        if (!options) return false;
        options->put_AdditionalBrowserArguments(L"--disable-background-networking --disable-sync --disable-extensions --disable-component-update --disable-default-apps --no-first-run");
        return SUCCEEDED(CreateCoreWebView2EnvironmentWithOptions(nullptr,dir.c_str(),options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
             [weak=weak_from_this()](HRESULT hr,ICoreWebView2Environment *env)->HRESULT {
                const auto self=weak.lock();
                if (!self || !self->window) return S_OK;
                const auto failure=uiTr("无法启动原书排版，请检查 Microsoft Edge WebView2 运行库");
                ComPtr<ICoreWebView2Environment10> advanced;
                ComPtr<ICoreWebView2ControllerOptions> config;
                if (FAILED(hr) || !env || FAILED(env->QueryInterface(IID_PPV_ARGS(&advanced))) ||
                    FAILED(advanced->CreateCoreWebView2ControllerOptions(&config)) ||
                    FAILED(config->put_IsInPrivateModeEnabled(TRUE))) {
                    self->error(failure);
                    return S_OK;
                }
                self->environment=env;
                const auto hwnd=reinterpret_cast<HWND>(self->window->winId());
                const auto result=advanced->CreateCoreWebView2ControllerWithOptions(hwnd,config.Get(),
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                       [weak,failure](HRESULT status,ICoreWebView2Controller *ctrl)->HRESULT {
                          if (auto instance=weak.lock()) {
                              if (FAILED(status) || !instance->setup(ctrl)) instance->error(failure);
                          }
                          return S_OK;
                       }).Get());
                if (FAILED(result)) self->error(failure);
                return S_OK;
             }).Get()));
    }
#endif
};

PublicationView::PublicationView(ReaderEngine *engine) : QObject(engine),m_reader(engine)
{
#ifdef MOREAD_WEBVIEW
    const auto refresh=[this] {
        if (d && d->readerStyle && !d->isFixed()) { d->resetIndex(true); d->layout(0,true); }
    };
    connect(engine,&ReaderEngine::settingsChanged,this,refresh);
    connect(engine,&ReaderEngine::themeChanged,this,refresh);
    const auto refreshMarks=[this] {
        if (!d) return;
        d->marksDirty=true;
        if (!d->outstanding && d->ready && !d->indexDirty)
            QTimer::singleShot(0,this,[this] { if (d && d->marksDirty) d->layout(); });
    };
    connect(engine,&ReaderEngine::annotationsChanged,this,refreshMarks);
    connect(engine,&ReaderEngine::searchChanged,this,refreshMarks);
#endif
    connect(engine,&ReaderEngine::bookChanged,this,[this] { if (d) close(); else emit changed(); });
}
PublicationView::~PublicationView()
{
    if (d) d->remember();
    d.reset();
#ifdef MOREAD_WEBVIEW
    if (m_com) CoUninitialize();
#endif
}
bool PublicationView::supported() const {
#ifndef MOREAD_WEBVIEW
    return false;
#else
    return m_reader->m_book && m_reader->m_book->format==BookFormat::Epub && !m_reader->m_book->chapters.isEmpty();
#endif
}
bool PublicationView::active() const { return d && d->ready; }
QString PublicationView::message() const { return m_error; }
QStringList PublicationView::chapters() const { return d ? d->names : QStringList{}; }
int PublicationView::chapter() const { return d ? d->chapter : 0; }
int PublicationView::leaf() const { return d ? d->leaf : 1; }
int PublicationView::leaves() const { return d ? d->leaves : 1; }
double PublicationView::zoom() const { return d ? d->zoom : 1; }
bool PublicationView::paged() const { return !d || d->paged; }

bool PublicationView::fixed() const { return d && d->spinePage && d->fixed.value(d->chapter); }
bool PublicationView::vertical() const { return d && d->vertical; }
bool PublicationView::canBack() const { return d && d->canBack; }
bool PublicationView::readerStyle() const { return d && d->readerStyle; }
bool PublicationView::inSpine() const { return d && d->spinePage; }
QString PublicationView::selectionText() const { return d ? d->selected : QString{}; }
QString PublicationView::feedback() const { return d ? d->feedback : QString{}; }
bool PublicationView::linked() const { return d && d->mapping.available(); }
int PublicationView::painted() const { return d ? d->painted : 0; }
void PublicationView::setReaderStyle(bool value) {
    if (!d || d->readerStyle==value) return;
    d->readerStyle=value;
#ifdef MOREAD_WEBVIEW
    if (!d->isFixed()) { d->resetIndex(true); d->layout(0,true); }
#endif
    emit changed();
}
void PublicationView::seek(int leaf) {
#ifdef MOREAD_WEBVIEW
    if (d) d->layout(0,false,false,qBound(1,leaf,d->leaves));
#else
    Q_UNUSED(leaf)
#endif
}

void PublicationView::open(QObject *window,int header) {
    close();
    if (!supported()) return;
#ifdef MOREAD_WEBVIEW
    if (!m_com) m_com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
    d=std::make_shared<Session>();
    d->window=qobject_cast<QWindow*>(window);
    d->owner=this;
    d->header=qBound(0,header,220);
    d->key=QStringLiteral("epubCss/")+m_reader->bookId()+QLatin1Char('/');
    d->host=QUuid::createUuid().toString(QUuid::Id128)+QStringLiteral(".invalid");
    const auto &book=*m_reader->m_book;
    d->types=book.publicationMediaTypes;
    for (const auto &item : book.chapters) {
        const auto i=d->paths.size();
        d->paths.append(item.id);
        d->names.append(item.title.isEmpty()?item.id:item.title);
        d->fixed.append(item.publisherFixed || book.fixedLayout || bool(item.plate));
        d->viewports.append(item.plate ? item.plate->viewport :
            i<book.fixedPages.size()?book.fixedPages.at(i).viewport:QSizeF(0,0));
    }
    const int index=m_reader->fixedLayout()?m_reader->currentPage():m_reader->currentChapter();
    d->chapter=qBound(0,index,int(d->paths.size()-1));
    d->readerChapter=index;
    d->readerPage=m_reader->chapterPage();
    const auto opening=m_reader->currentLocation();
    d->readerOffset=opening.textOffset;
    if (!m_reader->fixedLayout() && m_reader->chapterPageCount()>1)
        d->position=double(d->readerPage-1)/(m_reader->chapterPageCount()-1);
    QSettings prefs;
    const auto saved=prefs.value(d->key+QStringLiteral("chapter"),-1).toInt();
    if (saved>=0 && saved<d->paths.size() &&
        prefs.value(d->key+QStringLiteral("readerChapter"),saved).toInt()==index &&
        prefs.value(d->key+u"readerOffset"_s,d->readerOffset).toLongLong()==d->readerOffset &&
        prefs.value(d->key+QStringLiteral("readerPage"),d->readerPage).toInt()==d->readerPage) {
        d->chapter=saved;
        d->position=qBound(0.,prefs.value(d->key+QStringLiteral("position"),0).toDouble(),1.);
        const auto path=prefs.value(d->key+QStringLiteral("path")).toByteArray();
        if (path.size()<=640) {
            const auto steps=QJsonDocument::fromJson(path).array();
            if (steps.size()<=48 && std::all_of(steps.cbegin(),steps.cend(),[](const QJsonValue &step) {
                return step.toInt(-1)>=0;
            })) d->bookmark=steps;
        }
    } else if (!m_reader->fixedLayout() && opening.textOffset>=0 && opening.textOffset<1500000) {
        const int target=opening.resourceId.toInt();
        if (target>=0 && target<d->paths.size()) {
            d->chapter=target;
            d->focus={int(opening.textOffset),int(opening.textOffset)+1};
        }
    }
    // An explicit native selection takes precedence over a saved scroll
    // position. Only transfer it if both boundaries round-trip exactly.
    const int selectedChapter=m_reader->m_selChapter;
    if (m_reader->hasSelection() && !m_reader->selectedIsImage() && !m_reader->fixedLayout() &&
        selectedChapter>=0 && selectedChapter<d->paths.size() && !d->fixed.at(selectedChapter) &&
        selectedChapter<int(m_reader->m_docs.size()) && m_reader->m_docs[selectedChapter]) {
        const auto &projection=m_reader->m_docs[selectedChapter]->projection;
        const int a=qMin(m_reader->m_selAnchor,m_reader->m_selPos);
        const int b=qMax(m_reader->m_selAnchor,m_reader->m_selPos);
        const int first=projection.toSource(a),last=projection.toSource(b);
        if (first>=0 && last>first && last-first<=16384 && last<=1500000 &&
            projection.toView(first)==a && projection.toView(last,true)==b) {
            d->chapter=selectedChapter;
            d->bookmark={};
            d->focus={first,last};
            d->explicitFocus=true;
            d->selectFocus=true;
        }
    }
    d->zoom=qBound(.5,prefs.value(d->key+QStringLiteral("zoom"),1.).toDouble(),3.);
    d->paged=prefs.value(d->key+QStringLiteral("columns"),true).toBool();
    d->readerStyle=prefs.value(d->key+QStringLiteral("readerStyle"),false).toBool();
    d->source=book.publication;
    const bool accessible=book.isolated ? (d->source && d->source->healthy()) : d->archive.open(book.sourcePath,&m_error);
    if (m_com && d->window && accessible && d->begin()) {
        emit changed(); return;
    }
    d.reset();
#else
    Q_UNUSED(header)
    Q_UNUSED(window)
#endif
    if (m_error.isEmpty()) m_error=uiTr("无法启动原书排版，请检查 Microsoft Edge WebView2 运行库");
    emit changed();
}

void PublicationView::close() {
    if (d) {
        QSettings prefs;
        d->remember();
        prefs.setValue(d->key+QStringLiteral("zoom"),d->zoom);
        prefs.setValue(d->key+QStringLiteral("columns"),d->paged);
        prefs.setValue(d->key+QStringLiteral("readerStyle"),d->readerStyle);
        d.reset();
    }
    m_error.clear();
    emit interactionChanged();
    emit changed();
}
void PublicationView::jump(int index,bool last) {
#ifdef MOREAD_WEBVIEW
    if (d) d->navigate(index,last);
#endif
}
void PublicationView::configure(bool columns,double scale) {
#ifdef MOREAD_WEBVIEW
    if (!d || !d->controller) return;
    d->paged=columns;
    d->zoom=qBound(.5,scale,3.);
    d->scale();
    d->layout(0,true);
    emit changed();
#endif
}
void PublicationView::resize(int header) {
    if (d && header>=0) d->header=qBound(0,header,220);
#ifdef MOREAD_WEBVIEW
    if (d) { d->bounds(); d->layout(0,true); }
#endif
}
void PublicationView::back() {
#ifdef MOREAD_WEBVIEW
    if (d && d->view && d->canBack) d->view->GoBack();
#endif
}
void PublicationView::step(int direction) {
#ifdef MOREAD_WEBVIEW
    if (d) d->layout(qBound(-1,direction,1));
#endif
}
void PublicationView::sync() {
    applyPosition(false);
}
bool PublicationView::syncExact() {
    return applyPosition(true);
}
bool PublicationView::applyPosition(bool exactOnly) {
    if (!active() || !supported() || !d->spinePage || d->loading) return false;
    const auto session=d;
    const int chapter=session->chapter;
    if (m_reader->fixedLayout()) {
        m_reader->goToPage(chapter);
    } else {
        if (exactOnly && session->sourceOffset<0) return false;
        if (m_reader->m_incremental && m_reader->layoutChapter(chapter))
            m_reader->updatePaginationIndex(true);
        if (d!=session) return false;
        int page=m_reader->pageForRatioInChapter(chapter,session->position);
        Locator anchor;
        if (chapter<int(m_reader->m_docs.size()) && m_reader->m_docs[chapter]) {
            const auto &projection=m_reader->m_docs[chapter]->projection;
            const auto &text=projection.text();
            int at=session->sourceOffset;
            const auto &excerpt=session->excerpt;
            if (at<0 && !exactOnly && excerpt.size()>=6) {
                const auto pos=text.indexOf(excerpt);
                if (pos>=0 && text.indexOf(excerpt,pos+1)<0) at=int(pos);
            }
            if (at>=0 && at<text.size() && text==session->projection.text()) {
                const int mapped=projection.toView(at);
                page=m_reader->pageForPosition(chapter,mapped);
                anchor=m_reader->buildLocator(chapter,mapped,text.mid(at,48),m_reader->progress(),-1);
            }
        }
        if (anchor.isValid()) {
            m_reader->updateCurrentFromGlobal(m_reader->chapterStart(chapter)+page,true,true,anchor);
            if (!exactOnly) session->feedback=uiTr("已同步到正文位置");
        } else {
            if (exactOnly) return false;
            m_reader->goToChapter(chapter,page);
            session->feedback=uiTr("本节缺少可用锚点，已按进度近似同步");
        }
        if (!exactOnly) emit interactionChanged();
    }
    if (d!=session) return false;
    session->readerChapter=m_reader->fixedLayout()?m_reader->currentPage():m_reader->currentChapter();
    session->readerPage=m_reader->chapterPage();
    session->readerOffset=m_reader->currentLocation().textOffset;
    session->remember();
    if (!exactOnly) emit synced();
    return true;
}

void PublicationView::locate(int target,int first,int last,bool explicitJump,bool select)
{
#ifdef MOREAD_WEBVIEW
    if (!d || target<0 || target>=d->paths.size()) return;
    const auto session=d;
    if (!active() || !inSpine() || chapter()!=target)
        session->navigate(target,false);
    if (d!=session) return;
    session->feedback.clear();
    if (first>=0 && last>first && last<=1500000 && !session->isFixed()) {
        session->focus={first,last};
        session->explicitFocus=explicitJump;
        session->selectFocus=select;
    }
    session->marksDirty=true;
    session->clearSelection=true;
    if (session->ready) session->layout();
    emit interactionChanged();
#else
    Q_UNUSED(target)
    Q_UNUSED(first)
    Q_UNUSED(last)
    Q_UNUSED(explicitJump)
    Q_UNUSED(select)
#endif
}

void PublicationView::followReader()
{
    if (!d || !supported()) return;
    const auto loc=m_reader->currentLocation();
    if (m_reader->fixedLayout()) {
        locate(m_reader->currentPage(),-1,-1,false);
        return;
    }
    int target=loc.resourceId.toInt();
    int first=int(qBound(0LL,loc.textOffset,1500000LL)), last=first+1;
    if (m_reader->hasSelection() && m_reader->m_selChapter>=0) {
        target=m_reader->m_selChapter;
        if (target<int(m_reader->m_docs.size()) && m_reader->m_docs[target]) {
            const auto &p=m_reader->m_docs[target]->projection;
            first=p.toSource(qMin(m_reader->m_selAnchor,m_reader->m_selPos));
            last=p.toSource(qMax(m_reader->m_selAnchor,m_reader->m_selPos));
        }
    }
    locate(target,first,last,true,m_reader->hasSelection());
}

bool PublicationView::useSelection()
{
    if (!active() || !inSpine() || fixed() || !linked() || !d->selection.valid() ||
        !supported() || m_reader->fixedLayout()) return false;
    const auto session=d;
    const auto range=session->selection;
    const int chapter=session->chapter;
    if (m_reader->m_incremental && m_reader->layoutChapter(chapter)) m_reader->updatePaginationIndex(true);
    if (d!=session || chapter>=int(m_reader->m_docs.size()) || !m_reader->m_docs[chapter]) return false;
    const auto &projection=m_reader->m_docs[chapter]->projection;
    if (range.last>projection.text().size() || projection.text()!=session->projection.text()) return false;
    const int from=projection.toView(range.first), to=projection.toView(range.last,true);
    if (to<=from || projection.toSource(from)!=range.first || projection.toSource(to)!=range.last) {
        session->feedback=uiTr("请完整选中公式或组合对象");
        emit interactionChanged();
        return false;
    }
    const int page=m_reader->pageForPosition(chapter,from);
    const auto anchor=m_reader->buildLocator(chapter,from,session->selected,m_reader->progress(),-1);
    m_reader->updateCurrentFromGlobal(m_reader->chapterStart(chapter)+page,true,true,anchor);
    if (d!=session || !m_reader->m_docs[chapter]) return false;
    m_reader->clearSelectionInternal();
    m_reader->m_selChapter=chapter;
    m_reader->m_selAnchor=from;
    m_reader->m_selPos=to;
    m_reader->m_selStartPage=page;
    m_reader->m_selActive=true;
    m_reader->updateSelectedTextForRange(-1);
    m_reader->finishSelection();
    return m_reader->hasSelection();
}

QString PublicationView::annotate(const QString &type,const QString &color,const QString &note)
{
    if (note.size()>16000 || (type==u"note" && note.trimmed().isEmpty()) || !useSelection()) return {};
    const auto id=m_reader->addAnnotationFromSelection(type,color,note.trimmed());
#ifdef MOREAD_WEBVIEW
    if (d && !id.isEmpty()) {
        d->selected.clear();
        d->selection={};
        d->feedback=uiTr("标注已保存到书库");
        d->clearSelection=true;
        d->marksDirty=true;
        d->layout();
        emit interactionChanged();
    }
#endif
    return id;
}

void PublicationView::find(const QString &query)
{
    if (!active() || !supported()) return;
    m_reader->searchFromChapter(query.left(512),chapter());
}

void PublicationView::showResult(int index)
{
    if (!d || !supported() || index<0 || index>=m_reader->m_hits.size()) return;
    m_reader->goToSearchResult(index);
    if (!d || index>=m_reader->m_hits.size()) return;
    const auto hit=m_reader->m_hits.at(index);
    if (hit.imageText || hit.pos<0 || m_reader->fixedLayout()) {
        locate(hit.chapter,-1,-1,false);
        return;
    }
    if (hit.chapter<0 || hit.chapter>=int(m_reader->m_docs.size()) || !m_reader->m_docs[hit.chapter]) return;
    const auto &p=m_reader->m_docs[hit.chapter]->projection;
    locate(hit.chapter,p.toSource(hit.pos),p.toSource(hit.pos+hit.length),true,true);
}

void PublicationView::showAnnotation(const QString &id)
{
    if (!d || !supported()) return;
    for (const auto &item:std::as_const(m_reader->m_annotations)) {
        if (item.id!=id) continue;
        const auto mark=item;
        m_reader->goToAnnotation(id);
        if (mark.page>=0 || mark.isInk()) locate(mark.chapter,-1,-1,false);
        else if (mark.locator.textOffset>=0 && mark.locator.textOffset<1500000 && mark.locator.sourceLength>0 &&
                 mark.locator.sourceLength<=1500000-mark.locator.textOffset)
            locate(mark.chapter,int(mark.locator.textOffset),int(mark.locator.textOffset)+mark.locator.sourceLength,true);
        else followReader();
        break;
    }
}

} // namespace mread
