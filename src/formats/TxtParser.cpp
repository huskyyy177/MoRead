#include "core/UiText.h"
#include "../core/BookData.h"
#include "../core/BookLoader.h"
#include "../core/TextUtils.h"

#include <QFile>
#include <QDateTime>
#include <QStringDecoder>
#include <QFileInfo>
#include <QRegularExpression>

namespace mread {

namespace {

bool isHeadingLine(const QString &trimmed)
{
    if (trimmed.isEmpty() || trimmed.size() > 64)
        return false;
    static const QRegularExpression re1(
        QStringLiteral("^第[〇零一二两三四五六七八九十百千万０-９0-9]{1,8}[章回卷部篇集节]"
                       "(?:[\\s　:：·\\-—、.].{0,48}|[^。！？；，,;!?\\s]{1,20})?$"));
    static const QRegularExpression re2(
        QStringLiteral("^(?:序章|序言|序|楔子|引子|引言|前言|后记|尾声|终章|尾章|番外[〇零一二两三四五六七八九十0-9]*)(?:[\\s　:：·\\-—、.].{0,26})?$"));
    static const QRegularExpression re3(
        QStringLiteral("^(?:Chapter|Part|Book)\\s+(?:[0-9]{1,5}|[IVXLCDM]{1,8})(?:[\\s.:：\\-—].{0,48})?$"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression re4(
        QStringLiteral("^(?:卷|部|篇)[〇零一二两三四五六七八九十百千万0-9]{1,8}(?:[\\s　:：·\\-—、.].{0,26})?$"));
    if (!(re1.match(trimmed).hasMatch() || re2.match(trimmed).hasMatch() || re3.match(trimmed).hasMatch()
          || re4.match(trimmed).hasMatch()))
        return false;
    // Headings should not look like full sentences.
    static const QRegularExpression sentenceEnd(QStringLiteral("[。！？；，,;]$"));
    return !sentenceEnd.match(trimmed).hasMatch();
}

bool endsSentence(const QString &line)
{
    if (line.isEmpty())
        return true;
    static const QRegularExpression re(QStringLiteral("[。！？!?…\\.\"”’」』）)\\]]$"));
    return re.match(line).hasMatch();
}

bool startsLowerAscii(const QString &line)
{
    return !line.isEmpty() && line.at(0) >= QLatin1Char('a') && line.at(0) <= QLatin1Char('z');
}

bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF);
}

struct Segment {
    QString title;
    QStringList lines;
    bool separateTitle = false;
};

QString buildChapterHtml(const QStringList &bodyLines, int *blockCount)
{
    QString html;
    int blocks = 0;
    QString para;
    auto flushPara = [&] {
        const QString t = para.trimmed();
        if (!t.isEmpty()) {
            html += QStringLiteral("<p>") + escapeHtml(t) + QStringLiteral("</p>\n");
            ++blocks;
        }
        para.clear();
    };
    for (const QString &rawLine : bodyLines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()) {
            flushPara();
            continue;
        }
        if (para.isEmpty()) {
            para = line;
            continue;
        }
        // Heuristic: merge soft-wrapped lines of long paragraphs (mostly Latin text),
        // keep normal one-paragraph-per-line Chinese TXT intact.
        const bool prevWrapped = !endsSentence(para) && (para.size() > 34 || startsLowerAscii(line));
        if (prevWrapped) {
            if (!(isCjkChar(para.back()) || isCjkChar(line.front())))
                para += QLatin1Char(' ');
            para += line;
        } else {
            flushPara();
            para = line;
        }
    }
    flushPara();
    if (blockCount)
        *blockCount = blocks;
    return html;
}

} // namespace

namespace {
int unitSize(const QString &encoding)
{
    if (encoding.startsWith(QStringLiteral("UTF-16"))) return 2;
    if (encoding.startsWith(QStringLiteral("UTF-32"))) return 4;
    return 1;
}

// A page slice may start at arbitrary byte offsets. Make the boundary safe
// for the detected encoding even when a whole chapter has no line breaks.
int safeSlice(const QByteArray &block, int limit, const QString &encoding)
{
    const int unit = unitSize(encoding);
    int end = qMin(int(block.size()), limit);
    if (end == block.size()) return end;
    end -= end % unit;
    const bool be = encoding.endsWith(QStringLiteral("BE"));
    auto code = [&](int pos) {
        uint result = 0;
        for (int i = 0; i < unit; ++i)
            result = (result << 8) | uchar(block.at(pos + (be ? i : unit - i - 1)));
        return result;
    };
    for (int i = end - unit; i >= end * 3 / 4; i -= unit)
        if (code(i) == 10) return i + unit;
    if (unit == 2 && QChar::isHighSurrogate(code(end - 2))) return end - 2;
    if (unit == 1 && encoding == QStringLiteral("UTF-8")) {
        int p = end;
        while (p > end - 4 && (uchar(block.at(p)) & 0xC0) == 0x80) --p;
        if (p > end - 4) return p;
    }
    if (encoding == QStringLiteral("GB18030")) {
        int pos = 0;
        while (pos < end) {
            const auto c = uchar(block.at(pos));
            const auto next = uchar(block.at(pos + 1));
            const int size = c < 0x81 ? 1 : (next >= 0x30 && next <= 0x39 ? 4 : 2);
            if (pos + size > end) break;
            pos += size;
        }
        return pos;
    }
    return end;
}
QString decodedSlice(const QByteArray &bytes, const QString &enc)
{
    if (enc == QStringLiteral("GB18030") || enc == QStringLiteral("System")) return decodeText(bytes);
    const auto codec = QStringConverter::encodingForName(enc.toLatin1().constData());
    if (!codec) return decodeText(bytes);
    QStringDecoder decoder(*codec, QStringConverter::Flag::Stateless);
    return decoder.decode(bytes);
}
} // namespace

BookData openTextStream(const QString &path, int sliceBytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw BookLoadError(uiTr("无法打开长文本"));
    BookData book;
    book.format = BookFormat::Txt;
    book.title = QFileInfo(path).completeBaseName();
    book.sourcePath = path;
    book.streamSize = file.size();
    book.streamModified = QFileInfo(file).lastModified().toMSecsSinceEpoch();
    const auto sample = file.peek(65540);
    auto probe = sample.left(qMin(65536, int(sample.size())));
    if (probe.size() < sample.size() && !probe.contains('\0')) {
        const auto end = safeSlice(sample, 65536, QStringLiteral("UTF-8"));
        probe.truncate(end);
    }
    decodeText(probe, &book.streamEncoding);
    sliceBytes = qBound(128, sliceBytes, 256 * 1024);
    // Retain offsets only. A 2 GB text does not create 2 GB of QStrings,
    // a line list, a full HTML copy and a document for every chapter.
    qint64 from = 0;
    bool content = false;
    QString currentHeading;
    while (from < book.streamSize) {
        if (!file.seek(from)) throw BookLoadError(uiTr("无法定位长文本区段"));
        QByteArray bytes = file.read(sliceBytes + 4);
        const int length = safeSlice(bytes, sliceBytes, book.streamEncoding);
        if (length <= 0) throw BookLoadError(uiTr("文本源文件在读取时发生变化"));
        bytes.truncate(length);
        QString title;
        const auto head = normalizeNewlines(decodedSlice(bytes.left(2048), book.streamEncoding));
        for (const auto &line : head.split(QLatin1Char('\n'))) {
            const auto trimmed = line.trimmed();
            if (trimmed.isEmpty()) continue;
            content = true;
            if (isHeadingLine(trimmed)) title = trimmed;
            break;
        }
        if (!content && !bytes.trimmed().isEmpty()) content = true;
        Chapter c;
        c.fileOffset = from;
        c.byteCount = length;
        c.id = QStringLiteral("range-%1").arg(from);
        if (!title.isEmpty()) currentHeading = title;
        c.title = title.isEmpty() ? uiTr("%1 · 第 %2 节").arg(currentHeading.isEmpty() ? book.title : currentHeading)
                                  .arg(book.chapters.size() + 1) : title;
        if (book.chapters.size() < 4000 || !title.isEmpty()) {
            TocEntry toc;
            toc.chapter = int(book.chapters.size());
            toc.title = c.title;
            book.toc.append(toc);
        }
        book.chapters.append(std::move(c));
        from += length;
    }
    if (!content || book.chapters.isEmpty()) throw BookLoadError(uiTr("文本中没有可阅读的内容"));
    return book;
}

QString chapterHtml(const BookData &book, int chapter)
{
    if (chapter < 0 || chapter >= book.chapters.size()) return {};
    const auto &c = book.chapters.at(chapter);
    if (c.fileOffset < 0) return c.html;
    if (book.streamedHtml) {
        const QFileInfo info(book.sourcePath);
        if (info.size() != book.streamSize || info.lastModified().toMSecsSinceEpoch() != book.streamModified) return {};
        return book.streamedHtml(chapter);
    }
    QFile file(book.sourcePath);
    const QFileInfo info(file);
    if (info.size() != book.streamSize || info.lastModified().toMSecsSinceEpoch() != book.streamModified ||
        !file.open(QIODevice::ReadOnly) || !file.seek(c.fileOffset)) return {};
    const auto raw = file.read(c.byteCount);
    if (raw.size() != c.byteCount) return {};
    const auto body = normalizeNewlines(decodedSlice(raw, book.streamEncoding));
    QStringList lines = body.split(QLatin1Char('\n'));
    const auto html = buildChapterHtml(lines, nullptr);
    return html.isEmpty() ? QStringLiteral("<p>&nbsp;</p>") : html;
}

BookData parseTxt(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw BookLoadError(uiTr("无法打开 TXT 文件"));
    if (f.size() > 4 * 1024 * 1024) return openTextStream(path);
    QString text = normalizeNewlines(decodeText(f.readAll()));
    if (f.error() != QFileDevice::NoError)
        throw BookLoadError(uiTr("无法完整读取 TXT 文件"));
    if (text.trimmed().isEmpty())
        throw BookLoadError(uiTr("TXT 文件内容为空"));

    BookData book;
    book.format = BookFormat::Txt;
    book.sourcePath = path;
    book.title = QFileInfo(path).completeBaseName();

    QStringList lines = text.split(QLatin1Char('\n'));
    text.clear();

    // Extract common metadata headers from the first few non-empty lines.
    int inspected = 0;
    static const QRegularExpression titleRe(QStringLiteral("^(?:书名|标题|Title)\\s*[:：]\\s*(.+)$"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression authorRe(QStringLiteral("^(?:作者|Author)\\s*[:：]\\s*(.+)$"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression inlineAuthorRe(QStringLiteral("^(.*?)\\s*作者\\s*[:：]\\s*(.+)$"));
    for (int i = 0; i < lines.size() && inspected < 6; ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty())
            continue;
        ++inspected;
        // Header fields end with the first line of content. A character
        // speaking in the body (e.g. "作者：…") must not disappear.
        if (t.size() > 240)
            break;
        const auto tm = titleRe.match(t);
        const auto am = authorRe.match(t);
        const auto im = inlineAuthorRe.match(t);
        if (im.hasMatch() && !im.captured(1).trimmed().isEmpty() && book.author.isEmpty() && inspected == 1) {
            QString title = im.captured(1).trimmed();
            const auto inner = titleRe.match(title);
            if (inner.hasMatch())
                title = inner.captured(1).trimmed();
            title.remove(QRegularExpression(QStringLiteral("^《|》$")));
            book.author = im.captured(2).trimmed();
            if (!title.isEmpty())
                book.title = title;
            lines[i].clear();
        } else if (tm.hasMatch()) {
            QString title = tm.captured(1).trimmed();
            if (title.startsWith(QChar(u'《')) && title.endsWith(QChar(u'》')))
                title = title.mid(1, title.size() - 2);
            if (!title.isEmpty())
                book.title = title;
            lines[i].clear();
        } else if (am.hasMatch()) {
            QString author = am.captured(1).trimmed();
            author.remove(QRegularExpression(QStringLiteral("\\s*[（(].*?[）)]\\s*$")));
            book.author = author;
            lines[i].clear();
        } else {
            break;
        }
    }
    if (book.author.isEmpty())
        book.author = QStringLiteral("佚名");

    // Find chapter headings.
    QList<int> headingIdx;
    for (int i = 0; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (isHeadingLine(t))
            headingIdx.append(i);
    }

    QList<Segment> segments;
    if (!headingIdx.isEmpty()) {
        if (headingIdx.first() > 0) {
            QStringList pre = lines.mid(0, headingIdx.first());
            bool any = false;
            for (const QString &l : pre) {
                if (!l.trimmed().isEmpty()) {
                    any = true;
                    break;
                }
            }
            if (any)
                segments.append({QStringLiteral("卷首"), pre});
        }
        for (int k = 0; k < headingIdx.size(); ++k) {
            const int start = headingIdx.at(k);
            const int end = k + 1 < headingIdx.size() ? headingIdx.at(k + 1) : lines.size();
            segments.append({lines.at(start).trimmed(), lines.mid(start + 1, end - start - 1), true});
        }
    } else {
        // No explicit chapters: chunk by paragraph boundaries.
        const int kChunk = 4200;
        Segment cur{QStringLiteral("第 1 节"), {}};
        int count = 0;
        for (const QString &l : lines) {
            cur.lines.append(l);
            count += l.size() + 1;
            if (count >= kChunk && (l.trimmed().isEmpty() || endsSentence(l.trimmed()))) {
                segments.append(cur);
                cur = {QStringLiteral("第 %1 节").arg(segments.size() + 1), {}};
                count = 0;
            }
        }
        if (!cur.lines.isEmpty())
            segments.append(cur);
    }

    int chapterNo = 0;
    int totalWords = 0;
    for (const Segment &seg : segments) {
        int blocks = 0;
        QString html = buildChapterHtml(seg.lines, &blocks);
        if (html.isEmpty()) {
            if (!seg.separateTitle)
                continue;
            html = QStringLiteral("<h2>") + escapeHtml(seg.title) + QStringLiteral("</h2>");
        }
        ++chapterNo;
        Chapter ch;
        ch.id = QStringLiteral("txt-%1").arg(chapterNo);
        ch.title = seg.title.isEmpty() ? QStringLiteral("第 %1 节").arg(chapterNo) : seg.title;
        ch.html = html;
        ch.blockCount = qMax(1, blocks);
        ch.separateTitle = seg.separateTitle && blocks > 0;
        totalWords += estimateWordCount(stripHtml(html));

        book.chapters.append(ch);
    }

    // Split any chapter that is extremely long (e.g., a TXT with only one heading).
    QList<Chapter> finalChapters;
    for (const Chapter &ch : std::as_const(book.chapters)) {
        const int plainLen = stripHtml(ch.html).size();
        if (plainLen <= 9000) {
            finalChapters.append(ch);
            continue;
        }
        static const QRegularExpression pRe(QStringLiteral("<p>(.*?)</p>"),
                                           QRegularExpression::DotMatchesEverythingOption);
        QStringList paras;
        auto it = pRe.globalMatch(ch.html);
        while (it.hasNext())
            paras.append(it.next().captured(0));
        int part = 1;
        int acc = 0;
        QStringList cur;
        auto flush = [&] {
            if (cur.isEmpty())
                return;
            Chapter piece;
            piece.id = ch.id + QStringLiteral("-%1").arg(part);
            piece.title = QStringLiteral("%1（%2）").arg(ch.title).arg(part);
            piece.separateTitle = ch.separateTitle;
            piece.html = cur.join(QLatin1Char('\n'));
            piece.blockCount = cur.size();
            finalChapters.append(piece);
            cur.clear();
            acc = 0;
            ++part;
        };
        for (const QString &p : paras) {
            if (acc >= 5200 && !cur.isEmpty())
                flush();
            cur.append(p);
            acc += stripHtml(p).size();
        }
        flush();
    }
    book.chapters = finalChapters;

    for (int i = 0; i < book.chapters.size(); ++i) {
        TocEntry e;
        e.title = book.chapters.at(i).title;
        e.level = 0;
        e.chapter = i;
        book.toc.append(e);
    }
    book.wordCount = totalWords;
    book.language = QStringLiteral("zh");
    return book;
}

} // namespace mread
