#include "OcrDocument.h"
#include "LibraryStore.h"
#include "UiText.h"
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace mread::ocr {
using namespace Qt::StringLiterals;
namespace {
QString tableHtml(const QVariantList &cells)
{
    if (cells.isEmpty() || cells.size() > 1024) return {};
    QString html = u"<div class=\"grid\"><table><tbody>"_s;
    QVector<int> occupied(256);
    int row = -1, column = 0;
    for (const auto &v : cells) {
        const auto cell = v.toList();
        if (cell.size() != 5) return {};
        const int r = cell.at(0).toInt(), c = cell.at(1).toInt();
        const int rows = cell.at(2).toInt(), cols = cell.at(3).toInt();
        if (r < 0 || r >= 512 || c < 0 || c >= 256 || rows < 1 || rows > 20 ||
            cols < 1 || cols > 20 || c+cols > occupied.size() || r < row) return {};
        if (row != r) {
            if (row >= 0) html += u"</tr>";
            while (++row < r) html += u"<tr></tr>";
            html += u"<tr>";
            column = 0;
        }
        if (c < column) return {};
        for (; column < c; ++column) if (occupied.at(column) <= row) html += u"<td></td>";
        for (; column < c+cols; ++column) {
            if (occupied.at(column) > row) return {};
            occupied[column] = row + rows;
        }
        html += u"<td";
        if (rows > 1) html += u" rowspan=\"%1\""_s.arg(rows);
        if (cols > 1) html += u" colspan=\"%1\""_s.arg(cols);
        html += u" dir=\"auto\">"_s + cell.at(4).toString().toHtmlEscaped() + u"</td>"_s;
    }
    return html + u"</tr></tbody></table></div>"_s;
}
} // namespace

QString structuredPage(const QString &body, const QVariantList &blocks, bool corrected)
{
    QString result;
    int cursor = 0;
    const auto paragraph = [&](int a, int b, const QString &tag) {
        const auto text = QStringView(body).mid(a,b-a).trimmed();
        if (!text.isEmpty()) result += u"<%1 dir=\"auto\">%2</%1>\n"_s.arg(tag,text.toString().toHtmlEscaped());
    };
    for (const auto &item : blocks) {
        const auto block = item.toMap();
        const auto type = block.value(u"type"_s).toString();
        const bool heading = type == u"doc_title" || type == u"paragraph_title";
        const int a = block.value(u"start"_s,-1).toInt(), b = block.value(u"end"_s,-1).toInt();
        const bool anchored = a >= cursor && b > a && b <= body.size();
        QString special;
        const auto latex = block.value(u"latex"_s).toString();
        if (!latex.isEmpty()) special = u"<pre dir=\"ltr\"><code class=\"latex\">%1</code></pre>"_s.arg(latex.toHtmlEscaped());
        else if (type == u"table") special = tableHtml(block.value(u"cells"_s).toList());
        if (!anchored && special.isEmpty()) continue;
        if (anchored) {
            paragraph(cursor,a,u"p"_s);
            cursor = b;
        }
        // A correction always remains the primary transcription. An
        // independently predicted table/formula is available for comparison.
        if (anchored && (special.isEmpty() || corrected))
            paragraph(a,b,heading ? u"h3"_s : (type == u"footnote" || type == u"figure_title") ? u"aside"_s : u"p"_s);
        if (!special.isEmpty()) {
            if (corrected && anchored)
                result += u"<details><summary>"_s + uiTr("模型提取结果").toHtmlEscaped() + u"</summary>"_s + special + u"</details>"_s;
            else {
                result += special;
                if (anchored && QStringView(body).mid(a,b-a).trimmed() != latex) {
                    result += u"<details><summary>"_s + uiTr("查看原始识别文字").toHtmlEscaped() + u"</summary>"_s;
                    paragraph(a,b,u"p"_s);
                    result += u"</details>";
                }
            }
        }
    }
    paragraph(cursor,int(body.size()),u"p"_s);
    return result;
}

int writeDocument(const QString &dbFile, const QString &bookId, const QString &title, const QString &source,
                  const QString &stamp, const QString &path, bool fixed, const std::stop_token &stop)
{
    const QFileInfo out(path);
    if (stop.stop_requested() || out.isSymLink() || out == QFileInfo(source) || out == QFileInfo(dbFile)
        || out.suffix().compare(QStringLiteral("html"), Qt::CaseInsensitive)) return 0;
    // A single read-only SQLite snapshot lets even long books stream one
    // page at a time without blocking edits or materializing geometry.
    const auto connection = QUuid::createUuid().toString(QUuid::Id128);
    const auto close = qScopeGuard([&]{ QSqlDatabase::removeDatabase(connection); });
    auto db = QSqlDatabase::addDatabase(u"QSQLITE"_s,connection);
    db.setDatabaseName(dbFile);
    db.setConnectOptions(u"QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=3000"_s);
    if (!db.open() || stamp.isEmpty() || LibraryStore::ocrRevision(source) != stamp) return 0;
    QSqlQuery query(db);
    query.setForwardOnly(true);
    query.prepare(u"SELECT page,body,analysis FROM ocr_pages WHERE book_id=? AND stamp=? AND length(body)>0 ORDER BY page"_s);
    query.addBindValue(bookId);
    query.addBindValue(stamp);
    if (!query.exec()) return 0;
    QSaveFile output(path);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) return 0;
    const auto write = [&](const QString &value) {
        const auto bytes = value.toUtf8();
        return output.write(bytes) == bytes.size();
    };
    if (!write(uR"(<!DOCTYPE html><html lang="%1"><head><meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>%2</title>
<style>body{margin:3rem auto;max-width:48rem;padding:0 5%;font:1.1rem/1.8 system-ui;color:#182f27;background:#fffdf7}
h1,h3{line-height:1.35}h2{border-top:1px solid #abc1b5;padding-top:1.6rem;color:#245944;font-size:1rem}
section{margin-bottom:3rem}p,aside,pre{white-space:pre-wrap;overflow-wrap:anywhere}
aside,summary{font-size:.9rem;color:#455a52}pre{padding:1rem;background:#eaf2ed}
.grid{overflow:auto}table{border-collapse:collapse}td{padding:.35rem .75rem;border:1px solid #768d83}
summary{cursor:pointer}@media print{section+section{break-before:page}.grid{overflow:visible}}</style>
</head><body><main><h1 dir="auto">%2</h1><p>%3</p>
)"_s.arg(uiTr("zh-CN"),title.toHtmlEscaped(),uiTr("仅含已识别的内容。公式、表格和阅读顺序请对照原件核对。").toHtmlEscaped()))) return 0;
    int count = 0;
    while (query.next()) {
        if (stop.stop_requested()) return 0;
        const auto text = query.value(1).toString();
        const auto metadata = query.value(2).toByteArray();
        if (text.size() > 4000000 || metadata.size() > (2<<20)) return 0;
        const auto info = QJsonDocument::fromJson(metadata).object();
        const bool corrected = info.value(u"corrected").toBool();
        const auto page = query.value(0).toInt()+1;
        const auto heading = (fixed ? uiTr("第 %1 页") : uiTr("第 %1 章")).arg(page) +
                             (corrected ? uiTr(" · 已校正") : QString());
        if (!write(u"<section id=\"p%1\"><h2>%2</h2>\n"_s.arg(page).arg(heading.toHtmlEscaped())) ||
            !write(structuredPage(text,info.value(u"blocks").toVariant().toList(),corrected)) ||
            !write(u"</section>\n"_s)) return 0;
        ++count;
    }
    if (!count || stop.stop_requested() || query.lastError().isValid() ||
        LibraryStore::ocrRevision(source) != stamp || !write(u"</main></body></html>\n"_s) ||
        !output.commit()) return 0;
    return count;
}
} // namespace mread::ocr
