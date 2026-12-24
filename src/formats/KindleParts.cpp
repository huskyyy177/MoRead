#include "../core/BookLoader.h"
#include "PublicationStyles.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <cstdlib>
#include <memory>
#ifdef MOREAD_HAS_MOBI
#include <mobi.h>
#endif

namespace mread {
#ifdef MOREAD_HAS_MOBI
namespace {
// Reconstructed KF8 filenames are local to this book. Some publishers
// leave references in CSS and SVG using Kindle's base-32 URI syntax.
struct KindleAssets {
    QHash<QString, const MOBIPart *> entries;
    QHash<quint64, QString> resources, flows;

    qint64 entrySize(const QString &path) const
    {
        const auto *part = entries.value(QFileInfo(path).fileName().toLower());
        return part && part->data && part->size <= (64u << 20) ? qint64(part->size) : -1;
    }
    QString resolve(const QString &text) const
    {
        static const QRegularExpression refs(QStringLiteral(
            R"re(\bkindle:(embed|flow):([0-9a-v]{1,10})(?:\?[^"'\s()<>{}]+)?)re"), QRegularExpression::CaseInsensitiveOption);
        auto matches = refs.globalMatch(text);
        QString out;
        qsizetype offset = 0;
        while (matches.hasNext()) {
            const auto m = matches.next();
            bool ok = false;
            const auto id = m.captured(2).toULongLong(&ok, 32);
            if (!ok) continue;
            const auto path = m.captured(1).compare(QStringLiteral("flow"), Qt::CaseInsensitive) == 0
                ? flows.value(id) : id ? resources.value(id - 1) : QString();
            if (path.isEmpty()) continue;
            out += QStringView(text).mid(offset, m.capturedStart() - offset);
            out += path;
            offset = m.capturedEnd();
        }
        if (!offset) return text;
        out += QStringView(text).mid(offset);
        return out;
    }
    QByteArray read(const QString &path) const
    {
        const auto size = entrySize(path);
        if (size <= 0) return {};
        const auto *p = entries.value(QFileInfo(path).fileName().toLower());
        const QByteArray data(reinterpret_cast<const char *>(p->data), size);
        return p->type == T_CSS ? resolve(decodeText(data)).toUtf8() : data;
    }
};
} // namespace
#endif
BookData parseKindleParts(const QString &path)
{
#ifndef MOREAD_HAS_MOBI
    Q_UNUSED(path);
    throw BookLoadError(QStringLiteral("此安装包缺少 libmobi，无法读取 HUFF/CDIC 与 KF8"));
#else
    std::unique_ptr<MOBIData, decltype(&mobi_free)> data(mobi_init(), mobi_free);
#if defined(_MSC_VER)
    FILE *source = nullptr;
    _wfopen_s(&source, reinterpret_cast<const wchar_t *>(path.utf16()), L"rb");
#elif defined(Q_OS_WIN)
    FILE *source = _wfopen(reinterpret_cast<const wchar_t *>(path.utf16()), L"rb");
#else
    FILE *source = fopen(QFile::encodeName(path).constData(), "rb");
#endif
    std::unique_ptr<FILE, decltype(&fclose)> file(source, fclose);
    if (!data || !file) throw BookLoadError(QStringLiteral("无法打开 Kindle 文件"));
    const auto status = mobi_load_file(data.get(), file.get());
    if (status == MOBI_FILE_ENCRYPTED || (status == MOBI_SUCCESS && mobi_is_encrypted(data.get())))
        throw BookLoadError(QStringLiteral("不支持带 DRM 的 Kindle 电子书"));
    if (status != MOBI_SUCCESS || !data->rh)
        throw BookLoadError(QStringLiteral("无法读取 Kindle 记录表"));
    const size_t size = mobi_get_text_maxsize(data.get());
    if (size == 0 || size > 256u * 1024 * 1024)
        throw BookLoadError(QStringLiteral("Kindle 正文长度无效或超出可用范围"));
    std::unique_ptr<MOBIRawml, decltype(&mobi_free_rawml)> parts(mobi_init_rawml(data.get()), mobi_free_rawml);
    if (!parts || mobi_parse_rawml_opt(parts.get(), data.get(), false, false, true) != MOBI_SUCCESS)
        throw BookLoadError(QStringLiteral("Kindle 目录或正文片段无法重建"));

    auto meta = [](char *value) {
        if (!value) return QString();
        const auto text = QString::fromUtf8(value).trimmed();
        std::free(value);
        return text;
    };
    BookData book;
    book.format = mobi_is_kf8(data.get()) ? BookFormat::Azw3 : BookFormat::Mobi;
    book.sourcePath = path;
    book.title = meta(mobi_meta_get_title(data.get()));
    book.author = meta(mobi_meta_get_author(data.get()));
    book.publisher = meta(mobi_meta_get_publisher(data.get()));
    book.language = meta(mobi_meta_get_language(data.get()));
    book.isbn = meta(mobi_meta_get_isbn(data.get()));
    book.description = htmlToPlainText(meta(mobi_meta_get_description(data.get()))).left(600);
    if (book.title.isEmpty()) book.title = QFileInfo(path).completeBaseName();
    if (book.author.isEmpty()) book.author = QStringLiteral("佚名");

    ResourcePool pool(book);
    QHash<QString, QString> images;
    KindleAssets assets;
    const auto *cover = mobi_get_exthrecord_by_tag(data.get(), EXTH_COVEROFFSET);
    const auto coverId = cover && cover->data && cover->size > 0 && cover->size <= 4
        ? mobi_decode_exthvalue(static_cast<const unsigned char *>(cover->data), cover->size) : UINT32_MAX;
    auto partName = [](const QString &prefix, const MOBIPart *p) {
        const auto type = mobi_get_filemeta_by_type(p->type);
        return prefix + QStringLiteral("%1.").arg(qulonglong(p->uid), 5, 10, QLatin1Char('0')) + QString::fromLatin1(type.extension);
    };
    auto bytes = [](const MOBIPart *p) {
        if (!p || !p->data || p->size > 64u * 1024 * 1024) return QByteArray();
        return QByteArray(reinterpret_cast<const char *>(p->data), qsizetype(p->size));
    };
    const auto addResource = [&](const QString &prefix, const MOBIPart *p) {
        const auto key = partName(prefix, p).toLower();
        const bool resource = prefix == u"resource";
        (resource ? assets.resources : assets.flows).insert(p->uid, key);
        if (p->type == T_CSS || p->type == T_OTF || p->type == T_TTF) {
            assets.entries.insert(key, p);
        } else if (p->type == T_SVG || (p->type >= T_JPG && p->type <= T_BMP)) {
            const QByteArray img = bytes(p);
            const auto url = pool.addImage(img);
            if (url.isEmpty()) return;
            if (book.cover.isEmpty() || (resource && p->uid == coverId)) {
                const auto candidate = ResourcePool::normalizeImage(img, 1400);
                if (!candidate.isEmpty()) book.cover = candidate;
            }
            images.insert(key, url);
        }
    };
    for (auto *p = parts->resources; p; p = p->next) addResource(QStringLiteral("resource"), p);
    for (auto *p = parts->flow; p; p = p->next) addResource(QStringLiteral("flow"), p);
    PublicationStyles styles(assets, book);
    HtmlConvertOptions options;
    options.styleResolver = [&](const QString &key) { return styles.file(key); };
    options.inlineStyles = [&](const QString &css, const QString &base) { return styles.expand(css, base); };
    options.imageResolver = [&](const QString &key) { return images.value(QFileInfo(key).fileName().toLower()); };
    options.imageBytesSink = [&](const QByteArray &v) { return pool.addImage(v); };
    const QRegularExpression pageBreak(QStringLiteral("<mbp:pagebreak\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    for (auto *p = parts->markup; p; p = p->next) {
        auto body = assets.resolve(QString::fromUtf8(bytes(p)));
        if (body.trimmed().isEmpty()) continue;
        body.replace(pageBreak, QStringLiteral("<hr/>"));
        body.remove(QChar::Null);
        Chapter chapter;
        chapter.id = QStringLiteral("part%1.html").arg(qulonglong(p->uid), 5, 10, QLatin1Char('0'));
        auto parsed = convertXhtml(body, options);
        if (!parsed.ok) {
            // Old MOBI markup can omit closing tags. Keep the text even in those parts.
            const auto clean = htmlToPlainText(body).trimmed();
            if (clean.isEmpty()) continue;
            chapter.html = QStringLiteral("<p>") + clean.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("</p><p>"))
                           + QStringLiteral("</p>");
        } else {
            chapter.html = parsed.html;
            chapter.anchorBlocks = parsed.anchors;
            chapter.vertical = parsed.vertical;
            chapter.verticalLtr = parsed.verticalLtr;
            chapter.rightToLeft = parsed.rightToLeft;
            chapter.footnotes = parsed.footnotes;
            chapter.blockCount = parsed.blockCount;
        }
        chapter.title = parsed.firstHeading.isEmpty() ? parsed.title : parsed.firstHeading;
        if (chapter.title.isEmpty()) chapter.title = QStringLiteral("第 %1 节").arg(book.chapters.size() + 1);
        const auto text = htmlToPlainText(chapter.html);
        if (text.trimmed().isEmpty() && !chapter.html.contains(QStringLiteral("<img"))) continue;
        book.wordCount += estimateWordCount(text);
        book.chapters.append(std::move(chapter));
    }
    if (book.chapters.isEmpty()) throw BookLoadError(QStringLiteral("Kindle 文档中没有可显示的内容"));
    addHeadingOutline(book);
    return book;
#endif
}
} // namespace mread
