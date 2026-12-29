#include "DocumentInspector.h"
#include "DocumentBroker.h"
#include "ReadChannel.h"
#include "PdfDifference.h"
#include "ResearchDesk.h"
#include "InferenceQueue.h"
#include "OcrEngine.h"
#include "PdfWorkspace.h"
#include "ReaderEngine.h"
#include "UiText.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPainter>
#include <QPdfDocument>
#include <QSaveFile>
#include <QSet>
#include <QTimeZone>
#include <QUrl>
#include <algorithm>
#include <array>
#include <cmath>

namespace mread {
namespace {
using namespace Qt::StringLiterals;

QString localPath(const QString &text)
{
    const QUrl url(text, QUrl::StrictMode);
    if (url.isLocalFile() && (!url.isValid() || url.hasQuery() || url.hasFragment() || !url.host().isEmpty()))
        return {};
    const auto path = QDir::fromNativeSeparators(url.isLocalFile() ? url.toLocalFile() : text);
    if (path.isEmpty() || !QDir::isAbsolutePath(path) || path.startsWith(u"//") || path.startsWith(u':') ||
        path.contains(QChar::Null) || path.mid(2).contains(u':')) return {};
    return QDir::cleanPath(path);
}

QRectF boxOf(const QVariantMap &row)
{
    const auto v = row.value(u"box"_s).toList();
    if (v.size() != 4) return {};
    const QRectF box(v.at(0).toDouble(), v.at(1).toDouble(), v.at(2).toDouble(), v.at(3).toDouble());
    if (!box.isValid() || !QRectF(-100, -100, 300, 300).contains(box)) return {};
    return box;
}

QString encodeImage(const QImage &image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG", 50)) return {};
    return u"data:image/png;base64,"_s + QString::fromLatin1(bytes.toBase64());
}

// The worker supplies packed pixels only, never an image path or a compressed
// image for an application-side decoder. Validate the allocation independently.
QImage readPixels(QVariantMap &page)
{
    const int w = page.value(u"width"_s).toInt(), h = page.value(u"height"_s).toInt();
    if (w < 1 || h < 1 || w > 1666 || h > 1666) throw uiTr("页面尺寸无效");
    const auto bytes = QByteArray::fromBase64(page.take(u"rgb"_s).toString().toLatin1(),
                                             QByteArray::AbortOnBase64DecodingErrors);
    if (bytes.size() != w * h * 3) throw uiTr("文档组件响应不完整");
    auto image = QImage(reinterpret_cast<const uchar *>(bytes.constData()), w, h, w * 3,
                        QImage::Format_RGB888).convertToFormat(QImage::Format_RGB32);
    if (image.isNull()) throw uiTr("页面尺寸无效");
    return image;
}

QString renderOverlay(QImage image, const QVariantList &rows)
{
    QPainter p(&image);
    p.fillRect(image.rect(), QColor(255, 255, 255, 191));
    p.setRenderHint(QPainter::TextAntialiasing);
    const auto transform = QTransform::fromScale(image.width(), image.height());
    // Paint suspicious text last so a cover or an ordinary line cannot hide
    // it again. Prompt contents require the separate explicit reveal action.
    for (bool flagged : {false, true}) {
        for (const auto &item : rows) {
            const auto row = item.toMap();
            if (row.value(u"kind"_s).toString() != u"text") continue;
            const bool suspect = row.value(u"suspect"_s).toBool() || row.value(u"sensitive"_s).toBool();
            const auto reasons = row.value(u"reasons"_s).toStringList();
            const bool hidden = !reasons.isEmpty() && reasons != QStringList{u"scanText"_s};
            if (flagged != (hidden || suspect)) continue;
            auto rect = transform.mapRect(boxOf(row)).intersected(image.rect());
            if (rect.isEmpty()) continue;
            const auto text = suspect ? uiTr("已隔离") : row.value(u"text"_s).toString().left(600);
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(qBound(flagged ? 30 : 13, qRound(rect.height() * .85), 86));
            font.setBold(flagged);
            p.setFont(font);
            const QFontMetricsF metrics(font);
            const auto center = rect.center();
            const qreal width = qMin(qreal(image.width()), qMax(rect.width(), metrics.horizontalAdvance(text)+4));
            rect.setSize(QSizeF(width, qMax(metrics.height(), rect.height())));
            rect.moveTop(qBound(0., center.y() - rect.height() / 2, qMax(0., image.height() - rect.height())));
            rect.moveLeft(qBound(0., rect.left(), image.width()-width));
            p.fillRect(rect, suspect ? QColor(129, 37, 30) : (flagged ? QColor(255, 228, 133) : Qt::white));
            p.setPen(suspect ? Qt::white : Qt::black);
            p.drawText(rect, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, text);
        }
    }
    p.end();
    return encodeImage(image);
}

QString comparable(const QString &value)
{
    QString clean;
    for (const auto c : value.normalized(QString::NormalizationForm_KC).toCaseFolded())
        if (c.isLetterOrNumber()) clean.append(c);
    return clean;
}

QString corroborationText(const QString &value)
{
    // A punctuation change can reverse a sign or move a decimal point.
    // Fuzzy comparison is useful to reviewers, never as an export decision.
    QString clean;
    for (const auto c : value.normalized(QString::NormalizationForm_C))
        if (!c.isSpace()) clean.append(c);
    return clean;
}

bool similar(const QString &source, const QString &visible)
{
    if (visible.isEmpty()) return false;
    if (visible.contains(source)) return true;
    if (source.size() < 5 || source.size() > 240 || visible.size() > 400) return false;
    // Approximate substring edit distance tolerates occasional OCR errors,
    // but single characters and short words require an exact local match.
    QList<int> previous(visible.size()+1, 0), current(previous);
    int n = 0;
    for (QChar c : source) {
        current[0] = ++n;
        for (int j = 1; j <= visible.size(); ++j)
            current[j] = qMin(qMin(previous[j]+1, current[j-1]+1), previous[j-1] + (c != visible[j-1]));
        previous.swap(current);
    }
    return *std::min_element(previous.cbegin(), previous.cend()) * 5 <= source.size();
}

// Build the export from explicitly typed numbers. No strings originating in
// the document, such as ink names or profile descriptions, belong here.
QVariantMap inkRecord(const QVariantMap &input,int page,int limit)
{
    const auto reject=[] { throw uiTr("文档组件协议错误"); };
    const auto read=[&](const QVariantMap &map,const QString &key,double bound) {
        bool ok=false;
        const auto n=map.value(key).toDouble(&ok);
        if (!ok || !std::isfinite(n) || n<0 || n>bound) reject();
        return n;
    };
    const auto measured=input.value(u"measured"_s);
    if (measured.typeId()!=QMetaType::Bool || input.value(u"page"_s,-1).toInt()!=page ||
        input.value(u"limit"_s).toInt()!=limit) reject();
    QVariantMap row{{u"page"_s,page},{u"measured"_s,measured}};
    if (!measured.toBool()) return row;
    const auto channels=input.value(u"plates"_s).toList();
    if (channels.size()<4 || channels.size()>20) reject();
    const int width=input.value(u"width"_s).toInt(),height=input.value(u"height"_s).toInt();
    if (width<1 || width>642 || height<1 || height>642) reject();
    row.insert(u"width"_s,width);
    row.insert(u"height"_s,height);
    row.insert(u"peakInk"_s,read(input,u"peakInk"_s,400));
    row.insert(u"overLimit"_s,read(input,u"overLimit"_s,100));
    row.insert(u"overPixels"_s,int(read(input,u"overPixels"_s,width*height)));
    QVariantMap readings;
    for (int i=0;i<channels.size();++i) {
        const auto channel=channels.at(i).toMap();
        QVariantMap values;
        for (const auto &name:{u"averageInk"_s,u"peakCoverage"_s,u"inkArea"_s})
            values.insert(name,read(channel,name,100));
        readings.insert(i<4 ? u"CMYK"_s.mid(i,1) : u"S%1"_s.arg(i-4),values);
    }
    row.insert(u"plates"_s,readings);
    return row;
}
} // namespace

struct DocumentInspector::Context : QObject {
    DocumentBroker broker;
    std::unique_ptr<ReadChannel> comic;
    std::unique_ptr<PdfDifference> differences;
    std::unique_ptr<OcrEngine> vision;
    void close() { vision.reset(); differences.reset(); comic.reset(); broker.close(); }
};

struct DocumentInspector::Result {
    QVariantMap report, page;
    int detailPage = -1, detailIndex = -1, detailPart = -1;
    QVariantMap ink;
    bool profileChanged=false;
    QVariantList units;
    QImage pixels;
    QString image, revealed, error, target;
};

DocumentInspector::DocumentInspector(ReaderEngine *reader)
    : QObject(reader), m_reader(reader),m_research(new ResearchDesk(this))
{
}

DocumentInspector::~DocumentInspector()
{
    m_sessionStop.request_stop();
    m_stop.request_stop();
    m_thread.quit();
    m_thread.wait();
    if (m_inference) InferenceQueue::shared().release(this);
}

bool DocumentInspector::available() const
{
    if (!DocumentBroker::available()) return false;
    const auto dir = QCoreApplication::applicationDirPath() + u"/document/runtime/"_s;
    for (const auto &name : {u"inspector.py"_s, u"inspect_pdf.py"_s, u"inspect_flow.py"_s,
                             u"print_review.py"_s, u"pdf_inventory.py"_s, u"reading_copy.py"_s, u"structure.py"_s,
                             u"lib/pymupdf/_mupdf.pyd"_s, u"lib/lxml/__init__.py"_s})
        if (!QFileInfo(dir + name).isFile()) return false;
    return true;
}

bool DocumentInspector::ocrAvailable() const { return OcrEngine::available(); }
QString DocumentInspector::fileName() const { return QFileInfo(m_source).fileName(); }

bool DocumentInspector::fail(const QString &reason)
{
    m_message = reason;
    emit changed();
    return false;
}

void DocumentInspector::clearPage()
{
    m_page.clear();
    m_image.clear();
    m_revealed.clear();
    m_pixels = {};
    m_comparison.clear();
    emit pageChanged();
}

void DocumentInspector::reset()
{
    m_research->reset();
    clearSource();
}

void DocumentInspector::clearSource()
{
    closeDifferences();
    ++m_serial;
    m_sessionStop.request_stop();
    m_sessionStop = std::stop_source{};
    m_stop.request_stop();
    if (m_context) {
        QMetaObject::invokeMethod(m_context, [context=m_context] { context->close(); }, Qt::QueuedConnection);
    }
    if (m_inference) {
        InferenceQueue::shared().release(this);
        m_inference = false;
    }
    m_busy = m_attached = false;
    m_progress = 0;
    m_report.clear();
    m_measuring=m_stopInks=false;
    m_inkPages.clear();
    m_inkSummary.clear();
    emit inkChanged();
    m_visual.clear();
    m_visualQueue.clear();
    m_visualSummary.clear();
    m_confirmedOnly=false;
    m_source.clear();
    m_certificate.clear();
    m_message.clear();
    clearPage();
    emit visualChanged();
    emit reportChanged();
    emit changed();
}

void DocumentInspector::cancel()
{
    if (!busy()) return;
    if (m_measuring) {
        // Let this bounded page finish, keeping the same worker alive so
        // that the next click can resume with the first unread page.
        m_stopInks=true;
        m_message=uiTr("将在本页测量完毕后停止");
        emit changed();
        return;
    }
    if (m_inference) {
        ++m_serial;
        m_stop.request_stop();
        finishVisual(uiTr("已停止 OCR 对照，保留已完成的页面"));
        return;
    }
    if (m_comparing) { closeDifferences(); fail(uiTr("已取消比较")); return; }
    m_research->leaveSource();
    clearSource();
    fail(uiTr("已取消检查"));
}

bool DocumentInspector::unchanged() const
{
    const QFileInfo source(m_source);
    return source.isFile() && !source.isSymLink() && source.size() == m_size &&
           source.lastModified().toMSecsSinceEpoch() == m_modified;
}

bool DocumentInspector::inspectCurrent()
{
    if (busy() || !m_reader->hasBook() || !m_reader->m_library) return false;
    auto *native = m_reader->m_nativePdf;
    if (native && (!native->sourceUnchanged() || native->hasEdits()))
        return fail(uiTr("请先保存表单并确认原件没有变化"));
    const auto path = m_reader->m_library->getBook(m_reader->bookId()).value(u"filePath"_s).toString();
    const auto password = m_reader->m_pdf ? m_reader->m_pdf->password() : QString{};
    return start(path, password, {}, true);
}

bool DocumentInspector::inspectFile(const QString &source)
{
    return start(source, {}, {}, false);
}

bool DocumentInspector::unlock(const QString &password, const QString &certificate)
{
    if (busy() || m_source.isEmpty() || password.size() > 1024 || password.contains(QChar::Null)) return false;
    const auto access = m_report.value(u"security"_s).toMap().value(u"access"_s).toString();
    if (access == u"certificateRequired" || access == u"badCertificate") {
        if (certificate.isEmpty()) return fail(uiTr("请选择收件人的 PFX 或 P12 证书"));
    } else if (access == u"passwordRequired" || access == u"badPassword") {
        if (!certificate.isEmpty() || password.isEmpty()) return fail(uiTr("请输入文档密码"));
    } else return false;
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    return start(m_source, password, certificate, m_attached);
}

bool DocumentInspector::start(const QString &source, const QString &password, const QString &certificate, bool attached)
{
    if (busy()) return false;
    const QFileInfo file(localPath(source));
    m_research->leaveSource(file.absoluteFilePath(),true);
    clearSource();
    if (!available()) return fail(uiTr("缺少文档检查组件，未在主进程中打开文件"));
    if (!file.isFile() || !file.isAbsolute() || file.isSymLink() || file.size() <= 0 || file.size() > (512LL<<20))
        return fail(uiTr("请选择不超过 512 MiB 的本地文档"));
    if (!certificate.isEmpty()) {
        const QFileInfo identity(localPath(certificate));
        const auto type = identity.suffix().toLower();
        if (!identity.isFile() || identity.isSymLink() || !identity.isAbsolute() || identity == file ||
            identity.size() <= 0 || identity.size() > (16LL<<20) || (type != u"pfx" && type != u"p12"))
            return fail(uiTr("请选择收件人的 PFX 或 P12 证书"));
        m_certificate = identity.absoluteFilePath();
    }
    m_source = file.absoluteFilePath();
    m_size = file.size();
    m_modified = file.lastModified().toMSecsSinceEpoch();
    m_attached = attached;
    return request(u"inspect"_s, attached && m_reader->isPdf() ? m_reader->currentPage() : 0, {}, password);
}

bool DocumentInspector::showPage(int number, const QString &requested)
{
    QString plate=requested;
    const int current=m_page.value(u"page"_s,-1).toInt();
    const bool spot=plate.startsWith(u'S');
    if (spot) {
        // S0 is a page-local resource. Never carry a numeric slot to a
        // different page where it may represent a completely different ink.
        bool ok=false;
        const int index=plate.sliced(1).toInt(&ok);
        if (!ok || index<0 || index>=16 || plate!=u"S%1"_s.arg(index) ||
            index>=m_page.value(u"spotNames"_s).toList().size()) return false;
        if (number!=current) plate.clear();
    }
    if (busy() || !m_report.value(u"preview"_s).toBool() || number < 0 ||
        number >= m_report.value(u"pages"_s).toInt() ||
        (!plate.isEmpty() && ((!spot && plate != u"TAC" && plate!=u"Proof" && (plate.size() != 1 || !u"CMYK"_s.contains(plate))) ||
                              !m_report.value(u"security"_s).toMap().value(u"copy"_s).toBool() ||
                              m_report.value(u"format"_s).toString() != u"PDF"))) return false;
    if (number == current && plate == m_page.value(u"plate"_s).toString()) return true;
    return request(u"inspectPage"_s, number, plate, {}, m_page.value(u"toggled"_s).toList());
}

bool DocumentInspector::magnifyObject(int index, int part)
{
    const auto objects=m_page.value(u"objects"_s).toList();
    const int page=m_page.value(u"page"_s,-1).toInt();
    if (busy() || !m_context || m_report.value(u"format"_s).toString()!=u"PDF" || page<0 ||
        !m_report.value(u"security"_s).toMap().value(u"copy"_s).toBool() ||
        !m_page.value(u"plate"_s).toString().isEmpty() || !m_page.value(u"toggled"_s).toList().isEmpty() ||
        index<0 || index>=objects.size() || part< -1 || part>=16) return false;
    const auto row=objects.at(index).toMap();
    const auto areas=row.value(u"riskAreas"_s).toList();
    if (part>=areas.size() || row.value(u"index"_s,-1).toInt()!=index) return false;
    const auto box=part<0 ? boxOf(row) : boxOf({{u"box"_s,areas.at(part)}});
    if (!box.intersects(QRectF(0,0,1,1)))
        return fail(uiTr("该对象没有位于可见页内的区域。"));
    return request(u"inspectDetail"_s,page,{}, {}, {}, {{u"index"_s,index},{u"part"_s,part}});
}

bool DocumentInspector::setProof(const QString &path, int intent, int limit, const QString &plate, bool reset)
{
    if (busy() || !m_context || m_page.isEmpty() || m_report.value(u"format"_s)!=u"PDF"_s ||
        !m_report.value(u"security"_s).toMap().value(u"copy"_s).toBool() ||
        intent<0 || intent>3 || limit<100 || limit>400 || (reset && (!path.isEmpty() || !plate.isEmpty())) ||
        (!plate.isEmpty() && plate!=u"Proof" && plate!=u"TAC")) return false;
    QString profile;
    if (!path.isEmpty()) {
        profile=localPath(path);
        const QFileInfo file(profile);
        const auto suffix=file.suffix().toLower();
        if (profile.isEmpty() || file.isSymLink() || !file.isFile() || file.size()<128 ||
            file.size()>(16<<20) || (suffix!=u"icc" && suffix!=u"icm") || plate!=u"Proof")
            return fail(uiTr("请选择本地 CMYK 输出配置文件，大小不超过 16 MiB。"));
    }
    return request(u"inspectPage"_s,m_page.value(u"page"_s).toInt(),plate,{},
                   m_page.value(u"toggled"_s).toList(),{},profile,
                   {{u"intent"_s,intent},{u"limit"_s,limit},{u"reset"_s,reset}});
}

bool DocumentInspector::toggleLayer(int index)
{
    if (busy() || !m_report.value(u"security"_s).toMap().value(u"copy"_s).toBool() ||
        m_report.value(u"format"_s).toString()!=u"PDF" || index < -1 ||
        index >= m_report.value(u"layers"_s).toList().size() || m_page.isEmpty()) return false;
    auto changed = m_page.value(u"toggled"_s).toList();
    if (index < 0) changed.clear();
    else if (!changed.removeAll(index)) changed.append(index);
    return request(u"inspectPage"_s, m_page.value(u"page"_s).toInt(), {}, {}, changed);
}

QString DocumentInspector::destination(const QString &text, const QString &extension) const
{
    auto target = localPath(text);
    if (target.isEmpty()) return {};
    if (!target.endsWith(extension, Qt::CaseInsensitive)) target += extension;
    const QFileInfo out(target);
    if (out == QFileInfo(m_source) || out.isSymLink() || (out.exists() && !out.isFile()) ||
        (!m_certificate.isEmpty() && out == QFileInfo(m_certificate)) ||
        (!m_revision.isEmpty() && out == QFileInfo(m_revision))) return {};
    return out.absoluteFilePath();
}

bool DocumentInspector::saveReport(const QString &target, bool includeMetadata)
{
    if (busy() || m_report.isEmpty()) return false;
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    const auto name = destination(target, u".json"_s);
    const auto error = uiTr("无法保存报告，请另选本地 JSON 文件");
    if (name.isEmpty()) return fail(error);
    auto report = m_report;
    if (!includeMetadata) {
        report.remove(u"metadata"_s);
        report.remove(u"flaggedMetadata"_s);
        report.remove(u"attachmentNames"_s);
    }
    // Page pixels and text excerpts are deliberately outside the report.
    if (!m_inkPages.isEmpty()) {
        auto summary=m_inkSummary;
        summary.insert(u"readings"_s,m_inkPages);
        report.insert(u"processInkSurvey"_s,summary);
    }
    if (!m_visual.isEmpty()) {
        QVariantList pages;
        for (const auto &comparison : m_visual) pages.append(comparison);
        report.insert(u"visualPagesReviewed"_s, pages);
        report.insert(u"visualSummary"_s, m_visualSummary);
        report.insert(u"confirmedOnly"_s, m_confirmedOnly);
    }
    if (!m_comparison.isEmpty()) report.insert(u"visualComparison"_s, m_comparison);
    if (!m_differences.isEmpty()) {
        if (!revisionUnchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
        report.insert(u"versionComparison"_s,m_differences);
    }
    QSaveFile file(name);
    file.setDirectWriteFallback(false);
    const auto bytes = QJsonDocument::fromVariant(report).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return fail(error);
    m_message = uiTr("报告已保存 · %1").arg(QDir::toNativeSeparators(name));
    emit changed();
    return true;
}

bool DocumentInspector::exportFiltered(const QString &target)
{
    if (busy() || !canUseBody()) return false;
    const auto name = destination(target, u".txt"_s);
    if (name.isEmpty()) return fail(uiTr("请选择其他文本文件"));
    return request(u"inspectText"_s, -1, name);
}

bool DocumentInspector::exportReadingCopy(const QString &target,const QString &kind)
{
    if (busy() || !canUseBody() ||
        (kind!=u"md" && kind!=u"docx" && kind!=u"epub")) return false;
    const auto name=destination(target,u'.'+kind);
    if (name.isEmpty()) return fail(uiTr("请选择其他文件保存阅读副本"));
    return request(u"inspectFormat"_s,-1,name);
}


bool DocumentInspector::prepareCopy()
{
    return !busy() && canUseBody() && m_context && request(u"inspectEdit"_s);
}

bool DocumentInspector::exportEditedCopy(const QString &target,const QString &kind,const QVariantMap &edits)
{
    if (busy() || !canUseBody() || !m_context ||
        (kind!=u"md" && kind!=u"docx" && kind!=u"epub")) return false;
    const auto name=destination(target,u'.'+kind);
    if (name.isEmpty()) return fail(uiTr("请选择其他文件保存阅读副本"));
    const auto sections=edits.value(u"sections"_s).toList();
    if (sections.isEmpty() || sections.size()>5000 ||
        QJsonDocument::fromVariant(edits).toJson(QJsonDocument::Compact).size()>(12<<20))
        return fail(uiTr("请保留至少一个章节，修订内容不能超过 12 MiB"));
    return request(u"inspectFormat"_s,-1,name,{},{},edits);
}

QObject *DocumentInspector::research() const { return m_research; }
bool DocumentInspector::prepareResearch()
{
    if (busy() || !canUseBody() || !m_context) return false;
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (!m_research->overview().isEmpty()) return true;
    if (m_research->busy()) return false;
    return request(u"inspectUnits"_s);
}

bool DocumentInspector::measureInks()
{
    const auto count=m_report.value(u"pages"_s).toInt();
    const auto security=m_report.value(u"security"_s).toMap();
    if (busy() || !m_context || m_report.value(u"format"_s).toString()!=u"PDF" ||
        !security.value(u"copy"_s).toBool() || security.value(u"encryption"_s).toString()!=u"none" ||
        !m_page.value(u"toggled"_s).toList().isEmpty() || count<=0 || count>5000 ||
        int(m_inkPages.size())>=count || m_page.isEmpty()) return false;
    m_stopInks=false;
    return request(u"inspectInks"_s,int(m_inkPages.size()));
}

void DocumentInspector::finishInks(const Result &result)
{
    m_measuring=false;
    const int count=m_report.value(u"pages"_s).toInt();
    if (!result.ink.isEmpty() && result.error.isEmpty()) m_inkPages.append(result.ink);
    const int done=int(m_inkPages.size());
    if (!m_stopInks && result.error.isEmpty() && done<count &&
        request(u"inspectInks"_s,done)) return;
    int measured=0,spotPages=0;
    double peak=0;
    QVariantList over,skipped;
    for (const auto &item:m_inkPages) {
        const auto row=item.toMap();
        if (!row.value(u"measured"_s).toBool()) {
            skipped.append(row.value(u"page"_s));
            continue;
        }
        ++measured;
        if (row.value(u"plates"_s).toMap().size()>4) ++spotPages;
        peak=qMax(peak,row.value(u"peakInk"_s).toDouble());
        if (row.value(u"overPixels"_s).toInt()>0) over.append(row.value(u"page"_s));
    }
    const auto settings=m_page.value(u"proof"_s).toMap();
    m_inkSummary={{u"done"_s,done},{u"total"_s,count},{u"measured"_s,measured},
                  {u"spotPages"_s,spotPages},{u"peakInk"_s,peak},{u"overPages"_s,over},
                  {u"unavailable"_s,skipped},{u"defaultLayers"_s,true},
                  {u"profile"_s,settings.value(u"custom"_s).toBool() ? u"custom"_s :
                    settings.value(u"available"_s).toBool() ? u"embedded"_s : u"device"_s},
                  {u"limit"_s,settings.value(u"limit"_s,300).toInt()}};
    m_progress=count>0 ? done*100/count : 0;
    if (m_message.isEmpty()) m_message=done==count
        ? uiTr("已测量 %1 页，超限 %2 页，跳过 %3 页。读数将随检查报告导出。").arg(measured).arg(over.size()).arg(skipped.size())
        : uiTr("已保留前 %1 页的墨量记录，可继续测量。").arg(done);
    emit inkChanged();
    emit changed();
}

bool DocumentInspector::request(const QString &op, int number, const QString &argument, const QString &password,
                                const QVariantList &toggled, const QVariantMap &edits,
                                const QString &profilePath, const QVariantMap &proof)
{
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (!m_context) {
        m_context = new Context;
        m_context->moveToThread(&m_thread);
        connect(&m_thread, &QThread::finished, m_context, &QObject::deleteLater);
        m_thread.start(QThread::LowPriority);
    }
    DocumentBroker::Request job;
    job.operation = op==u"inspectEdit" ? u"inspectUnits"_s : op;
    job.expectedSize = m_size;
    job.expectedModified = m_modified;
    if (op==u"inspectText" || op==u"inspectFormat" || job.operation==u"inspectUnits") {
        if (m_confirmedOnly) job.options.insert(u"confirmed"_s,confirmedSelection());
        QVariantList excluded;
        for (auto it=m_visual.cbegin(); it!=m_visual.cend(); ++it) {
            const auto ids=it.value().value(u"excluded"_s).toList();
            if (!ids.isEmpty()) excluded.append(QVariant(QVariantList{it.key(),ids}));
        }
        if (!excluded.isEmpty()) job.options.insert(u"excluded"_s,excluded);
    }
    if (op==u"inspectDetail") job.options=edits;
    else if (!edits.isEmpty()) job.options.insert(u"edits"_s,edits);
    if (op == u"inspect") {
        job.files.insert(u"source"_s, m_source);
        job.options.insert(u"format"_s, QFileInfo(m_source).suffix().toUpper());
        if (!password.isEmpty()) job.options.insert(u"password"_s, password);
        if (!m_certificate.isEmpty()) job.files.insert(u"certificate"_s, m_certificate);
        m_message = uiTr("正在隔离进程中检查文档…");
    } else if (op==u"inspectDetail") {
        job.options.insert(u"page"_s,number);
        m_message=uiTr("正在从原页绘制局部画面…");
    } else if (op==u"inspectInks") {
        m_measuring=true;
        job.options.insert(u"page"_s,number);
        job.options.insert(u"limit"_s,m_page.value(u"proof"_s).toMap().value(u"limit"_s,300).toInt());
        m_message=uiTr("正在估算四色及专色覆盖率 · %1 / %2").arg(number+1).arg(m_report.value(u"pages"_s).toInt());
    } else if (job.operation==u"inspectUnits") {
        if (op==u"inspectEdit") job.options.insert(u"editing"_s,true);
        m_message=uiTr("正在整理筛选正文…");
    } else if (op == u"inspectText" || op==u"inspectFormat") {
        job.target = argument;
        job.options.insert(u"kind"_s,QFileInfo(argument).suffix().toLower());
        job.options.insert(u"language"_s,uiTr("取消")==u"Cancel"?u"en"_s:u"zh"_s);
        m_message = uiTr("正在导出筛选后的文字…");
    } else {
        job.options.insert(u"toggled"_s, toggled);
        if (!profilePath.isEmpty()) job.files.insert(u"proof"_s,profilePath);
        if (!proof.isEmpty()) job.options.insert(u"proofSettings"_s,proof);
        m_message = uiTr("正在读取页面对象…");
    }
    m_busy = true;
    m_progress = m_measuring ? 100*number/qMax(1,m_report.value(u"pages"_s).toInt()) : 0;
    m_stop = std::stop_source{};
    const auto serial = ++m_serial;
    emit changed();
    QMetaObject::invokeMethod(m_context, [this, context=m_context, job=std::move(job), op, serial,
                                         number, argument, token=m_stop.get_token()]() mutable {
        Result result;
        try {
            if (op == u"inspect") {
                const auto format=job.options.value(u"format"_s).toString();
#if defined(MOREAD_READER_SANDBOX) && defined(MOREAD_HAS_7ZIP)
                if (format==u"CBZ" || format==u"CB7" || format==u"CBR") {
                    context->comic=std::make_unique<ReadChannel>();
                    auto opts=job.options;
                    opts.insert(u"format"_s,int(format==u"CBZ"?BookFormat::Cbz:format==u"CB7"?BookFormat::Cb7:BookFormat::Cbr));
                    opts.insert(u"inventory"_s,true);
                    opts.insert(u"cmd"_s,u"book"_s);
                    result.report=context->comic->start(job.files.value(u"source"_s),opts,{},token);
                    const auto error=result.report.value(u"error"_s).toString();
                    if (!error.isEmpty()) { result.report.clear(); context->comic.reset(); throw error.left(1024); }
                } else
#endif
                result.report = context->broker.run(job, token, [this, serial](int n, int total) {
                    if (total <= 0) return;
                    QMetaObject::invokeMethod(this, [this, serial, n, total] {
                        if (serial != m_serial || !m_busy) return;
                        m_progress = qBound(1, n * 95 / total, 95);
                        m_message = uiTr("正在检查文档 · %1 / %2").arg(n).arg(total);
                        emit changed();
                    }, Qt::QueuedConnection);
                });
                job.options.clear();
                job.files.clear();
                if (result.report.value(u"schema"_s).toInt() != 1 ||
                    !result.report.contains(u"security"_s) || result.report.value(u"findings"_s).toList().size() > 6000)
                    throw uiTr("文档组件协议错误");
                if (!result.report.value(u"preview"_s).toBool()) context->close();
            }
            if (op == u"inspectPage" || result.report.value(u"preview"_s).toBool()) {
                result.profileChanged=job.files.contains(u"proof"_s) ||
                    job.options.value(u"proofSettings"_s).toMap().value(u"reset"_s).toBool();
                const int index = op == u"inspect" ? qBound(0, number, qMax(0, result.report.value(u"pages"_s).toInt()-1)) : number;
                job.operation = u"inspectPage"_s;
                job.options.insert(u"page"_s,index);
                job.options.insert(u"edge"_s,1500);
                job.options.insert(u"plate"_s,argument);
                if (context->comic) {
                    result.pixels=context->comic->image({{u"cmd"_s,u"raster"_s},{u"page"_s,index},{u"edge"_s,1500}});
                    if (result.pixels.isNull()) throw uiTr("此页图像不可用");
                    result.page={{u"page"_s,index},{u"width"_s,result.pixels.width()},{u"height"_s,result.pixels.height()}};
                    result.image=encodeImage(result.pixels);
                } else result.page = context->broker.run(job, token);
                const auto objects = result.page.value(u"objects"_s).toList();
                const auto spots=result.page.value(u"spotNames"_s).toList();
                if (result.page.value(u"page"_s, -1).toInt() != index || objects.size() > 3000 ||
                    spots.size()>16 || result.page.value(u"plate"_s).toString()!=argument)
                    throw uiTr("文档组件协议错误");
                for (const auto &name:spots) {
                    if (name.typeId()!=QMetaType::QString || name.toString().size()>200)
                        throw uiTr("文档组件协议错误");
                }
                if (result.page.contains(u"rgb"_s)) {
                    result.pixels = readPixels(result.page);
                    result.image = encodeImage(result.pixels);
                    if (!token.stop_requested() && !objects.isEmpty() && argument.isEmpty() && result.page.value(u"toggled"_s).toList().isEmpty())
                        result.revealed = renderOverlay(result.pixels, objects);
                }
            } else if (op==u"inspectDetail") {
                auto detail=context->broker.run(job,token);
                result.detailPage=detail.value(u"page"_s,-1).toInt();
                result.detailIndex=detail.value(u"index"_s,-1).toInt();
                result.detailPart=detail.value(u"part"_s,-2).toInt();
                if (result.detailPage!=number || result.detailIndex!=job.options.value(u"index"_s).toInt() ||
                    result.detailPart!=job.options.value(u"part"_s).toInt() ||
                    detail.value(u"width"_s).toInt()>1536 || detail.value(u"height"_s).toInt()>880)
                    throw uiTr("文档组件协议错误");
                result.image=encodeImage(readPixels(detail));
                if (result.image.isEmpty()) throw uiTr("此页图像不可用");
            } else if (op==u"inspectInks") {
                result.ink=inkRecord(context->broker.run(job,token),number,job.options.value(u"limit"_s).toInt());
            } else if (job.operation==u"inspectUnits") {
                const auto answer=context->broker.run(job,token);
                if (!answer.value(u"filtered"_s).toBool()) throw uiTr("文档组件协议错误");
                result.units=answer.value(u"units"_s).toList();
                if (result.units.isEmpty() || result.units.size()>5000) throw uiTr("文档组件协议错误");
            } else if (op == u"inspectText" || op==u"inspectFormat") {
                context->broker.run(job, token);
                result.target = job.target;
            }
        } catch (const QString &error) { result.error = error; }
        catch (...) { result.error = uiTr("文档检查未完成"); }
        if (token.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, op, serial, result=std::move(result)] {
            if (serial == m_serial) finish(op, result);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
    return true;
}

void DocumentInspector::finish(const QString &op, const Result &result)
{
    m_busy = false;
    m_progress = result.error.isEmpty() ? 100 : 0;
    m_message = result.error;
    if (op==u"inspectDetail") {
        if (m_message.isEmpty() && !unchanged()) m_message=uiTr("原件发生变化，请重新打开后再检查");
        if (m_message.isEmpty() && result.detailPage==m_page.value(u"page"_s,-1).toInt())
            emit detailReady(result.detailPage,result.detailIndex,result.detailPart,result.image);
        emit changed();
        return;
    }
    if (op==u"inspectInks") {
        finishInks(result);
        return;
    }
    if (!result.units.isEmpty() && result.error.isEmpty() && unchanged()) {
        if (op==u"inspectEdit") emit copyReady(result.units);
        else {
            const int prompts=m_report.value(u"counts"_s).toMap().value(u"prompt"_s).toInt();
            const int visual=m_visualSummary.value(u"riskCount"_s).toInt();
            m_research->load(m_source,m_report.value(u"format"_s).toString()==u"PDF",result.units,
                             qBound(0,prompts,10000000)+qBound(0,visual,10000000),m_confirmedOnly);
        }
    }
    if (op == u"inspect" && !result.report.isEmpty()) {
        m_report = result.report;
        m_report.insert(u"version"_s, QStringLiteral(MOREAD_VERSION));
        m_report.insert(u"bytes"_s, m_size);
        m_report.insert(u"modifiedUtc"_s, QDateTime::fromMSecsSinceEpoch(m_modified, QTimeZone::UTC).toString(Qt::ISODate));
        emit reportChanged();
        refreshVisual();
    }
    if (!result.page.isEmpty() && result.error.isEmpty()) {
        if (!m_inkPages.isEmpty() && (result.profileChanged ||
            result.page.value(u"proof"_s).toMap().value(u"limit"_s)!=m_page.value(u"proof"_s).toMap().value(u"limit"_s))) {
            m_inkPages.clear();
            m_inkSummary.clear();
            emit inkChanged();
        }
        m_page = result.page;
        m_pixels = result.pixels;
        m_image = result.image;
        m_revealed = result.revealed;
        m_comparison = m_visual.value(m_page.value(u"page"_s,-1).toInt());
        emit pageChanged();
    }
    if (!result.target.isEmpty())
        m_message = (op==u"inspectFormat" ? uiTr("已保存阅读副本 · %1") : uiTr("已保存筛选文本 · %1"))
            .arg(QDir::toNativeSeparators(result.target));
    if (op==u"inspectFormat" && !result.target.isEmpty()) emit copySaved();
    emit changed();
}

QVariantMap DocumentInspector::compare(const QVariantList &objects, const WordLayer &visible)
{
    // Bucket OCR spans by vertical position. Only letters within the
    // corresponding geometric region can corroborate the underlying text.
    std::array<QList<int>, 64> buckets;
    auto bucket = [](qreal y) { return qBound(0, int(y*64), 63); };
    for (int i = 0; i < visible.spans.size(); ++i) {
        const auto &span = visible.spans[i];
        if (span.start < 0 || span.end > visible.text.size() || span.end <= span.start) continue;
        buckets[bucket(span.box.center().y())].append(i);
    }
    int matches = 0, scan = 0, approximate = 0;
    QVariantList rows;
    for (const auto &item : objects) {
        const auto obj = item.toMap();
        if (obj.value(u"kind"_s).toString() != u"text") continue;
        auto rect = boxOf(obj);
        if (rect.isEmpty() || !rect.intersects(QRectF(0, 0, 1, 1))) continue;
        const auto original = obj.value(u"text"_s).toString();
        const auto text = comparable(original);
        if (text.isEmpty()) continue;
        const auto sourceBox = rect;
        const qreal dx = qBound(.002, rect.width()*.05, .02);
        const qreal dy = qBound(.002, rect.height()*.35, .025);
        rect.adjust(-dx, -dy, dx, dy);
        QList<int> candidates;
        for (int b = bucket(rect.top()); b <= bucket(rect.bottom()); ++b) {
            for (const int index : buckets[b]) {
                const auto &candidate = visible.spans[index].box;
                if (!rect.intersects(candidate)) continue;
                // Do not use another line just because its ink overlaps the
                // padded search area (especially on tightly spaced scans).
                if (qAbs(candidate.center().y()-sourceBox.center().y()) <=
                    .65*qMax(sourceBox.height(),candidate.height())) candidates.append(index);
                if (candidates.size() > 512) break;
            }
            if (candidates.size() > 512) break;
        }
        std::sort(candidates.begin(), candidates.end());
        QString nearby, centered;
        for (const int i : std::as_const(candidates)) {
            const auto &span = visible.spans[i];
            const auto printed=visible.text.mid(span.start,span.end-span.start);
            nearby += printed;
            if (rect.contains(span.box.center())) centered+=printed;
        }
        const auto found=comparable(nearby);
        const bool exact = corroborationText(centered) == corroborationText(original);
        const bool matched = exact || (text.size() >= 2 && similar(text, found));
        const auto reasons=obj.value(u"reasons"_s).toStringList();
        const bool scanText = reasons.contains(u"scanText"_s);
        const bool eligible=exact && text.size() >= 2 &&
                            (reasons.isEmpty() || (scanText && reasons.size()==1)) &&
                            !obj.value(u"suspect"_s).toBool() && !obj.value(u"sensitive"_s).toBool();
        matches += matched;
        approximate += matched && !exact;
        scan += matched && scanText;
        const auto code = !matched ? u"unconfirmed"_s : !exact ? u"nearMatch"_s
                          : scanText ? u"scanMatch"_s : u"match"_s;
        rows.append(QVariantMap{{u"index"_s, obj.value(u"index"_s)}, {u"box"_s, obj.value(u"box"_s)},
                                {u"eligible"_s,eligible}, {u"code"_s, code}});
    }
    return {{u"checked"_s, rows.size()}, {u"matches"_s, matches}, {u"scanMatches"_s, scan},
            {u"approximate"_s, approximate}, {u"exact"_s, matches-approximate},
            {u"misses"_s, rows.size()-matches}, {u"rows"_s, rows}, {u"recognized"_s, !visible.text.trimmed().isEmpty()}};
}

QString DocumentInspector::revisionName() const { return QFileInfo(m_revision).fileName(); }

bool DocumentInspector::revisionUnchanged() const
{
    const QFileInfo file(m_revision);
    return unchanged() && file.isFile() && !file.isSymLink() && file.size()==m_revisionSize &&
           file.lastModified().toMSecsSinceEpoch()==m_revisionModified;
}

void DocumentInspector::closeDifferences()
{
    if (m_revision.isEmpty() && !m_comparing) return;
    if (m_comparing) {
        ++m_serial;
        m_stop.request_stop();
        m_comparing=m_busy=false;
    }
    if (m_context) QMetaObject::invokeMethod(m_context,[context=m_context]{ context->differences.reset(); });
    m_revision.clear();
    m_differences.clear();
    m_pair.clear();
    m_message.clear();
    emit pairChanged();
    emit differencesChanged();
    emit changed();
}

bool DocumentInspector::comparePdf(const QString &revision)
{
    if (busy() || !m_context || m_report.value(u"format"_s).toString()!=u"PDF") return false;
    const auto security=m_report.value(u"security"_s).toMap();
    if (!security.value(u"copy"_s).toBool() || security.value(u"encryption"_s).toString()!=u"none")
        return fail(uiTr("仅可比较能直接打开、未加密且允许复制的 PDF"));
    const QFileInfo file(localPath(revision));
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (!file.isAbsolute() || !file.isFile() || file.isSymLink() || file==QFileInfo(m_source) ||
        file.size()<=0 || file.size()>(512LL<<20) || file.suffix().toLower()!=u"pdf")
        return fail(uiTr("请另选一份不超过 512 MiB 的本地 PDF"));
    closeDifferences();
    m_revision=file.absoluteFilePath();
    m_revisionSize=file.size();
    m_revisionModified=file.lastModified().toMSecsSinceEpoch();
    emit differencesChanged();
    return differenceJob(-1);
}

bool DocumentInspector::showDifference(int index)
{
    if (busy() || index<0 || index>=m_differences.value(u"rows"_s).toList().size()) return false;
    if (!revisionUnchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    if (index==m_pair.value(u"index"_s,-1).toInt()) return true;
    return differenceJob(index);
}

bool DocumentInspector::differenceJob(int index)
{
    m_busy=m_comparing=true;
    m_progress=0;
    m_stop=std::stop_source{};
    const auto serial=++m_serial;
    m_message=index<0 ? uiTr("正在匹配页序并比较文字与画面…") : uiTr("正在读取差异页…");
    emit changed();
    QMetaObject::invokeMethod(m_context,[this,context=m_context,token=m_stop.get_token(),serial,index,
                                         left=m_source,right=m_revision] {
        QVariantMap summary,pair;
        QString error;
        try {
            int row=index;
            if (row<0) {
                context->differences=std::make_unique<PdfDifference>();
                summary=context->differences->analyze(left,right,token,[this,serial](int p) {
                    QMetaObject::invokeMethod(this,[this,serial,p] {
                        if (serial==m_serial && m_comparing) { m_progress=p; emit changed(); }
                    });
                });
                row=0;
                const auto rows=summary.value(u"rows"_s).toList();
                for (int i=0;i<rows.size();++i)
                    if (rows.at(i).toMap().value(u"kind"_s).toString()!=u"same") { row=i; break; }
            }
            if (token.stop_requested()) return;
            if (!context->differences) throw uiTr("请重新选择要比较的 PDF");
            const auto images=context->differences->preview(row);
            pair.insert(u"index"_s,row);
            if (!images.left.isNull()) pair.insert(u"left"_s,encodeImage(images.left));
            if (!images.right.isNull()) pair.insert(u"right"_s,encodeImage(images.right));
        } catch (const QString &why) { error=why; }
        catch (...) { error=uiTr("未完成 PDF 比较"); }
        if (token.stop_requested()) return;
        if (!error.isEmpty() && index<0) context->differences.reset();
        QMetaObject::invokeMethod(this,[this,serial,index,summary,pair,error] {
            if (serial!=m_serial || !m_comparing) return;
            m_busy=m_comparing=false;
            m_message=revisionUnchanged()?error:uiTr("原件发生变化，请重新打开后再检查");
            m_progress=m_message.isEmpty()?100:0;
            if (m_message.isEmpty()) {
                if (index<0) { m_differences=summary; emit differencesChanged(); }
                m_pair=pair;
                emit pairChanged();
            }
            emit changed();
        });
    });
    return true;
}

bool DocumentInspector::saveDifferences(const QString &target)
{
    if (busy() || m_differences.isEmpty()) return false;
    if (!revisionUnchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    const auto name=destination(target,u".json"_s);
    if (name.isEmpty()) return fail(uiTr("无法保存报告，请另选本地 JSON 文件"));
    QSaveFile file(name);
    file.setDirectWriteFallback(false);
    const auto bytes=QJsonDocument::fromVariant(m_differences).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
        return fail(uiTr("无法保存报告，请另选本地 JSON 文件"));
    m_message=uiTr("报告已保存 · %1").arg(QDir::toNativeSeparators(name));
    emit changed();
    return true;
}

bool DocumentInspector::canUseBody() const
{
    return m_confirmedOnly ? m_report.value(u"canConfirmText"_s).toBool() &&
                             m_visualSummary.value(u"eligible"_s).toInt()>0
                           : m_report.value(u"canExportText"_s).toBool() &&
                             m_report.value(u"filteredObjects"_s,1).toInt() >
                                 m_visualSummary.value(u"withheld"_s).toInt();
}

void DocumentInspector::setConfirmedOnly(bool enabled)
{
    if (busy() || m_confirmedOnly==enabled || (enabled && (!m_report.value(u"canConfirmText"_s).toBool()
        || !m_visualSummary.value(u"eligible"_s).toInt()))) return;
    m_research->leaveSource();
    m_confirmedOnly=enabled;
    emit visualChanged();
}

QVariantList DocumentInspector::confirmedSelection() const
{
    QVariantList selection;
    for (auto it=m_visual.cbegin();it!=m_visual.cend();++it) {
        QVariantList indices;
        const auto rows=it.value().value(u"rows"_s).toList();
        for (const auto &value:rows) {
            const auto row=value.toMap();
            if (row.value(u"eligible"_s).toBool()) indices.append(row.value(u"index"_s));
        }
        if (!indices.isEmpty()) selection.append(QVariant(QVariantList{it.key(),indices}));
    }
    return selection;
}

void DocumentInspector::filterVisualRisks(QVariantMap &comparison, const QVariantList &objects,
                                           const QVariantList &alerts, bool truncated)
{
    // Also consider short strings, punctuation and objects without a match
    // candidate. These can appear in the default body even with OCR enabled.
    QList<QRectF> regions;
    bool entirePage=truncated;
    for (const auto &alert:alerts) {
        const auto risk=boxOf(alert.toMap());
        if (!risk.isValid()) { entirePage=true; break; }
        regions.append(risk);
    }
    QVariantList excluded;
    QSet<int> blocked;
    int withheld=0;
    if (entirePage || !regions.isEmpty()) {
        for (const auto &value:objects) {
            const auto obj=value.toMap();
            if (obj.value(u"kind"_s)!=u"text"_s) continue;
            const auto box=boxOf(obj);
            if (!entirePage && box.isValid() &&
                std::none_of(regions.cbegin(),regions.cend(),[&](const auto &r){return r.intersects(box);})) continue;
            const int index=obj.value(u"index"_s,-1).toInt();
            blocked.insert(index);
            excluded.append(index);
            if (obj.value(u"reasons"_s).toList().isEmpty() && !obj.value(u"suspect"_s).toBool()
                && !obj.value(u"sensitive"_s).toBool()) ++withheld;
        }
    }
    auto rows=comparison.value(u"rows"_s).toList();
    int eligible=0;
    for (auto &v:rows) {
        auto row=v.toMap();
        if (!row.value(u"eligible"_s).toBool()) continue;
        if (!blocked.contains(row.value(u"index"_s).toInt())) ++eligible;
        else { row.insert(u"eligible"_s,false); v=row; }
    }
    comparison.insert(u"rows"_s,rows);
    comparison.insert(u"eligible"_s,eligible);
    comparison.insert(u"excluded"_s,excluded);
    comparison.insert(u"withheld"_s,withheld);
    comparison.insert(u"alerts"_s,alerts);
    comparison.insert(u"truncated"_s,truncated);
}

void DocumentInspector::refreshVisual()
{
    const int total=int(m_report.value(u"visualPages"_s).toList().size());
    QVariantMap summary{{u"total"_s,total},{u"done"_s,m_visual.size()}};
    int checked=0,misses=0,matched=0,scans=0,eligible=0,riskCount=0,withheld=0;
    QVariantList risks,missing;
    for (const auto &page:m_visual) {
        checked+=page.value(u"checked"_s).toInt();
        misses+=page.value(u"misses"_s).toInt();
        matched+=page.value(u"matches"_s).toInt();
        scans+=page.value(u"scanMatches"_s).toInt();
        eligible+=page.value(u"eligible"_s).toInt();
        withheld+=page.value(u"withheld"_s).toInt();
        const auto alerts=page.value(u"alerts"_s).toList();
        riskCount+=int(alerts.size());
        for (const auto &risk:alerts) if (risks.size()<2000) risks.append(risk);
        if (page.value(u"misses"_s).toInt()>0) {
            missing.append(QVariantMap{{u"page"_s,page.value(u"page"_s)},{u"code"_s,u"unconfirmed"_s},
                {u"facts"_s,QVariantMap{{u"count"_s,page.value(u"misses"_s)}}}});
        }
    }
    summary.insert(u"checked"_s, checked);
    summary.insert(u"misses"_s, misses);
    summary.insert(u"matches"_s, matched);
    summary.insert(u"scanMatches"_s, scans);
    summary.insert(u"eligible"_s, eligible);
    summary.insert(u"riskCount"_s,riskCount);
    summary.insert(u"withheld"_s,withheld);
    summary.insert(u"alerts"_s,risks);
    summary.insert(u"missing"_s,missing);
    m_visualSummary=summary;
    emit visualChanged();
}

bool DocumentInspector::compareVisible() { return startVisual(false); }
bool DocumentInspector::compareAll() { return startVisual(true); }

bool DocumentInspector::startVisual(bool all)
{
    const auto security=m_report.value(u"security"_s).toMap();
    if (busy() || !ocrAvailable() || !m_context || m_report.value(u"format"_s).toString()!=u"PDF" ||
        security.value(u"encryption"_s).toString()!=u"none" || !security.value(u"copy"_s).toBool() ||
        !m_page.value(u"plate"_s).toString().isEmpty() || !m_page.value(u"toggled"_s).toList().isEmpty())
        return false;
    if (!unchanged()) return fail(uiTr("原件发生变化，请重新打开后再检查"));
    const auto pages=m_report.value(u"visualPages"_s).toList();
    const int current=m_page.value(u"page"_s,-1).toInt();
    const int count=m_report.value(u"checked"_s).toInt();
    if (pages.size()>5000 || count>5000) return false;
    m_visualQueue.clear();
    int previous=-1;
    for (const auto &item:pages) {
        const int n=item.toInt();
        if (n<=previous || n>=count) return fail(uiTr("文档组件协议错误"));
        previous=n;
        if ((all || current==n) && !m_visual.contains(n)) m_visualQueue.append(n);
    }
    if (m_visualQueue.isEmpty()) return false;
    // A pixel-only warning can invalidate an existing text-only index too.
    m_research->leaveSource();
    m_visualTotal=int(m_visualQueue.size());
    m_stop=std::stop_source{};
    ++m_serial;
    m_busy=m_inference=true;
    nextVisual();
    return true;
}

void DocumentInspector::finishVisual(const QString &message)
{
    if (m_context) QMetaObject::invokeMethod(m_context,[c=m_context]{c->vision.reset();},Qt::QueuedConnection);
    m_visualQueue.clear();
    m_message=message;
    m_inference=m_busy=false;
    InferenceQueue::shared().release(this);
    refreshVisual();
    emit changed();
}

void DocumentInspector::nextVisual()
{
    if (m_visualQueue.isEmpty()) {
        m_progress=100;
        finishVisual(uiTr("已完成本次 OCR 对照"));
        return;
    }
    if (!unchanged()) {
        finishVisual(uiTr("原件发生变化，请重新打开后再检查"));
        return;
    }
    const int page=m_visualQueue.takeFirst();
    const int done=m_visualTotal-int(m_visualQueue.size())-1;
    m_progress=done*100/m_visualTotal;
    m_message=uiTr("正在本机对照第 %1 页 · %2 / %3").arg(page+1).arg(done+1).arg(m_visualTotal);
    emit changed();
    const auto serial=m_serial;
    const bool current=m_page.value(u"page"_s,-1).toInt()==page;
    DocumentBroker::Request job;
    job.expectedSize=m_size;
    job.expectedModified=m_modified;
    const auto priority=m_visualTotal==1 ? InferenceQueue::Interactive : InferenceQueue::Background;
    InferenceQueue::shared().schedule(this,priority,[this,serial,page,current,job] {
        if (serial!=m_serial || !m_inference) return;
        QMetaObject::invokeMethod(m_context,[this,c=m_context,serial,page,job,token=m_stop.get_token(),
                session=m_sessionStop.get_token(),image=current?m_pixels:QImage{},
                objects=current?m_page.value(u"objects"_s).toList():QVariantList{}]() mutable {
            QString error;
            QVariantMap result;
            try {
                if (token.stop_requested()) return;
                if (image.isNull()) {
                    job.operation=u"inspectPage"_s;
                    job.options={{u"page"_s,page},{u"edge"_s,1500}};
                    auto data=c->broker.run(job,session);
                    if (token.stop_requested()) return;
                    objects=data.value(u"objects"_s).toList();
                    if (data.value(u"page"_s,-1).toInt()!=page || objects.size()>3000)
                        throw uiTr("文档组件协议错误");
                    image=readPixels(data);
                }
                if (!c->vision) c->vision=std::make_unique<OcrEngine>();
                const auto visible=c->vision->read(image,1,token);
                if (token.stop_requested()) return;
                result=compare(objects,visible);
                result.insert(u"page"_s,page);
                const auto lines=visible.text.split(u'\n');
                if (visible.text.size()>160000 || lines.size()>5000) throw uiTr("本页 OCR 文字量超过对照上限");
                QVector<QRectF> boxes(lines.size());
                int lineNumber=0,offset=0;
                for (const auto &span:visible.spans) {
                    while (lineNumber+1<lines.size() && span.start>offset+lines.at(lineNumber).size()) {
                        offset+=int(lines.at(lineNumber).size())+1;
                        ++lineNumber;
                    }
                    if (span.box.isValid()) boxes[lineNumber]|=span.box;
                }
                job.operation=u"inspectVision"_s;
                job.options={{u"page"_s,page},{u"lines"_s,lines}};
                const auto reply=c->broker.run(job,session);
                const auto signalsFound=reply.value(u"signals"_s).toList();
                if (reply.value(u"page"_s,-1).toInt()!=page || signalsFound.size()>256)
                    throw uiTr("文档组件协议错误");
                QVariantList alerts;
                for (const auto &v:signalsFound) {
                    auto item=v.toMap();
                    const int pos=item.value(u"line"_s,-2).toInt();
                    if (pos< -1 || pos>=boxes.size()) throw uiTr("文档组件协议错误");
                    const auto code=item.value(u"code"_s).toString();
                    item={{u"page"_s,page},{u"code"_s,code},{u"group"_s,code==u"visualPrompt"?u"prompt"_s:u"sensitive"_s},
                          {u"facts"_s,QVariantMap{{u"origin"_s,u"ocrPixels"_s}}}};
                    if (pos>=0 && boxes.at(pos).isValid()) {
                        const auto &r=boxes.at(pos);
                        item.insert(u"box"_s,QVariantList{r.x(),r.y(),r.width(),r.height()});
                    }
                    alerts.append(item);
                }
                filterVisualRisks(result,objects,alerts,reply.value(u"truncated"_s).toBool());

            } catch (const QString &why) { error=why; }
              catch (...) { error=uiTr("本机 OCR 对照未完成"); }
            if (token.stop_requested()) return;
            QMetaObject::invokeMethod(this,[this,serial,page,result,error] {
                if (serial!=m_serial || !m_inference) return;
                InferenceQueue::shared().release(this);
                if (!error.isEmpty() || !unchanged()) {
                    finishVisual(error.isEmpty()?uiTr("原件发生变化，请重新打开后再检查"):error);
                    return;
                }
                m_visual.insert(page,result);
                if (page==m_page.value(u"page"_s,-1).toInt()) {
                    m_comparison=result;
                    emit pageChanged();
                }
                if (!m_visualQueue.isEmpty() && (m_visual.size()<10 || m_visual.size()%10==0)) refreshVisual();
                nextVisual();
            },Qt::QueuedConnection);
        },Qt::QueuedConnection);
    });
}

} // namespace mread
