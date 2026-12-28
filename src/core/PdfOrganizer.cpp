#include "core/UiText.h"
#include "PdfOrganizer.h"
#include "DocumentBroker.h"
#include "MuHelpers.h"
#include "PdfSandbox.h"
#include "PdfStudio.h"
#include "PdfWorkspace.h"
#include "ReadChannel.h"
#include <QColorSpace>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPageLayout>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfOutputIntent>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrl>
#include <cmath>

namespace mread {
namespace {
using namespace Qt::StringLiterals;
constexpr int maxPages = 50000;

void ensure(bool condition, const QString &error)
{
    if (!condition) throw error;
}

void interrupted(const std::stop_token &stop)
{
    if (stop.stop_requested()) throw uiTr("已取消，未保存副本");
}

QString pathOf(const QString &name)
{
    const QUrl url(name);
    return url.isLocalFile() ? url.toLocalFile() : name;
}

QString standardName(const QString &profile)
{
    return profile.startsWith(u"ua") ? u"PDF/UA-"_s + profile.right(1) : u"PDF/A-"_s + profile;
}

QString validateArchive(const QString &source, const std::stop_token &stop, const QString &profile=u"1b"_s)
{
    static const QStringList profiles={u"1b"_s,u"1a"_s,u"2b"_s,u"2a"_s,u"2u"_s,u"3b"_s,u"3a"_s,u"3u"_s,
                                      u"4"_s,u"4e"_s,u"4f"_s,u"ua1"_s,u"ua2"_s};
    ensure(profiles.contains(profile),uiTr("不支持所选验证标准"));
    const auto name=standardName(profile);
    ensure(PdfOrganizer::validationAvailable(), uiTr("缺少本地 veraPDF 验证组件"));
    PdfSandbox sandbox;
    QProcess process;
    QString error;
    // The validator receives a read-only stdin handle. No paths, Java options from the
    // environment or external configuration are passed to it.
    process.setStandardInputFile(source);
    if (!sandbox.start(process, &error, PdfSandbox::Validator, 100, profile)) throw error;
    QElapsedTimer timer;
    timer.start();
    QByteArray answer, log;
    while (process.state() != QProcess::NotRunning) {
        process.waitForFinished(80);
        answer += process.readAllStandardOutput();
        log += process.readAllStandardError();
        if (stop.stop_requested() || timer.elapsed() > 90000 || answer.size() > 256 || log.size() > (128 << 10)) {
            sandbox.terminate();
            process.waitForFinished(1000);
            interrupted(stop);
            throw uiTr("veraPDF 验证超时或报告超限");
        }
    }
    const auto result = QString::fromLatin1(answer.trimmed());
    const auto prefix=u"MOREAD/1 "_s+profile+u" "_s;
    static const QRegularExpression rejection(QStringLiteral(R"(^FAIL(?: ([0-9.]{1,20}(?:,[0-9.]{1,20}){0,5}))?$)"));
    const auto failure = rejection.match(result.mid(prefix.size()));
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        !result.startsWith(prefix) || (result != prefix+u"PASS"_s && !failure.hasMatch())) {
        throw uiTr("无法完成 veraPDF 验证 (%1)").arg(process.exitCode());
    }
    if (failure.hasMatch()) {
        const auto standard=profile.startsWith(u"ua") ? u"14289-"_s+profile.right(1) : u"19005-"_s+profile.left(1);
        throw uiTr("未通过 %1 验证 · ISO %2 %3").arg(name,standard,failure.captured(1)).trimmed();
    }
    return profile.startsWith(u"ua")
        ? uiTr("已通过 %1 机器检查，请人工复核阅读顺序与替代文字").arg(name)
        : uiTr("veraPDF · 已通过 %1 验证").arg(name);
}

QString nativeCopy(const PdfOrganizer::Request &args,const std::stop_token &stop,
                   const std::function<void(int)> &notify)
{
    ensure(PdfOrganizer::nativeAvailable(),uiTr("缺少原生文档导出组件"));
    const QFileInfo source(args.source);
    const auto target=pdfCopyName(args.source,args.target);
    ensure(source.isAbsolute() && source.isFile() && !source.isSymLink() &&
           source.size()>0 && source.size()<=(512LL<<20) && !target.isEmpty(),uiTr("输入不可用或输出覆盖了输入文件"));
    DocumentBroker::Request job;
    job.files.insert(u"source"_s,source.absoluteFilePath());
    job.operation=args.operation;
    job.target=target;
    job.expectedSize=source.size();
    job.expectedModified=source.lastModified().toMSecsSinceEpoch();
    if (job.operation==u"nativeArchive") {
        ensure(PdfOrganizer::validationAvailable(),uiTr("缺少本地 veraPDF 验证组件"));
        const QStringList profiles{u"1a"_s,u"1b"_s,u"2a"_s,u"2b"_s,u"2u"_s,u"3a"_s,u"3b"_s,u"3u"_s,
                                   u"4"_s,u"4e"_s,u"4f"_s,u"ua1"_s,u"ua2"_s};
        ensure(profiles.contains(args.profile),uiTr("不支持所选验证标准"));
        const auto icc=QDir(qEnvironmentVariable("SystemRoot")).filePath(
            u"System32/spool/drivers/color/sRGB Color Space Profile.icm"_s);
        if (!args.profile.startsWith(u"ua") && QFileInfo(icc).isFile() && QFileInfo(icc).size()<=(1<<20))
            job.files.insert(u"icc"_s,icc);
        job.options.insert(u"profile"_s,args.profile);
        job.options.insert(u"embedBaseFonts"_s,args.embedBaseFonts);
    } else {
        ensure(!args.redactions.isEmpty() && args.redactions.size()<=1000,uiTr("请先用框选工具添加要涂黑的区域"));
        QVariantList boxes;
        for (const auto &entry:args.redactions) {
            const auto data=entry.toMap();
            const int page=data.value(u"page"_s,-1).toInt();
            const auto box=data.value(u"rect"_s).toRectF();
            ensure(page>=0 && !box.isEmpty() && QRectF(0,0,1,1).contains(box) &&
                   std::isfinite(box.x()+box.y()+box.width()+box.height()),uiTr("涂黑区域无效"));
            boxes.append(QVariant(QVariantList{page,box.x(),box.y(),box.width(),box.height()}));
        }
        job.options.insert(u"regions"_s,boxes);
        job.options.insert(u"imagePixels"_s,args.imagePixels);
    }
    DocumentBroker broker;
    broker.run(job,stop,[notify](int n,int total){ if (notify && total>0) notify(n*90/total); });
    return target;
}

#ifdef MOREAD_HAS_MUPDF
struct Document {
    fz_context *ctx;
    pdf_document *doc = nullptr;
    explicit Document(fz_context *context) : ctx(context) {}
    ~Document() { if (doc) pdf_drop_document(ctx, doc); }

    void add(const QString &source, const QList<int> &pages, int rotation, const std::stop_token &stop,
             const std::function<void()> &step)
    {
        auto path = source.toUtf8();
        auto *input = MU(pdf_open_document(ctx, path.constData()));
        const auto close = qScopeGuard([&] { pdf_drop_document(ctx, input); });
        auto *map = MU(pdf_new_graft_map(ctx, doc));
        const auto drop = qScopeGuard([&] { pdf_drop_graft_map(ctx, map); });
        for (const int page : pages) {
            interrupted(stop);
            MU(pdf_graft_mapped_page(ctx, map, -1, input, page));
            if (rotation) {
                const auto index = MU(pdf_count_pages(ctx, doc)) - 1;
                auto *obj = MU(pdf_lookup_page_obj(ctx, doc, index));
                auto *old = MU(pdf_dict_get_inheritable(ctx, obj, PDF_NAME(Rotate)));
                const int angle = MU(pdf_to_int(ctx, old)) % 360;
                MU(pdf_dict_put_int(ctx, obj, PDF_NAME(Rotate), (angle+rotation+360)%360));
            }
            step();
        }
    }
    void write(const QString &name)
    {
        auto options = pdf_default_write_options;
        options.do_garbage = 2;
        options.do_compress = options.do_compress_images = options.do_compress_fonts = 1;
        options.compression_effort = 85;
        const auto path = name.toUtf8();
        MU(pdf_save_document(ctx, doc, path.constData(), &options));
    }
};

void rasterize(const PdfOrganizer::Request &args, const QString &path, int count,
               const std::stop_token &stop, const std::function<void()> &step)
{
    const bool archive = args.operation == u"archive";
    QMultiMap<int,QRectF> regions;
    if (!archive) {
        ensure(!args.redactions.isEmpty() && args.redactions.size() <= 1000, uiTr("请先用框选工具添加要涂黑的区域"));
        for (const auto &entry : args.redactions) {
            const auto dict = entry.toMap();
            const auto page = dict.value(QStringLiteral("page"), -1).toInt();
            const auto box = dict.value(QStringLiteral("rect")).toRectF();
            ensure(page >= 0 && page < count && !box.isEmpty() && QRectF(0,0,1,1).contains(box) &&
                   std::isfinite(box.x()+box.y()+box.width()+box.height()), uiTr("涂黑区域无效"));
            regions.insert(page, box);
        }
    }
    PdfWorkspace original;
    QString error;
    if (!original.open(args.source, {}, {}, &error)) throw error;
    QPdfDocument sizes;
    ensure(sizes.load(args.source) == QPdfDocument::Error::None, uiTr("无法打开 PDF 页面"));
    QPdfWriter output(path);
    if (archive) {
        output.setPdfVersion(QPagedPaintDevice::PdfVersion_A1b);
        QPdfOutputIntent intent;
        intent.setOutputConditionIdentifier(QStringLiteral("sRGB IEC61966-2.1"));
        // PDF/A-1 requires an ICC v2 output profile. Qt's built-in sRGB is v4.
        QFile icc(QDir(qEnvironmentVariable("SystemRoot")).filePath(
            QStringLiteral("System32/spool/drivers/color/sRGB Color Space Profile.icm")));
        ensure(icc.open(QIODevice::ReadOnly) && icc.size() < (1 << 20), uiTr("缺少系统 sRGB 颜色配置"));
        const auto data = icc.readAll();
        const auto profile = QColorSpace::fromIccProfile(data);
        ensure(profile.isValid() && data.size() > 127 && data.at(8) == 2 && data.mid(16,4) == "RGB ",
               uiTr("需要 ICC v2 的 sRGB 配置"));
        intent.setOutputProfile(profile);
        intent.setOutputCondition(QStringLiteral("sRGB IEC61966-2.1"));
        output.setDocumentXmpMetadata(QByteArrayLiteral(
            "<?xpacket begin=\"\xef\xbb\xbf\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
            "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
            "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
            "<rdf:Description rdf:about=\"\" xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\" "
            "pdfaid:part=\"1\" pdfaid:conformance=\"B\"/>"
            "<rdf:Description rdf:about=\"\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" "
            "xmp:CreatorTool=\"MoRead\"/>"
            "</rdf:RDF></x:xmpmeta>\n<?xpacket end=\"w\"?>"));
        output.setOutputIntent(intent);
    }
    output.setColorModel(QPdfWriter::ColorModel::RGB);
    output.setCreator(QStringLiteral("MoRead"));
    output.setTitle(archive ? QStringLiteral("Archive") : QStringLiteral("Redacted"));
    output.setResolution(qBound(96,args.dpi,300));
    QPainter painter;
    for (int page = 0; page < count; ++page) {
        interrupted(stop);
        const auto points = sizes.pagePointSize(page);
        ensure(points.width() >= 1 && points.height() >= 1 && points.width() < 14400 && points.height() < 14400,
               uiTr("页面尺寸超限，未保存"));
        QPageLayout layout(QPageSize(points, QPageSize::Point, QString(), QPageSize::ExactMatch),
                           QPageLayout::Portrait, {}, QPageLayout::Point);
        layout.setMode(QPageLayout::FullPageMode);
        ensure(output.setPageLayout(layout) && (page ? output.newPage() : painter.begin(&output)),
               uiTr("无法创建归档或涂黑页面"));
        QSize dimensions(output.width(), output.height());
        if (qint64(dimensions.width()) * dimensions.height() > 32000000)
            dimensions.scale(5500, 5500, Qt::KeepAspectRatio);
        auto pixels = original.render(page, dimensions, 0, QRect(QPoint(), dimensions)).convertToFormat(QImage::Format_RGB32);
        ensure(!pixels.isNull() && pixels.size() == dimensions, uiTr("页面绘制失败，未导出"));
        // Destroy the underlying samples BEFORE encoding. Nothing from the
        // source object graph, metadata, links or revisions enters the copy.
        if (regions.contains(page)) {
            QPainter mask(&pixels);
            mask.setCompositionMode(QPainter::CompositionMode_Source);
            for (const auto &r : regions.values(page)) {
                const auto rect = QTransform::fromScale(dimensions.width(), dimensions.height()).mapRect(r)
                    .toAlignedRect().adjusted(-2,-2,2,2).intersected(pixels.rect());
                ensure(!rect.isEmpty(), uiTr("无法定位涂黑区域"));
                mask.fillRect(rect, Qt::black);
            }
            ensure(mask.end(), uiTr("无法写入涂黑区域"));
        }
        painter.setRenderHint(QPainter::LosslessImageRendering, true);
        painter.drawImage(QRect(0,0,output.width(),output.height()), pixels);
        step();
    }
    ensure(painter.end(), uiTr("生成 PDF 失败"));
}
#endif

void checkOutput(const QString &staged, int pages, const PdfOrganizer::Request &args, const std::stop_token &stop)
{
    QPdfDocument doc;
    ensure(doc.load(staged) == QPdfDocument::Error::None && doc.pageCount() == pages,
           uiTr("生成的 PDF 无法读取或页数异常"));
    if (args.operation != u"redact") return;
    for (int p = 0; p < pages; ++p) {
        interrupted(stop);
        ensure(doc.getAllText(p).text().isEmpty(), uiTr("涂黑副本仍含文字层，未保存"));
    }
    for (const auto &entry : args.redactions) {
        const auto data = entry.toMap();
        const auto page = data.value(QStringLiteral("page")).toInt();
        const auto box = data.value(QStringLiteral("rect")).toRectF();
        const auto size = doc.pagePointSize(page).scaled(1800,1800,Qt::KeepAspectRatio).toSize();
        const auto img = doc.render(page, size);
        const auto rect = QTransform::fromScale(size.width(), size.height()).mapRect(box).toRect().intersected(img.rect());
        ensure(!img.isNull() && !rect.isEmpty(), uiTr("无法复核涂黑区域，请适当扩大框选"));
        const auto interior = rect.adjusted(rect.width()/5, rect.height()/5, -rect.width()/5, -rect.height()/5);
        for (int y = interior.top(); y <= interior.bottom(); y += qMax(1,interior.height()/12))
            for (int x = interior.left(); x <= interior.right(); x += qMax(1,interior.width()/12))
                ensure(qGray(img.pixel(x,y)) < 16, uiTr("涂黑区域复核失败，未保存"));
    }
}
} // namespace

QList<int> PdfOrganizer::pageOrder(const QString &value, int count)
{
    if (count < 1 || count > maxPages || value.size() > 200000) return {};
    auto text = value.trimmed();
    if (text.isEmpty()) text = QStringLiteral("1-%1").arg(count);
    text.replace(QChar(0xff0c), QLatin1Char(',')).replace(QChar(0x2013), QLatin1Char('-'));
    static const QRegularExpression pattern(QStringLiteral(R"(^\s*(\d{1,6})(?:\s*-\s*(\d{1,6}))?\s*$)"));
    QList<int> list;
    for (const auto &part : text.split(QLatin1Char(','))) {
        const auto m = pattern.match(part);
        if (!m.hasMatch()) return {};
        const auto first = m.captured(1).toInt(), last = m.hasCaptured(2) ? m.captured(2).toInt() : first;
        if (first < 1 || first > count || last < 1 || last > count || list.size()+qAbs(last-first)+1 > maxPages) return {};
        for (int i = first; ; i += first <= last ? 1 : -1) {
            list.append(i-1);
            if (i == last) break;
        }
    }
    return list;
}

bool PdfOrganizer::validationAvailable()
{
#ifdef MOREAD_HAS_PDF_STUDIO
    const auto dir = QCoreApplication::applicationDirPath() + QStringLiteral("/validation/");
    return QFileInfo::exists(dir + QStringLiteral("verapdf.jar")) && QFileInfo::exists(dir + QStringLiteral("jre/bin/java.exe"))
        && QFileInfo::exists(dir + QStringLiteral("MoReadValidate.class"));
#else
    return false;
#endif
}

bool PdfOrganizer::nativeAvailable()
{
    const auto dir=QCoreApplication::applicationDirPath()+QStringLiteral("/document/runtime/");
    return DocumentBroker::available() && QFileInfo(dir+QStringLiteral("native_pdf.py")).isFile() &&
           QFileInfo(dir+QStringLiteral("lib/pymupdf/_mupdf.pyd")).isFile();
}

int PdfOrganizer::prepareParts(const Request &args,const QStringList &sources,const QDir &stage,
                               const std::stop_token &stop,const std::function<void(int)> &notify)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(args) Q_UNUSED(sources) Q_UNUSED(stage) Q_UNUSED(stop) Q_UNUSED(notify)
    throw uiTr("缺少原生 PDF 组件");
#else
    const auto op=args.operation;
    const bool split=op==u"split", archive=op==u"archive";
    QList<QList<int>> orders;
    int count=0;
    for (const auto &source:sources) {
        interrupted(stop);
        PdfWorkspace doc;
        QString error;
        if (!doc.open(source, {}, {}, &error)) throw error;
        auto meta = doc.properties();
        const auto n = meta.value(QStringLiteral("pageCount")).toInt();
        ensure(n > 0 && n <= maxPages && !meta.value(QStringLiteral("encrypted")).toBool()
               && !meta.value(QStringLiteral("xfa")).toBool() && meta.value(QStringLiteral("canEdit")).toBool()
               && meta.value(QStringLiteral("canCopy")).toBool(), uiTr("不处理加密、限制编辑或动态 XFA 文档"));
        while (!doc.scan(60)) interrupted(stop);
        meta = doc.properties();
        ensure(!meta.value(QStringLiteral("signed")).toBool() && !meta.value(QStringLiteral("unreadable")).toInt()
               && doc.sourceUnchanged(), uiTr("文件已签署、读取不完整或已在外部更改"));
        auto order = pageOrder(sources.size() == 1 && (split || op == u"pages") ? args.pages : QString(), n);
        count += int(order.size());
        ensure(!order.isEmpty() && count <= maxPages, uiTr("页码格式有误、超出范围或结果超过五万页"));
        orders.append(order);
    }
    const int group = split ? qBound(1, args.group, maxPages) : count;
    ensure((count+group-1)/group <= 2000, uiTr("一次最多拆分为 2000 份，请增大每份页数"));
    auto *ctx = fz_new_context(nullptr, nullptr, 64u << 20);
    ensure(ctx, uiTr("创建文档环境失败"));
    const auto drop = qScopeGuard([&] { fz_drop_context(ctx); });
    QString staged;
    qint64 produced=0;
    int completed = 0, last = -1;
    const auto step = [&] {
        const int progress = (++completed * 90) / count;
        if (notify && progress != last) notify(progress);
        last = progress;
    };
    for (int offset = 0; offset < count; offset += group) {
        interrupted(stop);
        staged = stage.filePath(QStringLiteral("part-%1.pdf").arg(offset/group+1, 4, 10, QLatin1Char('0')));
        if (archive) {
            const auto raw = stage.filePath(QStringLiteral("rendered.pdf"));
            rasterize(args, raw, count, stop, step);
            interrupted(stop);
            // Keep a single, standards-defined XMP description. The writer's
            // optional /Info dictionary would duplicate it with other values.
            Document normalized(ctx);
            const auto input = raw.toUtf8(), outputPath = staged.toUtf8();
            normalized.doc = MU(pdf_open_document(ctx, input.constData()));
            auto *trailer = MU(pdf_trailer(ctx, normalized.doc));
            MU(pdf_dict_del(ctx, trailer, PDF_NAME(Info)));
            auto options = pdf_default_write_options;
            options.do_garbage = 1;
            MU(pdf_save_document(ctx, normalized.doc, outputPath.constData(), &options));
        } else if (op == u"redact") rasterize(args, staged, count, stop, step);
        else if (op == u"optimize") {
            Document document(ctx);
            const auto source = args.source.toUtf8();
            document.doc = MU(pdf_open_document(ctx, source.constData()));
            document.write(staged);
        } else {
            Document document(ctx);
            document.doc = MU(pdf_create_document(ctx));
            for (int i = 0; i < sources.size(); ++i) {
                const auto order = split ? orders.at(i).mid(offset, group) : orders.at(i);
                document.add(sources.at(i), order, op == u"pages" ? args.turn : 0, stop, step);
            }
            document.write(staged);
        }
        checkOutput(staged, qMin(count-offset,group), args, stop);
        ensure(QFileInfo(staged).size()>0 && (produced+=QFileInfo(staged).size())<=(4LL<<30),
               uiTr("副本超限、数据无效或磁盘空间不足，未保存"));
    }
    return (count+group-1)/group;
#endif
}

QString PdfOrganizer::produce(const Request &args, const std::stop_token &stop, const std::function<void(int)> &notify)
{
#ifndef MOREAD_HAS_MUPDF
    Q_UNUSED(args) Q_UNUSED(stop) Q_UNUSED(notify)
    throw uiTr("缺少原生 PDF 组件");
#else
    interrupted(stop);
    const auto op = args.operation;
    if (op == u"validate") return validateArchive(args.source, stop, args.profile);
    if (op == u"nativeRedact" || op == u"nativeArchive") return nativeCopy(args,stop,notify);
    const bool split = op == u"split", merge = op == u"merge", archive = op == u"archive";
    ensure(split || merge || archive || op == u"pages" || op == u"optimize" || op == u"redact",
           uiTr("未知 PDF 操作"));
    ensure(args.turn == 0 || args.turn == 90 || args.turn == 180 || args.turn == 270, uiTr("旋转角度无效"));
    QStringList sources{args.source};
    if (merge) {
        ensure(!args.files.isEmpty() && args.files.size() <= 100, uiTr("请选择 1 至 100 份待合并的 PDF"));
        for (const auto &file : args.files) sources.append(pathOf(file));
    }
    const auto target = split ? pathOf(args.target) : pdfCopyName(args.source, args.target);
    ensure(!target.isEmpty() && QDir::isAbsolutePath(target) &&
           (!split || (QFileInfo(target).isDir() && !QFileInfo(target).isSymLink())),
           uiTr("请选择独立的目标文件或拆分目录"));
    QList<QFileInfo> snapshots;
    qint64 totalBytes=0;
    for (const auto &source : sources) {
        interrupted(stop);
        const QFileInfo info(source);
        (void)info.lastModified();
        ensure(info.isAbsolute() && info.isFile() && !info.isSymLink() && info.size()>0 &&
               info.size()<=(2LL<<30) && (totalBytes+=info.size())<=(4LL<<30) && (split || !pdfCopyName(source, target).isEmpty()),
               uiTr("输入不可用或输出覆盖了输入文件"));
        snapshots.append(info);
    }
    auto unchanged = [&] {
        for (const auto &old : snapshots) {
            const QFileInfo file(old.filePath());
            ensure(file.isFile() && old.size() == file.size() && old.lastModified() == file.lastModified(),
                   uiTr("源文件发生变化，未保存"));
        }
    };
    const QDir output = split ? QDir(target) : QFileInfo(target).dir();
    QTemporaryDir stage(output.filePath(QStringLiteral(".moread-XXXXXX")));
    ensure(stage.isValid(), uiTr("无法在目标目录创建暂存文件"));
#ifdef MOREAD_READER_SANDBOX
    {
        QVariantList regions;
        if (op==u"redact") {
            ensure(!args.redactions.isEmpty() && args.redactions.size()<=1000,uiTr("请先用框选工具添加要涂黑的区域"));
            for (const auto &entry:args.redactions) {
                const auto record=entry.toMap();
                const auto r=record.value(u"rect"_s).toRectF();
                regions.append(QVariant(QVariantList{record.value(u"page"_s,-1).toInt(),r.x(),r.y(),r.width(),r.height()}));
            }
        }
        ReadChannel channel;
        int next=1;
        const auto grant=[&](const QString &kind,const QString &name)->QString {
            if (kind!=u"merge" || !merge || next>=sources.size() || name!=QString::number(next)) return {};
            return sources.at(next++);
        };
        const QVariantMap request{{u"cmd"_s,u"organize"_s},{u"operation"_s,op},{u"files"_s,sources.size()},
            {u"pages"_s,args.pages},{u"group"_s,args.group},{u"dpi"_s,args.dpi},{u"turn"_s,args.turn},{u"regions"_s,regions}};
        const auto result=channel.start(args.source,request,grant,stop,notify);
        const auto error=result.value(u"error"_s).toString();
        if (!error.isEmpty()) throw error.left(1024);
        const int parts=result.value(u"parts"_s).toInt();
        ensure(parts>0 && parts<=(split?2000:1) && next==sources.size(),uiTr("未收到完整的 PDF 副本"));
        qint64 remaining=4LL<<30;
        for (int i=1;i<=parts;++i)
            channel.receivePdf(i,stage.filePath(u"part-%1.pdf"_s.arg(i,4,10,QLatin1Char('0'))),remaining,stop);
    }
#else
    prepareParts(args,sources,QDir(stage.path()),stop,notify);
#endif
    const auto staged=stage.filePath(u"part-0001.pdf"_s);
    if (notify) notify(95);
    if (archive) validateArchive(staged, stop);
    interrupted(stop);
    unchanged();
    if (split) {
        auto name = QFileInfo(args.source).completeBaseName().left(80) + QStringLiteral("-split");
        for (int i = 1; output.exists(name); ++i)
            name = QFileInfo(args.source).completeBaseName().left(80) + QStringLiteral("-split-%1").arg(i);
        const auto folder = output.absoluteFilePath(name);
        ensure(QDir().rename(stage.path(),folder), uiTr("无法保存拆分目录"));
        stage.setAutoRemove(false);
        return folder;
    }
    QFile file(staged);
    QSaveFile dest(target);
    dest.setDirectWriteFallback(false);
    ensure(file.open(QIODevice::ReadOnly) && dest.open(QIODevice::WriteOnly), uiTr("无法写入目标目录"));
    while (!file.atEnd()) {
        interrupted(stop);
        const auto block = file.read(1 << 20);
        ensure(!block.isEmpty() && dest.write(block) == block.size(), uiTr("写入失败，请检查磁盘空间"));
    }
    unchanged();
    interrupted(stop);
    ensure(dest.commit(), uiTr("未能提交 PDF 副本"));
    return target;
#endif
}

PdfOrganizer::PdfOrganizer(QObject *parent) : QObject(parent) {}
PdfOrganizer::~PdfOrganizer()
{
    if (m_thread) {
        m_stop.request_stop();
        m_thread->wait();
        delete m_thread;
    }
}

void PdfOrganizer::reset()
{
    if (busy()) return;
    m_message.clear();
    m_progress = 0;
    emit changed();
}

void PdfOrganizer::cancel()
{
    if (busy()) m_stop.request_stop();
}

void PdfOrganizer::start(const Request &args)
{
    if (busy()) return;
    reset();
    m_stop = std::stop_source{};
    struct Result { QString value, error; };
    const auto result = std::make_shared<Result>();
    m_thread = QThread::create([this, args, token = m_stop.get_token(), result] {
        try {
            result->value = produce(args, token, [this](int n) {
                QMetaObject::invokeMethod(this, [this,n] { m_progress = n; emit changed(); });
            });
        } catch (const QString &why) { result->error = why; }
        catch (...) { result->error = uiTr("PDF 处理失败，未保存副本"); }
    });
    connect(m_thread,&QThread::finished,this,[this, result, args] {
        m_thread->deleteLater();
        m_thread = nullptr;
        if (!result->error.isEmpty()) m_message = result->error;
        else {
            m_progress = 100;
            if (args.operation == u"validate") m_message = result->value;
            else {
                QString prefix = args.operation == u"archive" ? uiTr("PDF/A-1b 验证通过 · ") : uiTr("已保存 · ");
                if (args.operation == u"nativeArchive") {
                    prefix = (args.profile.startsWith(u"ua")
                        ? uiTr("%1 机器检查通过，仍需人工复核 · ") : uiTr("%1 验证通过 · ")).arg(standardName(args.profile));
                }
                if (args.operation == u"optimize")
                    prefix = uiTr("优化前 %1 MiB · 优化后 %2 MiB · ")
                        .arg(QFileInfo(args.source).size()/1048576.,0,'f',2)
                        .arg(QFileInfo(result->value).size()/1048576.,0,'f',2);
                m_message = prefix + QDir::toNativeSeparators(result->value);
                emit created(result->value);
            }
        }
        emit changed();
    });
    m_thread->start(QThread::LowPriority);
    emit changed();
}
} // namespace mread
