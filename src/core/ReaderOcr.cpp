#include "core/UiText.h"
#include "ReaderEngine.h"
#include "OcrService.h"
#include "OcrEngine.h"
#include "OcrDocument.h"
#include "PdfWorkspace.h"
#include "ReaderDocument_p.h"
#include <QPdfDocument>
#include <QBuffer>
#include <QFileInfo>
#include <QTextBlock>
#include <QUuid>

namespace mread {

int ReaderEngine::ocrPage() const { return fixedLayout() ? m_currentPage : m_currentChapter; }
bool ReaderEngine::ocrHere() const { return m_ocrPages.contains(ocrPage()); }

bool ReaderEngine::ocrSupported() const
{
    if (!m_library || !m_book || m_book->protectedComic || m_bookId.isEmpty() || m_pdfPasswordRequired || !m_library->ocrService()->available()) return false;
    if (m_book->isPdf) {
        if (!m_nativePdf) return false;
        const auto meta = m_nativePdf->properties();
        return meta.value(QStringLiteral("canCopy")).toBool() && !meta.value(QStringLiteral("encrypted")).toBool();
    }
    return m_book->fixedLayout || !m_book->resources.isEmpty();
}

void ReaderEngine::setupOcr()
{
    connect(this, &ReaderEngine::bookChanged, this, &ReaderEngine::loadOcr);
    m_ocrTimer.setSingleShot(true);
    m_ocrTimer.setInterval(650);
    connect(&m_ocrTimer, &QTimer::timeout, this, &ReaderEngine::autoRecognize);
    connect(this, &ReaderEngine::currentPageChanged, this, [this] {
        emit ocrChanged();
        if (m_book && (!ocrHere() || (fixedLayout() && spreadStep() > 1))) m_ocrTimer.start();
    });
    if (!m_library) return;
    auto *service = m_library->ocrService();
    connect(service, &OcrService::recognized, this, [this](const QString &id, int page, bool found, bool automatic) {
        if (!m_book || id != m_bookId || m_ocrStamp != LibraryStore::ocrRevision(m_book->sourcePath)) return;
        if (found) m_ocrPages.insert(page);
        else m_ocrPages.remove(page);
        m_ocrCache.remove(page);
        if (found && !m_searchQuery.trimmed().isEmpty()) m_ocrSearchPending = true;
        if (m_checkedTextPage == page) m_checkedTextPage = m_emptyPageNotice = -1;
        if (m_pdfSelPage == page && !hasSelection()) clearSelectionInternal();
        emit ocrChanged();
        if (page == ocrPage() && !automatic && !m_library->ocrService()->count()) {
            if (!found) emit notice(uiTr("本页未识别出文字，可尝试更高精度或框选文字区域"));
            else if (!fixedLayout()) emit ocrPreview(pageWords(page).text, uiTr("本节图片文字"));
            else emit notice(uiTr("文字层已就绪，可以划词、复制、搜索或标注"));
        }
        emit presentationChanged();
    });
    connect(service, &OcrService::previewReady, this, [this](const QString &key, const QString &text, const QString &error) {
        if (m_ocrRequest != key) return;
        m_ocrRequest.clear();
        if (!error.isEmpty()) emit notice(error);
        else if (text.trimmed().isEmpty()) emit notice(uiTr("未找到文字，请框选更清晰的区域"));
        else emit ocrPreview(text, m_ocrMode == u"formula" ? uiTr("公式 · LaTeX")
            : m_ocrMode == u"handwriting" ? uiTr("手写与复杂文字")
            : m_ocrMode == u"table" ? uiTr("表格 · 制表符分列")
            : m_ocrMode == u"unwarp" ? uiTr("矫正后的图片文字") : uiTr("图片文字"));
    });
    connect(service, &OcrService::cleared, this, [this](const QString &id) {
        if (!id.isEmpty() && id != m_bookId) return;
        if (m_pdfSelPage >= 0 && m_ocrPages.contains(m_pdfSelPage)) clearSelection();
        m_ocrCache.clear();
        m_ocrPages.clear();
        m_ocrTimer.stop();
        m_checkedTextPage = m_emptyPageNotice = -1;
        emit ocrChanged();
        if (!m_searchQuery.trimmed().isEmpty()) runSearch();
    });
    connect(service, &OcrService::finished, this, [this] {
        if (m_ocrSearchPending && m_book && !m_searchQuery.trimmed().isEmpty()) runSearch();
        m_ocrSearchPending = false;
    });
    connect(m_library, &LibraryModel::preferenceChanged, this, [this](const QString &name) {
        if (name == u"ocrAuto" && m_book) m_ocrTimer.start();
    });
}

void ReaderEngine::loadOcr()
{
    m_ocrTimer.stop();
    m_ocrRequest.clear();
    m_ocrSearchPending = false;
    m_ocrCache.clear();
    m_ocrPages.clear();
    m_ocrStamp.clear();
    if (ocrSupported()) {
        m_ocrStamp = LibraryStore::ocrRevision(m_book->sourcePath);
        m_ocrPages = LibraryStore::ocrPages(m_bookId, m_ocrStamp);
        if (!ocrHere() || (fixedLayout() && spreadStep() > 1)) m_ocrTimer.start();
    }
    emit ocrChanged();
}

WordLayer ReaderEngine::pageWords(int page) const
{
    if (!m_book || page < 0) return {};
    if (!m_ocrPages.contains(page)) return m_book->wordPage ? m_book->wordPage(page) : WordLayer{};
    if (const auto *cached = m_ocrCache.object(page)) return *cached;
    const auto layer = LibraryStore::ocrLayer(m_bookId, m_ocrStamp, page);
    m_ocrCache.insert(page, new WordLayer(layer));
    return layer;
}

QString ReaderEngine::fixedText(int page) const
{
    if (!m_book || page < 0) return {};
    if (m_ocrPages.contains(page) || m_book->wordPage) return pageWords(page).text;
    if (m_pdf && page < m_pdf->pageCount()) return m_pdf->getAllText(page).text();
    return {};
}

void ReaderEngine::autoRecognize()
{
    if (!ocrSupported() || !m_library->preferences().value(QStringLiteral("ocrAuto")).toBool()
        || m_cachePaused || m_loading) return;
    if (!fixedLayout()) {
        if (m_currentChapter >= 0 && m_currentChapter < m_book->chapters.size() && !ocrHere()
            && m_book->chapters.at(m_currentChapter).html.contains(QStringLiteral("mread://img/")))
            m_library->ocrService()->scan(m_bookId, m_currentChapter, false, true);
        return;
    }
    for (int i = m_currentPage; i < qMin(m_totalPages, m_currentPage + spreadStep()); ++i) {
        if (m_ocrPages.contains(i)) continue;
        if (m_pdf && !OcrEngine::needsRecognition(*m_pdf,i)) continue;
        // DjVu and XPS are probed for native text by the background decoder.
        m_library->ocrService()->scan(m_bookId, i, false, true);
    }
}

bool ReaderEngine::recognizePage(bool replace)
{
    if (!ocrSupported()) return false;
    return m_library->ocrService()->scan(m_bookId, ocrPage(), replace);
}
bool ReaderEngine::recognizeBook(bool force)
{
    return ocrSupported() && m_library->ocrService()->scan(m_bookId,-1,force);
}

QString ReaderEngine::recognizedText() const
{
    return ocrHere() ? pageWords(ocrPage()).text : QString();
}

bool ReaderEngine::exportStructuredOcr(const QString &target)
{
    if (m_exportingOcr || !ocrSupported() || m_ocrStamp.isEmpty() || !ocrCount()) return false;
    const QUrl url(target);
    const QString path = url.isLocalFile() ? url.toLocalFile() : target;
    const QFileInfo file(path);
    if (!file.isAbsolute() || file.suffix().compare(QStringLiteral("html"), Qt::CaseInsensitive)
        || file.isSymLink() || file == QFileInfo(m_book->sourcePath)) return false;
    m_exportingOcr = true;
    m_ocrExport = std::jthread([this, db = LibraryStore::databaseFile(), id = m_bookId, title = m_book->title,
                                source = m_book->sourcePath, stamp = m_ocrStamp, path, fixed = fixedLayout()]
                               (std::stop_token stop) {
        const int count = ocr::writeDocument(db, id, title, source, stamp, path, fixed, stop);
        QMetaObject::invokeMethod(this, [this, count, path, stop] {
            m_exportingOcr = false;
            emit ocrChanged();
            if (count && m_library)
                emit m_library->fileCreated(uiTr("已导出结构化 OCR 文档 · %1 页").arg(count), path);
            else if (!stop.stop_requested())
                emit notice(uiTr("结构化 OCR 导出失败，原件和书库未改变。"));
        }, Qt::QueuedConnection);
    });
    emit ocrChanged();
    return true;
}

QVariantMap ReaderEngine::ocrAnalysis() const
{
    if (!ocrHere()) return {};
    const auto layer = pageWords(ocrPage());
    return {{QStringLiteral("history"), LibraryStore::ocrHistory(m_bookId,m_ocrStamp,ocrPage())},
            {QStringLiteral("uncertain"), layer.uncertain}, {QStringLiteral("blocks"), layer.blocks}, {QStringLiteral("rotation"), layer.rotation},
            {QStringLiteral("corrected"), layer.corrected}, {QStringLiteral("page"), ocrPage()}};
}

QString ReaderEngine::ocrProofImage(int page)
{
    if (!fixedLayout() || !ocrSupported() || page != ocrPage()) return {};
    auto picture = ocrArea(page,QRectF(0,0,1,1));
    if (picture.isNull()) return {};
    if (const int rotation = pageWords(page).rotation)
        picture = picture.transformed(QTransform().rotate(-rotation));
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    if (!picture.scaled(1800,1800,Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&buffer,"JPG",90)) return {};
    return QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(buffer.data().toBase64());
}

namespace {
QList<QRectF> lineGeometry(const WordLayer &layer)
{
    QList<QRectF> result;
    int offset = 0, span = 0;
    for (auto line : QStringView(layer.text).split(QLatin1Char('\n'))) {
        QRectF box;
        while (span < layer.spans.size() && layer.spans[span].start < offset + line.size())
            box |= layer.spans[span++].box;
        result.append(box);
        offset += int(line.size()) + 1;
    }
    return result;
}
}

QVariantMap ReaderEngine::ocrVersion(int page, qint64 version) const
{
    if (!ocrSupported() || !ocrHere() || page != ocrPage() || version <= 0) return {};
    const auto selected = LibraryStore::previousOcr(m_bookId,m_ocrStamp,page,version);
    if (selected.text.isEmpty()) return {};
    QVariantMap result{{QStringLiteral("text"),selected.text}};
    const auto live = pageWords(page);
    if (!live.corrected || selected.corrected || selected.text.size()>500000 || live.text.size()>500000) return result;
    // Manual corrections preserve line boundaries. Use the model that preceded
    // the edits as the common ancestor, and match the new pass in page space.
    WordLayer base;
    bool candidate = false;
    for (const auto &entry : LibraryStore::ocrHistory(m_bookId,m_ocrStamp,page)) {
        const auto row = entry.toMap();
        const auto id = row.value(QStringLiteral("version")).toLongLong();
        if (version == id) candidate = row.value(QStringLiteral("kind")).toString() == u"candidate";
        if (row.value(QStringLiteral("kind")).toString() == u"model") {
            if (candidate) base = LibraryStore::previousOcr(m_bookId,m_ocrStamp,page,id);
            break;
        }
    }
    if (base.text.isEmpty()) return result;
    const auto original = base.text.split(QLatin1Char('\n'));
    auto merged = live.text.split(QLatin1Char('\n'));
    const auto fresh = selected.text.split(QLatin1Char('\n'));
    if (merged.size() != original.size() || merged.size()>2500 || fresh.size()>2500) return result;
    const auto positions = lineGeometry(base), newer = lineGeometry(selected);
    QSet<int> used;
    QVariantList conflicts;
    for (int i = 0; i < original.size(); ++i) {
        const auto a = positions[i];
        int index = -1;
        if (a.isEmpty() && fresh.size() == original.size()) index = i;
        else {
            double best = .46, second = 0;
            for (int j=0; j<newer.size(); ++j) {
                const auto b = newer[j], intersection = a & b;
                if (intersection.isEmpty()) continue;
                const double overlap = 2.*intersection.width()*intersection.height() /
                    (a.width()*a.height()+b.width()*b.height());
                if (overlap > best) { second = index < 0 ? 0 : best; best = overlap; index = j; }
                else second = qMax(overlap,second);
            }
            if (best-second < .12 || used.contains(index)) index = -1;
        }
        if (index < 0) { conflicts.append(i+1); continue; }
        used.insert(index);
        const auto &next = fresh[index];
        if (next == original[i] || next == merged[i]) continue;
        if (merged[i] == original[i] && !next.trimmed().isEmpty()) merged[i] = next;
        else conflicts.append(i+1);
    }
    result.insert(QStringLiteral("merged"),merged.join(QLatin1Char('\n')));
    result.insert(QStringLiteral("conflicts"),conflicts);
    result.insert(QStringLiteral("unmatched"),fresh.size()-used.size());
    return result;
}

bool ReaderEngine::restoreOcrVersion(int page, qint64 version, const QString &before)
{
    if (!ocrSupported() || !ocrHere() || page != ocrPage() || before.isEmpty() ||
        m_ocrStamp != LibraryStore::ocrRevision(m_book->sourcePath)) return false;
    auto selected = LibraryStore::previousOcr(m_bookId,m_ocrStamp,page,version);
    if (selected.text.isEmpty()) return false;
    selected.corrected = true;
    if (!LibraryStore::storeOcr(m_bookId,m_ocrStamp,page,selected,before)) {
        emit notice(uiTr("识别结果正在更新或已更改，请稍后再试"));
        return false;
    }
    if (m_pdfSelPage == page) clearSelection();
    emit m_library->ocrService()->recognized(m_bookId,page,true,true);
    emit m_library->indexChanged();
    if (m_ocrSearchPending) { runSearch(); m_ocrSearchPending = false; }
    emit notice(uiTr("已恢复此版本，上一版仍在历史记录中"));
    return true;
}

bool ReaderEngine::correctOcr(int page, const QString &before, const QString &replacement)
{
    if (!ocrSupported() || !ocrHere() || page != ocrPage() || before.isEmpty() ||
        replacement.trimmed().isEmpty() || replacement.size() > 4000000 || replacement.contains(QChar::Null) ||
        m_ocrStamp != LibraryStore::ocrRevision(m_book->sourcePath)) {
        emit notice(uiTr("无法校正此页，请重新打开识别结果并检查输入"));
        return false;
    }
    auto *service = m_library->ocrService();
    auto layer = LibraryStore::ocrLayer(m_bookId, m_ocrStamp, page);
    if (layer.text != before || (service->busy() && service->book() == m_bookId && !service->paused())) {
        emit notice(uiTr("识别结果正在更新或已更改，请稍后再试"));
        return false;
    }
    if (before == replacement) return true;
    if (!layer.spans.isEmpty()) {
        // Keep physical line breaks. Within a changed line map only the
        // edited range proportionally, preserving the positions of the
        // untouched prefix and suffix, including surrogate pairs.
        const auto oldLines = QStringView(before).split(QLatin1Char('\n'));
        const auto newLines = QStringView(replacement).split(QLatin1Char('\n'));
        if (oldLines.size() != newLines.size()) {
            emit notice(uiTr("请保留原有换行，以便字框继续与扫描页对齐"));
            return false;
        }
        int pos = 0, newPos = 0, spanIndex = 0, confidenceIndex = 0;
        QVariantList remaining;
        QMap<int,int> offsets;
        QVector<WordLayer::Span> spans;
        for (int n = 0; n < oldLines.size(); ++n) {
            const auto oldLine = oldLines.at(n), line = newLines.at(n);
            if (!oldLine.trimmed().isEmpty() && line.trimmed().isEmpty()) {
                emit notice(uiTr("每个文字行请至少保留一个字符"));
                return false;
            }
            int a = 0, b = 0;
            const int common = qMin(oldLine.size(), line.size());
            while (a < common && oldLine.at(a) == line.at(a)) ++a;
            while (a+b < common && oldLine.at(oldLine.size()-b-1) == line.at(line.size()-b-1)) ++b;
            const auto map = [&](int offset, bool end) {
                int k = qBound(0, offset - pos, int(oldLine.size()));
                if (k >= oldLine.size()-b && (k > a || (k == a && (end || a == 0)))) k += line.size()-oldLine.size();
                else if (k > a) k = a + qRound((k-a) * double(line.size()-b-a) / qMax(1, int(oldLine.size())-b-a));
                if (k > 0 && k < line.size() && line.at(k).isLowSurrogate()) ++k;
                return newPos + k;
            };
            while (confidenceIndex < layer.uncertain.size()) {
                auto mark = layer.uncertain[confidenceIndex].toList();
                if (mark.size()!=3) { ++confidenceIndex; continue; }
                const int first = mark[0].toInt(), last = mark[1].toInt();
                if (first >= pos+oldLine.size()) break;
                ++confidenceIndex;
                if (last <= pos+a || first >= pos+oldLine.size()-b) {
                    const int delta = newPos-pos + (last <= pos+a ? 0 : int(line.size()-oldLine.size()));
                    remaining.append(QVariant(QVariantList{first+delta,last+delta,mark[2]}));
                }
            }
            offsets.insert(pos, newPos);
            offsets.insert(int(pos+oldLine.size()), int(newPos+line.size()));
            const int first = spans.size();
            while (spanIndex < layer.spans.size() && layer.spans.at(spanIndex).start < pos + oldLine.size()) {
                auto span = layer.spans.at(spanIndex++);
                span.start = map(span.start, false);
                span.end = map(span.end, true);
                if (span.start < span.end) spans.append(span);
            }
            if (spans.size() > first) {
                spans[first].start = newPos;
                spans.last().end = int(newPos + line.size());
                for (int i = first + 1; i < spans.size(); ++i) {
                    auto &prev = spans[i-1];
                    if (prev.end > spans[i].start) prev.end = spans[i].start;
                    if (prev.end < spans[i].start && !QStringView(replacement).mid(prev.end, spans[i].start-prev.end).trimmed().isEmpty())
                        prev.end = spans[i].start;
                }
            }
            pos += oldLine.size()+1;
            newPos += line.size()+1;
        }
        spans.removeIf([](const WordLayer::Span &s) { return s.end <= s.start; });
        if (spans.isEmpty()) return false;
        layer.spans = std::move(spans);
        layer.uncertain = std::move(remaining);
        for (auto &v : layer.blocks) {
            auto data = v.toMap();
            for (const auto &key : {QStringLiteral("start"), QStringLiteral("end")})
                if (data.contains(key)) data[key] = offsets.value(data.value(key).toInt(), -1);
            v = data;
        }
    }
    layer.text = replacement;
    layer.corrected = true;
    if (layer.spans.isEmpty()) layer.uncertain.clear();
    if (!LibraryStore::storeOcr(m_bookId, m_ocrStamp, page, layer, before)) {
        emit notice(uiTr("校正未写入，请检查书库目录权限"));
        return false;
    }
    if (m_pdfSelPage == page) clearSelection();
    emit service->recognized(m_bookId, page, true, true);
    emit m_library->indexChanged();
    if (m_ocrSearchPending) { runSearch(); m_ocrSearchPending = false; }
    emit notice(uiTr("校正已保存，文字层和搜索索引已更新"));
    return true;
}

QImage ReaderEngine::ocrArea(int page, const QRectF &box)
{
    if (page < 0 || page >= m_totalPages || !box.isValid() || !QRectF(0,0,1,1).contains(box)) return {};
    const auto area = [&](QSize size) {
        return QTransform::fromScale(size.width(), size.height()).mapRect(box)
            .toAlignedRect().intersected(QRect(QPoint(), size));
    };
    QImage image;
    if (m_pdf) {
        const auto paper = m_pdf->pagePointSize(page).scaled(3200,3200,Qt::KeepAspectRatio).toSize();
        if (paper.isEmpty() || area(paper).isEmpty()) return {};
        if (m_nativePdf) return m_nativePdf->render(page, paper, 0, area(paper));
        image = m_pdf->render(page, paper);
    } else image = comicImage(page);
    const auto crop = area(image.size());
    return crop.isEmpty() ? QImage{} : image.copy(crop);
}

bool ReaderEngine::recognizeOcrBlock(int page, int index, const QString &mode)
{
    if (!ocrSupported() || !fixedLayout() || !ocrHere() || page != ocrPage() ||
        (mode != u"formula" && mode != u"table") || !m_library->ocrService()->supports(mode) ||
        m_ocrStamp != LibraryStore::ocrRevision(m_book->sourcePath)) return false;
    const auto layer = pageWords(page);
    if (index < 0 || index >= layer.blocks.size()) return false;
    const auto block = layer.blocks.at(index).toMap();
    const QRectF box(block.value(QStringLiteral("x")).toDouble(), block.value(QStringLiteral("y")).toDouble(),
                     block.value(QStringLiteral("w")).toDouble(), block.value(QStringLiteral("h")).toDouble());
    if (!box.isValid() || !QRectF(-.001,-.001,1.002,1.002).contains(box)) return false;
    // Include a narrow margin for fraction bars, superscripts and outer borders.
    auto image = ocrArea(page, box.adjusted(-.003,-.003,.003,.003).intersected(QRectF(0,0,1,1)));
    if (layer.rotation == 90 || layer.rotation == 180 || layer.rotation == 270)
        image = image.transformed(QTransform().rotate(-layer.rotation));
    return analyzeImage(image, mode);
}

bool ReaderEngine::recognizeSelection(const QString &mode)
{
    if (!ocrSupported() || !hasSelection()) return false;
    if (!mode.isEmpty() && ((mode != u"formula" && mode != u"table" && mode != u"unwarp" && mode != u"handwriting") ||
                            !m_library->ocrService()->supports(mode))) return false;
    QImage image;
    if (selectedIsPageArea()) {
        image = ocrArea(m_selFixedPage, m_selFixedRect);
    } else if (m_selIsImage && !fixedLayout() && m_selChapter >= 0 && m_selChapter < int(m_docs.size()) && m_docs[m_selChapter]) {
        auto *doc = m_docs[m_selChapter].get();
        const int a = qMin(m_selAnchor, m_selPos), b = qMax(m_selAnchor, m_selPos);
        for (auto block = doc->findBlock(a); block.isValid() && block.position() < b && image.isNull(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto part = it.fragment();
                if (!part.isValid() || part.position() >= b || part.position() + part.length() <= a || !part.charFormat().isImageFormat()) continue;
                const auto name = part.charFormat().toImageFormat().name();
                image = doc->resource(QTextDocument::ImageResource, QUrl(name)).value<QImage>();
                if (image.isNull()) image.loadFromData(m_book->resources.value(QUrl(name).fileName()));
                if (!image.isNull()) break;
            }
        }
    }
    return analyzeImage(image, mode);
}

bool ReaderEngine::analyzeImage(const QImage &image, const QString &mode)
{
    if (image.isNull()) { emit notice(uiTr("无法取得图像，请重新选择")); return false; }
    m_ocrRequest = QUuid::createUuid().toString(QUuid::Id128);
    m_ocrMode = mode;
    return m_library->ocrService()->image(m_bookId, m_ocrRequest, image, mode);
}
} // namespace mread
