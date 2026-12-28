#include "core/UiText.h"
#include "MarkdownConverter.h"
#include "InlineTypesetter.h"
#include <QSet>
#include "TextUtils.h"

#include <QBuffer>
#include <QRegularExpression>
#include <QStringList>

namespace mread {

namespace {

bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
           || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF);
}

QString joinSoftLines(const QStringList &lines)
{
    QString out;
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.isEmpty())
            continue;
        if (!out.isEmpty()) {
            if (!(isCjkChar(out.back()) || isCjkChar(t.front())))
                out += QLatin1Char(' ');
        }
        out += t;
    }
    return out;
}

// Colour only escaped tokens. A fenced snippet is always inert text.
QString syntaxLine(const QString &source, const QString &language, bool &inBlock)
{
    if (language.isEmpty() || language == QStringLiteral("text") || language == QStringLiteral("plain"))
        return escapeHtml(source);
    const bool python = QStringList{QStringLiteral("py"), QStringLiteral("python"), QStringLiteral("bash"),
                                    QStringLiteral("sh"), QStringLiteral("ruby"), QStringLiteral("yaml")}.contains(language);
    const bool sql = language == QStringLiteral("sql");
    static const QSet<QString> keywords = [] {
        const auto words = QStringLiteral(
            "abstract async await auto as assert and break bool boolean byte case catch char class const constexpr continue "
            "default def delete do double elif else enum except export extends false final finally float fn for foreach from "
            "func function go if implements import in include inline instanceof int interface is lambda let long match mod module "
            "mut namespace new nil none not null of operator or override package pass private protected public raise ref require "
            "return self short signed size_t static string struct super switch template this throw true try typedef typename union "
            "undefined unsigned use using var virtual void while with yield select insert into values where left right inner join "
            "having order group by asc desc update limit table create alter drop distinct then end primary key").split(QLatin1Char(' '));
        return QSet<QString>(words.cbegin(), words.cend());
    }();
    QString html;
    auto span = [&](int begin, int end, const QString &color) {
        const auto escaped = escapeHtml(source.mid(begin, end - begin));
        html += color.isEmpty() ? escaped : QStringLiteral("<span style=\"color:%1\">%2</span>").arg(color, escaped);
    };
    int i = 0;
    while (i < source.size()) {
        const int from = i;
        const QChar ch = source.at(i);
        const auto part = QStringView(source).mid(i, 2);
        if (inBlock || (!python && part == QStringLiteral("/*"))) {
            const auto end = source.indexOf(QStringLiteral("*/"), i + (inBlock ? 0 : 2));
            inBlock = end < 0;
            i = int(inBlock ? source.size() : end + 2);
            span(from, i, QStringLiteral("#697b86"));
        } else if ((python && ch == QLatin1Char('#')) || (sql && part == QStringLiteral("--")) || (!python && part == QStringLiteral("//"))) {
            span(i, int(source.size()), QStringLiteral("#697b86"));
            break;
        } else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char(96)) {
            ++i;
            while (i < source.size()) {
                const auto c = source.at(i++);
                if (c == QLatin1Char('\\') && i < source.size()) ++i;
                else if (c == ch) break;
            }
            span(from, i, QStringLiteral("#157347"));
        } else if (ch.isLetterOrNumber() || ch == QLatin1Char('_')) {
            ++i;
            while (i < source.size() && (source.at(i).isLetterOrNumber() || source.at(i) == QLatin1Char('_'))) ++i;
            QString color;
            if (ch.isDigit()) color = QStringLiteral("#a45121");
            else if (keywords.contains(source.mid(from, i - from).toLower())) color = QStringLiteral("#8642ac");
            else if (i < source.size() && source.at(i) == QLatin1Char('(')) color = QStringLiteral("#1763ab");
            span(from, i, color);
        } else {
            html += escapeHtml(QString(ch));
            ++i;
        }
    }
    return html;
}

class MdConverter
{
public:
    explicit MdConverter(const MarkdownOptions &opts) : m_opts(opts) {}

    struct Result {
        QString html;
        int blocks = 0;
    };

    Result convert(const QStringList &lines)
    {
        m_out.clear();
        m_blocks = 0;
        renderBlocks(lines, 0);
        Result r;
        r.html = m_out.trimmed();
        r.blocks = m_blocks;
        return r;
    }

private:
    const MarkdownOptions &m_opts;
    QString m_out;
    int m_blocks = 0;

    void emitBlock(const QString &tag, const QString &style, const QString &content)
    {
        m_out += QLatin1Char('<') + tag + style + QLatin1Char('>') + content + QStringLiteral("</") + tag + QStringLiteral(">\n");
        ++m_blocks;
    }

    QString resolveImage(const QString &src)
    {
        if (src.isEmpty())
            return QString();
        if (src.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
            const qsizetype comma = src.indexOf(QLatin1Char(','));
            const qsizetype b64 = src.indexOf(QStringLiteral(";base64"), 0, Qt::CaseInsensitive);
            if (comma < 0 || b64 < 0 || b64 > comma || !m_opts.imageBytesSink)
                return QString();
            return m_opts.imageBytesSink(QByteArray::fromBase64(src.mid(comma + 1).toLatin1()));
        }
        if (src.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
            || src.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive))
            return QString();
        if (!m_opts.imageResolver)
            return QString();
        return m_opts.imageResolver(src);
    }

    QString inlineMd(QString text)
    {
        QStringList tokens;
        auto token = [&tokens](const QString &html) {
            tokens.append(html);
            return QStringLiteral("\x01%1\x02").arg(tokens.size() - 1);
        };

        // Code spans first.
        static const QRegularExpression codeRe(QStringLiteral("`([^`\\n]+)`"));
        {
            QString out;
            qsizetype last = 0;
            auto it = codeRe.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                out += QStringView(text).mid(last, m.capturedStart() - last);
                out += token(QStringLiteral("<code>") + escapeHtml(m.captured(1)) + QStringLiteral("</code>"));
                last = m.capturedEnd();
            }
            out += QStringView(text).mid(last);
            text = out;
        }

        // Keep currency amounts and escaped dollars as text.
        static const QRegularExpression mathRe(QStringLiteral(R"re((?<!\\)\$(?![\s$])([^\n$\x01]+?)(?<![\s\\])\$(?![\d$])|\\\((.+?)\\\))re"));
        {
            QString out;
            qsizetype last = 0;
            auto it = mathRe.globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                const auto equation = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
                out += QStringView(text).mid(last, match.capturedStart() - last);
                out += token(mathMarkup(equation));
                last = match.capturedEnd();
            }
            out += QStringView(text).mid(last);
            text = out.replace(QStringLiteral("\\$"), QStringLiteral("$"));
        }

        // Images.
        static const QRegularExpression imgRe(QStringLiteral("!\\[([^\\]]*)\\]\\(\\s*([^)\\s]+)(?:\\s+\"[^\"]*\")?\\s*\\)"));
        {
            QString out;
            qsizetype last = 0;
            auto it = imgRe.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                out += QStringView(text).mid(last, m.capturedStart() - last);
                const QString url = resolveImage(m.captured(2));
                if (!url.isEmpty())
                    out += token(QStringLiteral("<img src=\"%1\" />").arg(url));
                else if (!m.captured(1).trimmed().isEmpty())
                    out += token(QStringLiteral("<i>[图片：%1]</i>").arg(escapeHtml(m.captured(1))));
                last = m.capturedEnd();
            }
            out += QStringView(text).mid(last);
            text = out;
        }

        // Keep inline emphasis inside links. Protect the URL from Markdown parsing.
        static const QRegularExpression linkRe(QStringLiteral("\\[([^\\]]+)\\]\\(\\s*([^)\\s]+)(?:\\s+\"[^\"]*\")?\\s*\\)"));
        {
            QString out;
            qsizetype last = 0;
            auto it = linkRe.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                const QString href = readingLink(m.captured(2));
                out += QStringView(text).mid(last, m.capturedStart() - last);
                if (!href.isEmpty())
                    out += token(QStringLiteral("<a href=\"%1\">").arg(href.toHtmlEscaped()));
                out += m.captured(1);
                if (!href.isEmpty())
                    out += token(QStringLiteral("</a>"));
                last = m.capturedEnd();
            }
            out += QStringView(text).mid(last);
            text = out;
        }

        text = escapeHtml(text);

        static const QRegularExpression boldRe1(QStringLiteral("\\*\\*(.+?)\\*\\*"));
        static const QRegularExpression boldRe2(QStringLiteral("__(.+?)__"));
        static const QRegularExpression strikeRe(QStringLiteral("~~(.+?)~~"));
        static const QRegularExpression italicRe1(QStringLiteral("(?<!\\*)\\*(?!\\s)(.+?)(?<!\\s)\\*(?!\\*)"));
        static const QRegularExpression italicRe2(QStringLiteral("(?<![A-Za-z0-9_])_(?!\\s)(.+?)(?<!\\s)_(?![A-Za-z0-9_])"));
        text.replace(boldRe1, QStringLiteral("<b>\\1</b>"));
        text.replace(boldRe2, QStringLiteral("<b>\\1</b>"));
        text.replace(strikeRe, QStringLiteral("<s>\\1</s>"));
        text.replace(italicRe1, QStringLiteral("<i>\\1</i>"));
        text.replace(italicRe2, QStringLiteral("<i>\\1</i>"));

        // Hard break marker: two spaces before newline.
        text.replace(QStringLiteral("  \n"), QStringLiteral("<br/>"));
        text.replace(QLatin1Char('\n'), QLatin1Char(' '));

        // Restore tokens.
        static const QRegularExpression tokRe(QStringLiteral("\x01(\\d+)\x02"));
        for (int pass = 0; pass < 2 && text.contains(QLatin1Char('\x01')); ++pass) {
            QString out;
            qsizetype last = 0;
            auto it = tokRe.globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                out += QStringView(text).mid(last, m.capturedStart() - last);
                const int idx = m.captured(1).toInt();
                if (idx >= 0 && idx < tokens.size())
                    out += tokens.at(idx);
                last = m.capturedEnd();
            }
            out += QStringView(text).mid(last);
            text = out;
        }
        return text;
    }

    static bool isTableSeparator(const QString &line)
    {
        static const QRegularExpression re(QStringLiteral("^\\s*\\|?\\s*:?-{2,}:?\\s*(\\|\\s*:?-{2,}:?\\s*)*\\|?\\s*$"));
        return re.match(line).hasMatch() && line.contains(QLatin1Char('-'));
    }

    static QStringList splitTableRow(const QString &line)
    {
        QString s = line.trimmed();
        if (s.startsWith(QLatin1Char('|')))
            s.remove(0, 1);
        if (s.endsWith(QLatin1Char('|')) && !s.endsWith(QStringLiteral("\\|")))
            s.chop(1);
        QStringList cells;
        QString cur;
        for (qsizetype i = 0; i < s.size(); ++i) {
            if (s.at(i) == QLatin1Char('\\') && i + 1 < s.size() && s.at(i + 1) == QLatin1Char('|')) {
                cur += QLatin1Char('|');
                ++i;
            } else if (s.at(i) == QLatin1Char('|')) {
                cells.append(cur.trimmed());
                cur.clear();
            } else {
                cur += s.at(i);
            }
        }
        cells.append(cur.trimmed());
        return cells;
    }

    void renderTable(const QStringList &blockLines, int &i)
    {
        const QStringList headers = splitTableRow(blockLines.at(0));
        const QStringList seps = splitTableRow(blockLines.at(1));
        QStringList aligns;
        for (const QString &s : seps) {
            const QString t = s.trimmed();
            if (t.startsWith(QLatin1Char(':')) && t.endsWith(QLatin1Char(':')))
                aligns.append(QStringLiteral("center"));
            else if (t.endsWith(QLatin1Char(':')))
                aligns.append(QStringLiteral("right"));
            else
                aligns.append(QString());
        }
        auto cellHtml = [this, &aligns](const QString &text, bool head, int col) {
            QString style;
            if (col < aligns.size() && !aligns.at(col).isEmpty())
                style = QStringLiteral(" style=\"text-align:%1\"").arg(aligns.at(col));
            return QStringLiteral("<%1%2>%3</%1>").arg(head ? QStringLiteral("th") : QStringLiteral("td"), style,
                                                           inlineMd(text));
        };
        m_out += QStringLiteral("<table border=\"1\" cellspacing=\"0\" cellpadding=\"6\">\n<tr>");
        for (int c = 0; c < headers.size(); ++c) {
            m_out += cellHtml(headers.at(c), true, c);
            ++m_blocks;
        }
        m_out += QStringLiteral("</tr>\n");
        i += 2;
        while (i < blockLines.size() && blockLines.at(i).contains(QLatin1Char('|'))
               && !blockLines.at(i).trimmed().isEmpty()) {
            const QStringList cells = splitTableRow(blockLines.at(i));
            m_out += QStringLiteral("<tr>");
            const int cols = qMax(cells.size(), headers.size());
            for (int c = 0; c < cols; ++c) {
                const QString cell = c < cells.size() ? cells.at(c) : QString();
                m_out += cellHtml(cell, false, c);
                ++m_blocks;
            }
            m_out += QStringLiteral("</tr>\n");
            ++i;
        }
        m_out += QStringLiteral("</table>\n");
    }

    void renderBlocks(const QStringList &lines, int depth)
    {
        int i = 0;
        const int n = lines.size();
        static const QRegularExpression fenceRe(QStringLiteral("^\\s*(```|~~~)"));
        static const QRegularExpression headingRe(QStringLiteral("^\\s{0,3}(#{1,6})\\s+(.*?)\\s*#*\\s*$"));
        static const QRegularExpression hrRe(QStringLiteral("^\\s{0,3}((\\*\\s*){3,}|(-\\s*){3,}|(_\\s*){3,})$"));
        static const QRegularExpression ulRe(QStringLiteral("^(\\s*)([-*+])\\s+(.*)$"));
        static const QRegularExpression olRe(QStringLiteral("^(\\s*)(\\d+)[.)]\\s+(.*)$"));

        while (i < n) {
            const QString &line = lines.at(i);
            const QString trimmed = line.trimmed();

            if (trimmed.isEmpty()) {
                ++i;
                continue;
            }

            if (trimmed.startsWith(QStringLiteral("$$")) || trimmed.startsWith(QStringLiteral("\\["))) {
                const auto end = trimmed.startsWith(QStringLiteral("$$")) ? QStringLiteral("$$") : QStringLiteral("\\]");
                int last = i;
                QString expr = trimmed.mid(2);
                while (!expr.trimmed().endsWith(end) && last + 1 < n && expr.size() < 32768)
                    expr += QLatin1Char('\n') + lines.at(++last);
                expr = expr.trimmed();
                if (expr.endsWith(end)) {
                    expr.chop(2);
                    emitBlock(QStringLiteral("p"), QStringLiteral(" style=\"text-align:center\""), mathMarkup(expr, true));
                    i = last + 1;
                    continue;
                }
            }

            // Fenced code block.
            if (fenceRe.match(line).hasMatch()) {
                const QString fence = fenceRe.match(line).captured(1);
                QStringList codeLines;
                ++i;
                while (i < n) {
                    const QString t = lines.at(i).trimmed();
                    if (t.startsWith(fence)) {
                        ++i;
                        break;
                    }
                    codeLines.append(lines.at(i));
                    ++i;
                }
                const auto language = trimmed.mid(fence.size()).trimmed().section(QLatin1Char(' '), 0, 0).toLower();
                bool blockComment = false;
                QStringList rendered;
                for (const QString &cl : codeLines) {
                    QString esc = syntaxLine(cl, language, blockComment);
                    esc.replace(QStringLiteral("\t"), QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;"));
                    static const QRegularExpression leadRe(QStringLiteral("^ +"));
                    const auto m = leadRe.match(esc);
                    if (m.hasMatch())
                        esc.replace(0, m.capturedLength(), QString(QLatin1Char(' ')).repeated(m.capturedLength()).replace(QLatin1Char(' '), QStringLiteral("&nbsp;")));
                    rendered.append(esc);
                }
                emitBlock(QStringLiteral("p"), QStringLiteral(" style=\"margin-left:14px\""),
                          QStringLiteral("<code>") + rendered.join(QStringLiteral("<br/>")) + QStringLiteral("</code>"));
                continue;
            }

            // Heading.
            const auto hm = headingRe.match(line);
            if (hm.hasMatch()) {
                const int level = qBound(1, static_cast<int>(hm.captured(1).size()), 4);
                emitBlock(QStringLiteral("h%1").arg(level), QString(), inlineMd(hm.captured(2).trimmed()));
                ++i;
                continue;
            }

            // Horizontal rule.
            if (hrRe.match(line).hasMatch() && !ulRe.match(line).hasMatch()) {
                emitBlock(QStringLiteral("p"), QStringLiteral(" style=\"text-align:center\""),
                          QStringLiteral("＊　＊　＊"));
                ++i;
                continue;
            }

            // Table.
            if (line.contains(QLatin1Char('|')) && i + 1 < n && isTableSeparator(lines.at(i + 1))) {
                QStringList blockLines;
                blockLines.append(line);
                blockLines.append(lines.at(i + 1));
                ++i;
                ++i;
                while (i < n && lines.at(i).contains(QLatin1Char('|')) && !lines.at(i).trimmed().isEmpty()) {
                    blockLines.append(lines.at(i));
                    ++i;
                }
                int tableIdx = 0;
                renderTable(blockLines, tableIdx);
                continue;
            }

            // Blockquote.
            if (trimmed.startsWith(QLatin1Char('>'))) {
                int quoteLevel = 0;
                QStringList inner;
                while (i < n) {
                    const QString t = lines.at(i).trimmed();
                    if (t.isEmpty() || !t.startsWith(QLatin1Char('>')))
                        break;
                    int lvl = 0;
                    qsizetype p = 0;
                    while (p < t.size() && t.at(p) == QLatin1Char('>')) {
                        ++lvl;
                        ++p;
                        if (p < t.size() && t.at(p) == QLatin1Char(' '))
                            ++p;
                    }
                    quoteLevel = qMax(quoteLevel, lvl);
                    inner.append(t.mid(p));
                    ++i;
                }
                QStringList paras;
                QStringList cur;
                for (const QString &l : inner) {
                    if (l.trimmed().isEmpty()) {
                        if (!cur.isEmpty()) {
                            paras.append(joinSoftLines(cur));
                            cur.clear();
                        }
                    } else {
                        cur.append(l);
                    }
                }
                if (!cur.isEmpty())
                    paras.append(joinSoftLines(cur));
                const int margin = 26 + depth * 10 + (quoteLevel - 1) * 18;
                for (const QString &p : paras) {
                    emitBlock(QStringLiteral("p"),
                              QStringLiteral(" style=\"margin-left:%1px;margin-right:14px\"").arg(margin),
                              inlineMd(p));
                }
                continue;
            }

            // Lists.
            if (ulRe.match(line).hasMatch() || olRe.match(line).hasMatch()) {
                const bool ordered = olRe.match(line).hasMatch();
                while (i < n) {
                    const QString &l = lines.at(i);
                    const auto um = ulRe.match(l);
                    const auto om = olRe.match(l);
                    if (!um.hasMatch() && !om.hasMatch())
                        break;
                    const bool isOrdered = om.hasMatch();
                    const int spaces = static_cast<int>((isOrdered ? om.captured(1) : um.captured(1)).size());
                    const int level = qBound(0, spaces / 2, 3);
                    QString content = isOrdered ? om.captured(3) : um.captured(3);
                    QString marker;
                    if (isOrdered) {
                        marker = om.captured(2) + QStringLiteral(". ");
                    } else if (content.startsWith(QStringLiteral("[ ] "))) {
                        marker = QStringLiteral("☐ ");
                        content = content.mid(4);
                    } else if (content.startsWith(QStringLiteral("[x] "), Qt::CaseInsensitive)) {
                        marker = QStringLiteral("☑ ");
                        content = content.mid(4);
                    } else {
                        marker = QStringLiteral("• ");
                    }
                    const int margin = 24 + level * 22 + depth * 8;
                    emitBlock(QStringLiteral("p"), QStringLiteral(" style=\"margin-left:%1px\"").arg(margin),
                              escapeHtml(marker) + inlineMd(content));
                    ++i;
                }
                Q_UNUSED(ordered);
                continue;
            }

            // Paragraph: collect until blank line or the start of another block.
            QStringList para;
            while (i < n) {
                const QString &l = lines.at(i);
                const QString t = l.trimmed();
                if (t.isEmpty() || headingRe.match(l).hasMatch() || fenceRe.match(l).hasMatch()
                    || t.startsWith(QStringLiteral("$$")) || t.startsWith(QStringLiteral("\\["))
                    || t.startsWith(QLatin1Char('>')) || ulRe.match(l).hasMatch() || olRe.match(l).hasMatch()
                    || (hrRe.match(l).hasMatch() && !ulRe.match(l).hasMatch())) {
                    break;
                }
                if (l.contains(QLatin1Char('|')) && i + 1 < n && isTableSeparator(lines.at(i + 1)))
                    break;
                para.append(l);
                ++i;
            }
            if (!para.isEmpty()) {
                // Keep hard line breaks represented by two trailing spaces.
                QStringList parts;
                for (const QString &l : para) {
                    const bool hard = l.endsWith(QStringLiteral("  "));
                    parts.append(l.trimmed() + (hard ? QStringLiteral("<HARDBREAK>") : QString()));
                }
                QString joined = joinSoftLines(parts);
                joined.replace(QStringLiteral("<HARDBREAK>"), QStringLiteral("<br/>"));
                joined.replace(QStringLiteral(" <br/>"), QStringLiteral("<br/>"));
                const bool imageOnly = joined.startsWith(QStringLiteral("!["))
                                       && joined.lastIndexOf(QStringLiteral(")")) == joined.size() - 1
                                       && joined.indexOf(QStringLiteral(") ")) < 0;
                emitBlock(QStringLiteral("p"), imageOnly ? QStringLiteral(" style=\"text-align:center\"") : QString(),
                          inlineMd(joined));
            }
        }
    }
};

} // namespace

MarkdownResult convertMarkdown(const QString &source, const MarkdownOptions &options)
{
    MarkdownResult result;
    QString text = normalizeNewlines(source);
    QStringList lines = text.split(QLatin1Char('\n'));

    // Optional YAML-style front matter.
    if (!lines.isEmpty() && lines.first().trimmed() == QStringLiteral("---")) {
        int end = -1;
        for (int i = 1; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() == QStringLiteral("---") || lines.at(i).trimmed() == QStringLiteral("...")) {
                end = i;
                break;
            }
        }
        if (end > 0) {
            for (int i = 1; i < end; ++i) {
                const QString &l = lines.at(i);
                const qsizetype colon = l.indexOf(QLatin1Char(':'));
                if (colon <= 0)
                    continue;
                const QString key = l.left(colon).trimmed().toLower();
                QString value = l.mid(colon + 1).trimmed();
                if (value.size() >= 2 && ((value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
                                          || (value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\'')))))
                    value = value.mid(1, value.size() - 2);
                if (key == QStringLiteral("title"))
                    result.title = value;
                else if (key == QStringLiteral("author"))
                    result.author = value;
            }
            lines = lines.mid(end + 1);
        }
    }

    // Find top-level headings to split chapters.
    auto collectHeadings = [&lines](int hashes) {
        QList<int> positions;
        bool inFence = false;
        QString fence;
        for (int i = 0; i < lines.size(); ++i) {
            const QString t = lines.at(i).trimmed();
            if (t.startsWith(QStringLiteral("```")) || t.startsWith(QStringLiteral("~~~"))) {
                if (!inFence) {
                    inFence = true;
                    fence = t.left(3);
                } else if (t.startsWith(fence)) {
                    inFence = false;
                }
                continue;
            }
            if (inFence)
                continue;
            static const QRegularExpression hRe(QStringLiteral("^\\s{0,3}(#{1,6})\\s+(.*?)\\s*#*\\s*$"));
            const auto m = hRe.match(lines.at(i));
            if (m.hasMatch() && m.captured(1).size() == hashes)
                positions.append(i);
        }
        return positions;
    };

    QList<int> splits = collectHeadings(1);
    if (splits.isEmpty())
        splits = collectHeadings(2);

    auto headingTitle = [&lines](int idx) {
        static const QRegularExpression hRe(QStringLiteral("^\\s{0,3}#{1,6}\\s+(.*?)\\s*#*\\s*$"));
        const auto m = hRe.match(lines.at(idx));
        return m.hasMatch() ? m.captured(1).trimmed() : QString();
    };

    MdConverter conv(options);
    auto addChapter = [&](const QString &title, const QStringList &chapLines) {
        const auto r = conv.convert(chapLines);
        if (r.html.trimmed().isEmpty())
            return;
        MarkdownChapter ch;
        ch.title = title;
        ch.html = r.html;
        ch.blockCount = r.blocks;
        result.chapters.append(ch);
    };

    if (splits.isEmpty()) {
        const QString title = result.title.isEmpty() ? uiTr("正文") : result.title;
        addChapter(title, lines);
    } else {
        if (splits.first() > 0) {
            const QStringList pre = lines.mid(0, splits.first());
            bool hasText = false;
            for (const QString &l : pre) {
                if (!l.trimmed().isEmpty()) {
                    hasText = true;
                    break;
                }
            }
            if (hasText)
                addChapter(QStringLiteral("前言"), pre);
        }
        for (int k = 0; k < splits.size(); ++k) {
            const int start = splits.at(k);
            const int end = (k + 1 < splits.size()) ? splits.at(k + 1) : lines.size();
            QString title = headingTitle(start);
            if (title.isEmpty())
                title = uiTr("第 %1 节").arg(k + 1);
            addChapter(title, lines.mid(start, end - start));
        }
    }

    if (result.title.isEmpty() && !result.chapters.isEmpty())
        result.title = result.chapters.first().title;
    result.wordCount = estimateWordCount(text);
    return result;
}

} // namespace mread