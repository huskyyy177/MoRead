#pragma once

#include "../core/BookData.h"
#include "../core/TextUtils.h"
#include <QRegularExpression>
#include <QSet>

namespace mread {

// EPUB archives and reconstructed KF8 streams resolve CSS relative to
// their own virtual filesystem. Only book entries can act as font sources.
template <typename Archive>
class PublicationStyles {
    Archive &archive;
    BookData &book;
    QHash<QString, QString> rendered;
    QSet<QString> active;
    qint64 faceBytes = 0;
    int cacheSize = 0;

    void fontFace(const QString &rule, const QString &base)
    {
        static const QRegularExpression family(QStringLiteral(R"re((?:^|;)\s*font-family\s*:\s*["']?([^;"'{}]+))re"),
                                                QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression url(QStringLiteral(R"re(url\(\s*["']?([^'")]+)["']?\s*\))re"),
                                             QRegularExpression::CaseInsensitiveOption);
        const auto alias = family.match(rule).captured(1).trimmed();
        if (alias.isEmpty() || alias.size() > 140) return;
        auto it = url.globalMatch(rule);
        while (it.hasNext()) {
            const auto href = readingLink(it.next().captured(1));
            if (href.isEmpty() || href.contains(QLatin1Char(':'))) continue;
            const auto path = joinZipPath(base, href);
            if (!book.embeddedFonts.contains(path)) {
                const auto bytes = archive.entrySize(path);
                if (bytes < 12 || bytes > (24 << 20) || faceBytes + bytes > (48 << 20) || book.embeddedFonts.size() >= 24) continue;
                const auto data = archive.read(path);
                if (!data.startsWith(QByteArray("\0\1\0\0",4)) && !data.startsWith("OTTO") && !data.startsWith("ttcf")) continue;
                book.embeddedFonts[path].bytes = data;
                faceBytes += data.size();
            }
            auto &names = book.embeddedFonts[path].families;
            if (!names.contains(alias) && names.size() < 64) names.append(alias);
            break;
        }
    }

public:
    PublicationStyles(Archive &zip, BookData &data) : archive(zip), book(data) {}

    QString file(const QString &path)
    {
        if (active.contains(path) || active.size() >= 8) return {};
        if (rendered.contains(path)) return rendered.value(path);
        if (archive.entrySize(path) > (2 << 20) || cacheSize >= (12 << 20) || rendered.size() >= 512) return {};
        active.insert(path);
        auto text = expand(decodeText(archive.read(path)), dirName(path));
        active.remove(path);
        cacheSize += int(text.size());
        rendered.insert(path, text);
        return text;
    }

    QString expand(QString sheet, const QString &base)
    {
        if (sheet.size() > (2 << 20)) return {};
        static const QRegularExpression comments(QStringLiteral(R"(/\*.*?\*/)"), QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression rules(
            QStringLiteral(R"re(@import\s+(?:url\(\s*)?(?:"([^"]+)"|'([^']+)'|([^\s);]+))\s*\)?\s*([^;{}]*);|@font-face\s*\{([^{}]*)\}|url\(\s*["']?([^"')]+)["']?\s*\))re"),
            QRegularExpression::CaseInsensitiveOption);
        sheet.remove(comments);
        QString out;
        int imports = 0;
        qsizetype start = 0;
        auto it = rules.globalMatch(sheet);
        while (it.hasNext()) {
            const auto match = it.next();
            const auto leading = QStringView(sheet).mid(start, match.capturedStart() - start);
            if (out.size() + leading.size() > (2 << 20)) break;
            out += leading;
            start = match.capturedEnd();
            if (match.capturedStart(6) >= 0) {
                // Background URLs in imported CSS are relative to the sheet,
                // even when the referencing chapter is in another folder.
                const auto raw = match.captured(6).trimmed();
                if (!raw.isEmpty() && !raw.contains(QLatin1Char(':')) && !raw.startsWith(QLatin1Char('#'))) {
                    const auto path = joinZipPath(base, raw);
                    if (!path.contains(QLatin1Char('"'))) out += QStringLiteral("url(\"mread-asset:/%1\")").arg(path);
                } else out += match.captured();
                continue;
            }
            if (match.capturedStart(5) >= 0) {
                fontFace(match.captured(5), base);
                continue;
            }
            const auto href = readingLink(match.captured(1) + match.captured(2) + match.captured(3));
            const auto media = match.captured(4).trimmed().toLower();
            if (href.isEmpty() || href.contains(QLatin1Char(':')) || media == QStringLiteral("print") || ++imports > 64) continue;
            auto nested = file(joinZipPath(base, href));
            if (!media.isEmpty()) nested = QStringLiteral("@media ") + media + QLatin1Char('{') + nested + QLatin1Char('}');
            if (out.size() + nested.size() < (2 << 20)) out += nested + QLatin1Char('\n');
        }
        if (out.size() + sheet.size() - start <= (2 << 20)) out += QStringView(sheet).mid(start);
        return out;
    }
};

} // namespace mread
