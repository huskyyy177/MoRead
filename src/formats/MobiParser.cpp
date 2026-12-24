#include "../core/BookData.h"
#include "../core/BookLoader.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QRegularExpression>
#include <QTextDocument>
#include <QVector>

namespace mread {

namespace {

QByteArray palmdocDecompress(const QByteArray &in)
{
    QByteArray out;
    out.reserve(in.size() * 2);
    const auto *src = reinterpret_cast<const unsigned char *>(in.constData());
    const int n = in.size();
    int i = 0;
    while (i < n) {
        const unsigned char c = src[i++];
        if (c >= 1 && c <= 8) {
            const int count = qMin<int>(c, n - i);
            out.append(in.constData() + i, count);
            i += count;
        } else if (c < 0x80) {
            out.append(static_cast<char>(c));
        } else if (c >= 0xC0) {
            out.append(static_cast<char>(' '));
            out.append(static_cast<char>(c ^ 0x80));
        } else {
            if (i >= n)
                break;
            const unsigned char c2 = src[i++];
            const int pair = (static_cast<int>(c) << 8) | c2;
            const int dist = (pair >> 3) & 0x07FF;
            const int len = (pair & 0x07) + 3;
            if (dist == 0 || dist > out.size())
                continue;
            for (int k = 0; k < len; ++k) {
                const char ch = out.at(out.size() - dist);
                out.append(ch);
            }
        }
    }
    return out;
}

int trailingEntrySize(const QByteArray &data, int effectiveSize)
{
    int num = 0;
    int i = 0;
    for (; i < 4; ++i) {
        const int idx = effectiveSize - 1 - i;
        if (idx < 0)
            return effectiveSize;
        const unsigned char v = static_cast<unsigned char>(data.at(idx));
        num |= static_cast<int>(v & 0x7F) << (7 * i);
        if (v & 0x80)
            return num + i + 1;
    }
    return num + 4;
}

int trailingSizeOfRecord(const QByteArray &raw, quint16 flags)
{
    int total = 0;
    quint16 f = flags;
    while (f) {
        if (f & 1) {
            const int remain = raw.size() - total;
            if (remain <= 0)
                break;
            const int add = trailingEntrySize(raw, remain);
            total += add;
            if (total >= raw.size())
                return raw.size();
        }
        f >>= 1;
    }
    return total;
}

QString cleanMobiHtml(const QString &rawIn, const QHash<int, QString> &imgUrlByRecord,
                      const QString &pageBreakMarker)
{
    QString s = rawIn;
    // Remove guide / toc blocks.
    static const QRegularExpression guideRe(
        QStringLiteral("<(guide|toc)\\b[^>]*>.*?</\\1\\s*>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    s.remove(guideRe);
    static const QRegularExpression refRe(QStringLiteral("<reference\\b[^>]*/?>"), QRegularExpression::CaseInsensitiveOption);
    s.remove(refRe);

    // Page breaks.
    static const QRegularExpression pbRe(QStringLiteral("<mbp:pagebreak\\b[^>]*/?>"), QRegularExpression::CaseInsensitiveOption);
    s.replace(pbRe, QStringLiteral("<p>%1</p>").arg(pageBreakMarker));
    static const QRegularExpression otherMbpRe(QStringLiteral("</?mbp:[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    s.remove(otherMbpRe);

    // Images: recindex -> resource URL.
    static const QRegularExpression imgRe(QStringLiteral("<img\\b([^>]*)>"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression recRe(QStringLiteral("\\brecindex\\s*=\\s*[\"']?0*([0-9]+)[\"']?"),
                                          QRegularExpression::CaseInsensitiveOption);
    QString out;
    qsizetype last = 0;
    auto it = imgRe.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        out += QStringView(s).mid(last, m.capturedStart() - last);
        const auto rm = recRe.match(m.captured(1));
        if (rm.hasMatch()) {
            const int rec = rm.captured(1).toInt();
            const QString url = imgUrlByRecord.value(rec);
            if (!url.isEmpty())
                out += QStringLiteral("<img src=\"mobiimg_%1\" />").arg(rec);
        }
        last = m.capturedEnd();
    }
    out += QStringView(s).mid(last);
    s = out;

    // Unwrap old formatting / link tags that confuse strict XML parsing.
    static const QRegularExpression linkOpen(QStringLiteral("<a\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression linkClose(QStringLiteral("</a\\s*>"), QRegularExpression::CaseInsensitiveOption);
    s.remove(linkOpen);
    s.remove(linkClose);
    static const QRegularExpression fontOpen(QStringLiteral("<font\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression fontClose(QStringLiteral("</font\\s*>"), QRegularExpression::CaseInsensitiveOption);
    s.remove(fontOpen);
    s.remove(fontClose);
    // Remove frameset-ish tags.
    static const QRegularExpression badRe(QStringLiteral("</?(?:html|body|head)\\b[^>]*>"),
                                          QRegularExpression::CaseInsensitiveOption);
    // Keep them actually; strict parser handles them. No-op intentionally.
    Q_UNUSED(badRe);
    return s;
}

QString extractHeadingTitle(const QString &html, QString *firstHeading = nullptr)
{
    static const QRegularExpression hRe(QStringLiteral("<h([1-3])[^>]*>(.*?)</h\\1>"),
                                        QRegularExpression::CaseInsensitiveOption
                                            | QRegularExpression::DotMatchesEverythingOption);
    const auto m = hRe.match(html);
    if (!m.hasMatch())
        return QString();
    const QString t = collapseWhitespace(stripHtml(m.captured(0)));
    if (firstHeading)
        *firstHeading = t;
    return t;
}

void addChapterAndToc(BookData &book, const QString &title, const QString &html, int blocks, int *wordEstimate)
{
    if (collapseWhitespace(stripHtml(html)).isEmpty() && !html.contains(QStringLiteral("<img")))
        return;
    Chapter ch;
    ch.id = QStringLiteral("mobi-%1").arg(book.chapters.size() + 1);
    ch.title = title.trimmed().isEmpty() ? QStringLiteral("第 %1 章").arg(book.chapters.size() + 1) : title.trimmed();
    if (ch.title.size() > 48)
        ch.title = ch.title.left(46) + QStringLiteral("…");
    ch.html = html;
    ch.blockCount = blocks;
    book.chapters.append(ch);
    TocEntry e;
    e.title = ch.title;
    e.chapter = book.chapters.size() - 1;
    book.toc.append(e);
    if (wordEstimate)
        *wordEstimate += estimateWordCount(stripHtml(html));
}

QString fallbackSegmentHtml(const QString &rawSegment, const QHash<int, QString> &urlByRecIndex)
{
    QTextDocument doc;
    doc.setHtml(QStringLiteral("<html><body>") + rawSegment + QStringLiteral("</body></html>"));
    if (collapseWhitespace(doc.toPlainText()).isEmpty() && !rawSegment.contains(QStringLiteral("<img")))
        return QString();
    QString html = doc.toHtml();
    static const QRegularExpression refRe(QStringLiteral("mobiimg_(\\d+)"));
    QString out;
    qsizetype last = 0;
    auto it = refRe.globalMatch(html);
    while (it.hasNext()) {
        const auto m = it.next();
        out += QStringView(html).mid(last, m.capturedStart() - last);
        const QString url = urlByRecIndex.value(m.captured(1).toInt());
        out += url.isEmpty() ? QString() : url;
        last = m.capturedEnd();
    }
    out += QStringView(html).mid(last);
    return out;
}

} // namespace

BookData parseMobi(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw BookLoadError(QStringLiteral("无法打开 MOBI 文件"));
    const QByteArray header = f.peek(86);
    if (header.size() == 86 && header.mid(60, 8) == "BOOKMOBI") {
        const qint64 first = readBe32(header.constData() + 78);
        if (first < 78 || first > f.size() - 40 || !f.seek(first))
            throw BookLoadError(QStringLiteral("Kindle 文件头偏移无效"));
        const QByteArray meta = f.read(40);
        if (meta.size() != 40) throw BookLoadError(QStringLiteral("Kindle 文件头不完整"));
        if (readBe16(meta.constData() + 12) != 0)
            throw BookLoadError(QStringLiteral("不支持带 DRM 的 Kindle 电子书"));
        if (readBe16(meta.constData()) == 17480 || readBe32(meta.constData() + 36) == 8
            || readBe32(meta.constData() + 24) == 248) {
            f.close();
            return parseKindleParts(path);
        }
        f.seek(0);
    }
    const QByteArray data = f.readAll();
    if (data.size() < 90)
        throw BookLoadError(QStringLiteral("MOBI 文件过小或已损坏"));

    const char *base = data.constData();
    const quint16 numRecords = readBe16(base + 76);
    if (numRecords < 1 || 78 + int(numRecords) * 8 > data.size())
        throw BookLoadError(QStringLiteral("MOBI 文件记录表损坏"));

    QVector<quint32> offsets;
    offsets.reserve(numRecords + 1);
    for (int i = 0; i < numRecords; ++i)
        offsets.append(readBe32(base + 78 + i * 8));
    offsets.append(static_cast<quint32>(data.size()));
    for (int i = 0; i < numRecords; ++i) {
        if (offsets[i] > offsets[i + 1] || offsets[i + 1] > static_cast<quint32>(data.size()))
            throw BookLoadError(QStringLiteral("MOBI 文件记录偏移无效"));
    }
    auto record = [&](int i) -> QByteArray {
        if (i < 0 || i + 1 >= offsets.size())
            return QByteArray();
        return data.mid(offsets[i], offsets[i + 1] - offsets[i]);
    };

    const QByteArray rec0 = record(0);
    if (rec0.size() < 16)
        throw BookLoadError(QStringLiteral("MOBI 文件头不完整"));

    const quint16 compression = readBe16(rec0.constData());
    const quint32 textLength = readBe32(rec0.constData() + 4);
    const quint16 textRecords = readBe16(rec0.constData() + 8);
    const quint16 encryption = readBe16(rec0.constData() + 12);
    if (encryption != 0)
        throw BookLoadError(QStringLiteral("该 Kindle/MOBI 文件带有 DRM 加密，无法读取。"));
    if (textRecords < 1 || textRecords >= numRecords)
        throw BookLoadError(QStringLiteral("MOBI 文件没有有效的文本记录"));
    if (compression == 17480) return parseKindleParts(path);

    BookData book;
    book.format = BookFormat::Mobi;
    book.sourcePath = path;
    book.title = QFileInfo(path).completeBaseName();

    bool hasMobiHeader = rec0.size() >= 40 && rec0.mid(16, 4) == "MOBI";
    quint32 formatVersion = 0;
    quint32 codepage = 1252;
    quint32 firstImageIndex = 0xFFFFFFFFu;
    quint16 extraFlags = 0;
    QHash<quint32, QByteArray> exth;
    QList<QString> exthAuthors;

    if (hasMobiHeader) {
        const quint32 headerLen = readBe32(rec0.constData() + 20);
        const quint32 mobiType = readBe32(rec0.constData() + 24);
        codepage = readBe32(rec0.constData() + 28);
        formatVersion = readBe32(rec0.constData() + 36);
        if (formatVersion == 8 || mobiType == 248) return parseKindleParts(path);
        // Full title.
        if (rec0.size() >= 0x5C) {
            const quint32 toff = readBe32(rec0.constData() + 0x54);
            const quint32 tlen = readBe32(rec0.constData() + 0x58);
            if (quint64(toff) + tlen <= static_cast<quint32>(rec0.size()) && tlen > 0) {
                const QByteArray tbytes = rec0.mid(toff, tlen);
                const QString t = codepage == 65001 ? QString::fromUtf8(tbytes) : decodeCp1252(tbytes);
                if (!t.trimmed().isEmpty())
                    book.title = t.trimmed();
            }
        }
        if (rec0.size() >= 0x6C + 4)
            firstImageIndex = readBe32(rec0.constData() + 0x6C);
        if (rec0.size() >= 0xF4 && headerLen + 16 >= 0xF4)
            extraFlags = readBe16(rec0.constData() + 0xF2);
        const quint32 exthFlags = rec0.size() >= 0x84 ? readBe32(rec0.constData() + 0x80) : 0;
        const quint64 exthOff = 16ULL + headerLen;
        if ((exthFlags & 0x40) && exthOff + 12 <= static_cast<quint32>(rec0.size())
            && rec0.mid(exthOff, 4) == "EXTH") {
            const quint32 count = readBe32(rec0.constData() + exthOff + 8);
            quint32 pos = exthOff + 12;
            for (quint32 i = 0; i < count && pos + 8 <= static_cast<quint32>(rec0.size()); ++i) {
                const quint32 type = readBe32(rec0.constData() + pos);
                const quint32 len = readBe32(rec0.constData() + pos + 4);
                if (len < 8 || quint64(pos) + len > static_cast<quint32>(rec0.size()))
                    break;
                const QByteArray val = rec0.mid(pos + 8, len - 8);
                if (type == 100) {
                    const QString a = (codepage == 65001 ? QString::fromUtf8(val) : decodeCp1252(val)).trimmed();
                    if (!a.isEmpty())
                        exthAuthors.append(a);
                }
                exth.insert(type, val);
                pos += len;
            }
        }
    } else {
        book.title = decodeCp1252(data.left(32)).trimmed();
    }

    auto exthString = [&](quint32 type) -> QString {
        if (!exth.contains(type))
            return QString();
        const QByteArray &v = exth[type];
        return (codepage == 65001 ? QString::fromUtf8(v) : decodeCp1252(v)).trimmed();
    };
    auto exthNumber = [&](quint32 type, qint64 def) -> qint64 {
        if (!exth.contains(type))
            return def;
        const QByteArray &v = exth[type];
        if (v.size() >= 4)
            return readBe32(v.constData() + v.size() - 4);
        return def;
    };

    if (book.title.trimmed().isEmpty() || book.title.trimmed() == QFileInfo(path).completeBaseName()) {
        const QString updated = exthString(503);
        if (!updated.isEmpty())
            book.title = updated;
    }
    if (!exthAuthors.isEmpty())
        book.author = exthAuthors.join(QStringLiteral(" / "));
    else if (hasMobiHeader && firstImageIndex != 0xFFFFFFFFu) {
        // no author metadata
    }
    book.description = htmlToPlainText(exthString(103)).left(600);
    book.publisher = exthString(101);
    book.isbn = exthString(104);
    if (book.author.isEmpty())
        book.author = QStringLiteral("佚名");

    // 2. Decompress the text records.
    QByteArray textBytes;
    textBytes.reserve(static_cast<int>(qMin<quint32>(textLength, 64 * 1024 * 1024)));
    for (int i = 1; i <= textRecords && i < numRecords; ++i) {
        QByteArray raw = record(i);
        if (raw.isEmpty())
            continue;
        if (extraFlags != 0) {
            const int trailing = trailingSizeOfRecord(raw, extraFlags);
            if (trailing > 0)
                raw.chop(trailing);
        }
        QByteArray plain;
        if (compression == 1)
            plain = raw;
        else if (compression == 2)
            plain = palmdocDecompress(raw);
        else
            throw BookLoadError(QStringLiteral("不支持的 MOBI 压缩方式（%1）").arg(compression));
        textBytes += plain;
        if (textBytes.size() >= static_cast<qsizetype>(textLength) && textLength > 0) {
            textBytes.truncate(static_cast<qsizetype>(textLength));
            break;
        }
    }
    if (textBytes.isEmpty())
        throw BookLoadError(QStringLiteral("MOBI 文件正文为空"));

    const QString rawHtml = codepage == 65001 ? QString::fromUtf8(textBytes) : decodeCp1252(textBytes);

    // 3. Extract image records.
    ResourcePool pool(book);
    QHash<int, QString> urlByRecIndex; // recindex (1-based) -> URL
    if (firstImageIndex != 0xFFFFFFFFu && firstImageIndex > textRecords && firstImageIndex < numRecords) {
        int imagesFound = 0;
        for (int r = static_cast<int>(firstImageIndex); r < numRecords && imagesFound < 400; ++r) {
            const QByteArray rec = record(r);
            if (rec.size() < 16)
                continue;
            const QByteArray prefix = rec.left(16);
            Q_UNUSED(prefix);
            QImageReader reader;
            QBuffer buf;
            buf.setData(rec);
            buf.open(QIODevice::ReadOnly);
            reader.setDevice(&buf);
            if (!reader.canRead())
                continue;
            const QString url = pool.addImage(rec);
            if (url.isEmpty())
                continue;
            const int recIndex = r - static_cast<int>(firstImageIndex) + 1;
            urlByRecIndex.insert(recIndex, url);
            ++imagesFound;
        }
        const qint64 coverOffset = exthNumber(201, -1);
        const qint64 thumbOffset = exthNumber(202, -1);
        qint64 useOffset = coverOffset >= 0 ? coverOffset : thumbOffset;
        if (useOffset >= 0) {
            const QString url = urlByRecIndex.value(static_cast<int>(useOffset) + 1);
            if (!url.isEmpty()) {
                const QString key = url.section(QLatin1Char('/'), -1);
                book.cover = book.resources.value(key);
            }
        }
        if (book.cover.isEmpty() && !urlByRecIndex.isEmpty()) {
            const QString url = urlByRecIndex.value(1);
            const QString key = url.section(QLatin1Char('/'), -1);
            book.cover = book.resources.value(key);
        }
    }

    // 4. Clean HTML and convert.
    const QString sentinel = QStringLiteral("MOREADPAGEBREAKSENTINEL");
    QString cleaned = cleanMobiHtml(rawHtml, urlByRecIndex, sentinel);

    HtmlConvertOptions opts;
    opts.baseDir = QString();
    opts.imageResolver = [&urlByRecIndex](const QString &resolved) -> QString {
        // Images were rewritten to "mobiimg_<recindex>".
        if (resolved.startsWith(QStringLiteral("mobiimg_"))) {
            bool ok = false;
            const int idx = resolved.mid(8).toInt(&ok);
            if (ok)
                return urlByRecIndex.value(idx);
        }
        return QString();
    };
    HtmlConvertResult res = convertXhtml(cleaned, opts);

    int wordEstimate = 0;
    const QString breakRegex = QStringLiteral("<p[^>]*>\\s*%1\\s*</p>").arg(QRegularExpression::escape(sentinel));

    if (res.ok && !res.html.trimmed().isEmpty()) {
        QStringList segments = res.html.split(QRegularExpression(breakRegex), Qt::SkipEmptyParts);
        // Keep track of the sentinel block count offsets for anchors is unnecessary (no MOBI TOC).
        QList<QPair<QString, QString>> chParts; // title, html
        if (segments.size() > 1) {
            for (const QString &seg : segments) {
                const QString s = seg.trimmed();
                if (s.isEmpty())
                    continue;
                QString title = extractHeadingTitle(s);
                chParts.append({title, s});
            }
        } else {
            const QString whole = res.html.trimmed();
            // Try splitting by <h1>, else <h2>.
            QString splitTag;
            for (const QString &h : {QStringLiteral("h1"), QStringLiteral("h2")}) {
                const QRegularExpression re(QStringLiteral("<%1[^>]*>").arg(h), QRegularExpression::CaseInsensitiveOption);
                int count = 0;
                auto it = re.globalMatch(whole);
                while (it.hasNext()) {
                    it.next();
                    ++count;
                }
                if (count >= 2) {
                    splitTag = h;
                    break;
                }
            }
            if (!splitTag.isEmpty()) {
                const QRegularExpression re(QStringLiteral("<%1[^>]*>").arg(splitTag), QRegularExpression::CaseInsensitiveOption);
                QList<qsizetype> positions;
                auto it = re.globalMatch(whole);
                while (it.hasNext())
                    positions.append(it.next().capturedStart());
                if (positions.first() > 0) {
                    const QString pre = whole.left(positions.first()).trimmed();
                    if (!collapseWhitespace(stripHtml(pre)).isEmpty())
                        chParts.append({QString(), pre});
                }
                for (int i = 0; i < positions.size(); ++i) {
                    const qsizetype start = positions.at(i);
                    const qsizetype end = (i + 1 < positions.size()) ? positions.at(i + 1) : whole.size();
                    const QString seg = whole.mid(start, end - start).trimmed();
                    chParts.append({extractHeadingTitle(seg), seg});
                }
            } else {
                chParts.append({QString(), whole});
            }
        }
        for (const auto &p : chParts) {
            // Estimate block count from top-level tags.
            int blocks = 0;
            static const QRegularExpression blockRe(QStringLiteral("</(?:p|h[1-4]|td|th)>|<table\\b"),
                                                    QRegularExpression::CaseInsensitiveOption);
            auto bit = blockRe.globalMatch(p.second);
            while (bit.hasNext()) {
                bit.next();
                ++blocks;
            }
            addChapterAndToc(book, p.first, p.second, qMax(1, blocks), &wordEstimate);
        }
    }

    if (book.chapters.isEmpty()) {
        // Fallback: tolerant parser via QTextDocument on pagebreak-split raw HTML.
        static const QRegularExpression pbRe2(QStringLiteral("<p>\\s*%1\\s*</p>").arg(QRegularExpression::escape(sentinel)));
        QStringList rawSegments = cleaned.split(pbRe2, Qt::SkipEmptyParts);
        if (rawSegments.size() <= 1) {
            static const QRegularExpression rawPb(QStringLiteral("<mbp:pagebreak\\b[^>]*/?>"), QRegularExpression::CaseInsensitiveOption);
            rawSegments = rawHtml.split(rawPb, Qt::SkipEmptyParts);
        }
        for (const QString &seg : rawSegments) {
            const QString html = fallbackSegmentHtml(seg, urlByRecIndex);
            if (html.isEmpty())
                continue;
            QString title = extractHeadingTitle(html);
            addChapterAndToc(book, title, html, html.count(QStringLiteral("</p>")), &wordEstimate);
        }
    }

    if (book.chapters.isEmpty()) {
        // Last resort: strip tags from raw HTML and present as plain paragraphs.
        QString plain = stripHtml(rawHtml);
        if (collapseWhitespace(plain).isEmpty())
            throw BookLoadError(QStringLiteral("MOBI 文件中没有找到可读正文"));
        QString html;
        int blocks = 0;
        const QStringList lines = plain.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &l : lines) {
            const QString t = collapseWhitespace(l);
            if (t.isEmpty())
                continue;
            html += QStringLiteral("<p>") + escapeHtml(t) + QStringLiteral("</p>\n");
            ++blocks;
        }
        addChapterAndToc(book, book.title, html, blocks, &wordEstimate);
    }

    if (book.toc.isEmpty()) {
        for (int i = 0; i < book.chapters.size(); ++i) {
            TocEntry e;
            e.title = book.chapters.at(i).title;
            e.chapter = i;
            book.toc.append(e);
        }
    }
    book.wordCount = wordEstimate;
    return book;
}

} // namespace mread
