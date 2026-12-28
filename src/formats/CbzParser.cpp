#include "core/UiText.h"
#include "../core/BookLoader.h"
#include "ComicDecoder.h"
#include "../core/HtmlConverter.h"
#include "../core/TextUtils.h"
#include "../core/ZipArchive.h"

#include <QDomDocument>
#include <QFileInfo>
#include <QRegularExpression>
#include <QImageReader>
#include <QBuffer>
#include <QTemporaryFile>
#include <memory>
#include <algorithm>
#ifdef MOREAD_HAS_ARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

namespace mread {

namespace {

bool isImageEntry(const QString &name)
{
    const auto ext = QFileInfo(name).suffix().toLower();
    static const QSet<QString> exts = {QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("jpe"),
        QStringLiteral("jfif"), QStringLiteral("png"), QStringLiteral("webp"), QStringLiteral("gif"), QStringLiteral("bmp"),
        QStringLiteral("tif"), QStringLiteral("tiff"), QStringLiteral("dib"), QStringLiteral("tga"), QStringLiteral("wbmp")};
    return exts.contains(ext);
}

bool unnamedImage(const QString &name)
{
    const auto ext = QFileInfo(name).suffix().toLower();
    return ext.isEmpty() || ext == u"dat" || ext == u"bin" || std::all_of(ext.begin(), ext.end(), [](QChar c) { return c.isDigit(); });
}

struct ComicInfo {
    int cover = 0;
    QMap<int, QString> bookmarks;
    void parse(const QByteArray &data, BookData &book) {
        if (data.isEmpty() || data.size() > (1 << 20)) return;
        QDomDocument doc;
        if (!doc.setContent(sanitizeXmlForDom(decodeText(data)))) return;
        const auto root = doc.documentElement();
        const auto field = [&](const char *id) { return root.firstChildElement(QString::fromLatin1(id)).text().trimmed(); };
        if (!field("Title").isEmpty()) book.title = field("Title");
        QStringList authors;
        for (auto e = root.firstChildElement(QStringLiteral("Writer")); !e.isNull(); e = e.nextSiblingElement(QStringLiteral("Writer"))) {
            const auto value = e.text().trimmed();
            if (!value.isEmpty() && !authors.contains(value)) authors << value;
        }
        if (!authors.isEmpty()) book.author = authors.join(QStringLiteral(" / "));
        book.description = field("Summary").left(500);
        book.language = field("LanguageISO");
        book.publisher = field("Publisher");
        book.rightToLeft = field("Manga").compare(QStringLiteral("YesAndRightToLeft"), Qt::CaseInsensitive) == 0;
        const auto pages = root.firstChildElement(QStringLiteral("Pages"));
        for (auto page = pages.firstChildElement(); !page.isNull(); page = page.nextSiblingElement()) {
            bool ok = false;
            const int i = page.attribute(QStringLiteral("Image")).toInt(&ok);
            if (!ok || i < 0 || i >= 50000) continue;
            if (page.attribute(QStringLiteral("Type")).contains(QStringLiteral("FrontCover"), Qt::CaseInsensitive)) cover = i;
            const auto name = page.attribute(QStringLiteral("Bookmark")).trimmed().left(150);
            if (!name.isEmpty()) bookmarks.insert(i, name);
        }
    }
    void apply(BookData &book) {
        if (cover >= book.comicPages.size()) cover = 0;
        for (auto it = bookmarks.cbegin(); it != bookmarks.cend(); ++it) {
            if (it.key() >= book.comicPages.size()) break;
            TocEntry t;
            t.title = it.value();
            t.fixedPage = t.chapter = it.key();
            book.toc.append(t);
        }
    }
};

bool naturalLess(const QString &a, const QString &b)
{
    qsizetype ia = 0, ib = 0;
    while (ia < a.size() && ib < b.size()) {
        const QChar ca = a.at(ia), cb = b.at(ib);
        if (ca.isDigit() && cb.isDigit()) {
            qsizetype ea = ia, eb = ib;
            while (ea < a.size() && a.at(ea).isDigit())
                ++ea;
            while (eb < b.size() && b.at(eb).isDigit())
                ++eb;
            const qlonglong na = a.mid(ia, ea - ia).toLongLong();
            const qlonglong nb = b.mid(ib, eb - ib).toLongLong();
            if (na != nb)
                return na < nb;
            ia = ea;
            ib = eb;
        } else {
            if (ca.toLower() != cb.toLower())
                return ca.toLower() < cb.toLower();
            ++ia;
            ++ib;
        }
    }
    return a.size() < b.size();
}

} // namespace

BookData parseCbz(const QString &path, ZipArchive *archive)
{
    ZipArchive local;
    ZipArchive &zip = archive ? *archive : local;
    QString err;
    if (archive ? !zip.isValid() : !zip.open(path, &err))
        throw BookLoadError(uiTr("CBZ 解析失败：%1").arg(err));

#ifdef MOREAD_HAS_7ZIP
    if (zip.requiresExtraCodec()) return parseComicArchive(path, BookFormat::Cbz);
#endif
    BookData book;
    book.format = BookFormat::Cbz;
    book.sourcePath = path;
    book.fixedLayout = true;
    book.title = QFileInfo(path).completeBaseName();
    book.author = QStringLiteral("佚名");

    ComicInfo info;
    const auto infoPath = zip.findSuffix(QStringLiteral("comicinfo.xml"));
    if (!infoPath.isEmpty() && zip.entrySize(infoPath) <= (1 << 20)) info.parse(zip.read(infoPath), book);
    QStringList entries;
    qint64 probeBudget = 128LL << 20;
    for (const auto &n : zip.names()) {
        if (n.contains(QStringLiteral("__MACOSX")) || QFileInfo(n).fileName().startsWith(QLatin1Char('.'))) continue;
        const auto bytes = zip.entrySize(n);
        if (bytes <= 0 || bytes > (128LL << 20)) continue;
        if (isImageEntry(n)) entries.append(n);
        else if (unnamedImage(n) && bytes <= probeBudget) {
            probeBudget -= bytes;
            if (ResourcePool::looksLikeImage(zip.read(n))) entries.append(n);
        }
    }
    std::sort(entries.begin(), entries.end(), naturalLess);
    if (entries.isEmpty())
        throw BookLoadError(uiTr("CBZ 压缩包中没有图片页面"));

    // Decode just the first readable cover. Decode full pages on demand in
    // ReaderEngine and keep page numbers stable even if a later image is bad.
    book.comicPages = std::move(entries);
    info.apply(book);
    for (int i = 0; i < book.comicPages.size(); ++i) {
        const auto &name = book.comicPages.at((info.cover + i) % book.comicPages.size());
        book.cover = ResourcePool::normalizeImage(zip.read(name), 1400);
        if (!book.cover.isEmpty())
            break;
    }
    if (book.cover.isEmpty())
        throw BookLoadError(uiTr("CBZ 中没有可读取的图片"));
    book.comicArchive = QSharedPointer<ZipArchive>::create(std::move(zip));
    return book;
}

BookData parseComicArchive(const QString &path, BookFormat format, const QString &password,QVariantMap *inventory)
{
    Q_UNUSED(inventory)
#ifndef MOREAD_HAS_ARCHIVE
    Q_UNUSED(path);
    Q_UNUSED(format);
    Q_UNUSED(password);
    throw BookLoadError(uiTr("此安装包缺少 libarchive，无法读取 CBR 或 CB7"));
#else
    ComicInfo info;
    struct ImageStore {
        QTemporaryFile encoded;
        QBuffer privatePages;
        QIODevice &stream() {
            return privatePages.isOpen() ? static_cast<QIODevice &>(privatePages) : static_cast<QIODevice &>(encoded);
        }
        QHash<QString, QPair<qint64, qint64>> entries;
        QStringList names;
        QImage read(int index, int edge = 0)
        {
            if (index < 0 || index >= names.size()) return {};
            const auto part = entries.value(names.at(index));
            if (part.second <= 0 || !stream().seek(part.first)) return {};
            QBuffer bytes;
            bytes.setData(stream().read(part.second));
            bytes.open(QIODevice::ReadOnly);
            QImageReader reader(&bytes);
            reader.setAutoTransform(true);
            const auto size = reader.size();
            if (edge && !size.isEmpty() && qMax(size.width(), size.height()) > edge)
                reader.setScaledSize(size.scaled(edge, edge, Qt::KeepAspectRatio).expandedTo(QSize(1,1)));
            else if (!size.isEmpty() && (qint64(size.width()) * size.height() > 16000000 || qMax(size.width(), size.height()) > 32760))
                reader.setScaledSize(size.scaled(4000, 4000, Qt::KeepAspectRatio).expandedTo(QSize(1,1)));
            return reader.read();
        }
    };
    auto store = std::make_shared<ImageStore>();
    if (password.isEmpty()) {
        if (!store->encoded.open()) throw BookLoadError(uiTr("无法创建漫画临时缓存"));
    } else store->privatePages.open(QIODevice::ReadWrite);
    BookData book;
    book.sourcePath = path;
    book.format = format;
    book.fixedLayout = true;
    book.title = QFileInfo(path).completeBaseName();
    book.author = QStringLiteral("佚名");

    bool decoded = false;
#ifdef MOREAD_HAS_7ZIP
    const auto outcome = decodeComic(path, password, [](const QString &key) {
        return !key.isEmpty() && !key.contains(QStringLiteral("__MACOSX")) && !QFileInfo(key).fileName().startsWith(QLatin1Char('.'))
               && (isImageEntry(key) || unnamedImage(key) || key.endsWith(QStringLiteral("ComicInfo.xml"), Qt::CaseInsensitive));
    }, [&](const QString &key, const QByteArray &data) {
        if (key.endsWith(QStringLiteral("ComicInfo.xml"), Qt::CaseInsensitive)) {
            info.parse(data, book);
            return true;
        }
        if (store->entries.contains(key) || (!isImageEntry(key) && !ResourcePool::looksLikeImage(data))) return true;
        auto &dest = store->stream();
        const qint64 start = dest.pos();
        if (!password.isEmpty() && start + data.size() > (384LL << 20)) return false;
        if (dest.write(data) != data.size()) return false;
        store->entries.insert(key, {start, data.size()});
        store->names.append(key);
        return true;
    },inventory);
    if (outcome == ComicAccess::NeedsPassword) {
        book.protectedComic = true;
        return book;
    }
    decoded = outcome == ComicAccess::Open;
    book.protectedComic = !password.isEmpty();
#endif
    if (!decoded && (format == BookFormat::Cbz || !password.isEmpty()))
        throw BookLoadError(uiTr("此安装包缺少 7-Zip 漫画组件"));
    if (!decoded) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) throw BookLoadError(uiTr("无法打开漫画文件"));
        const auto *bytes = input.map(0, input.size());
        if (!bytes) throw BookLoadError(uiTr("无法读取漫画文件"));
        std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), &archive_read_free);
        if (!reader) throw BookLoadError(uiTr("无法初始化漫画组件"));
        if (format == BookFormat::Cb7) archive_read_support_format_7zip(reader.get());
        else {
            archive_read_support_format_rar(reader.get());
            archive_read_support_format_rar5(reader.get());
        }
        if (archive_read_open_memory(reader.get(), bytes, size_t(input.size())) != ARCHIVE_OK)
            throw BookLoadError(uiTr("漫画压缩包格式不符或目录损坏"));
        // Solid archives need a sequential pass. Store just the encoded images in a
        // single private auto-removing file. No archive entry becomes a disk path.
        archive_entry *entry = nullptr;
        QByteArray chunk(65536, Qt::Uninitialized);
        int status;
        while ((status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK || status == ARCHIVE_WARN) {
            if (!entry || archive_entry_filetype(entry) != AE_IFREG) continue;
            const char *name = archive_entry_pathname_utf8(entry);
            const auto key = name ? QString::fromUtf8(name) : QString::fromLocal8Bit(archive_entry_pathname(entry));
            if (key.isEmpty() || key.contains(QStringLiteral("__MACOSX")) || QFileInfo(key).fileName().startsWith(QLatin1Char('.'))) continue;
            const bool meta = key.endsWith(QStringLiteral("comicinfo.xml"), Qt::CaseInsensitive);
            const bool probe = !meta && !isImageEntry(key);
            if ((probe && !unnamedImage(key)) || store->entries.contains(key)) continue;
            if (archive_entry_is_encrypted(entry) > 0) throw BookLoadError(uiTr("不支持加密漫画压缩包"));
            const auto start = store->encoded.pos();
            if (store->names.size() >= 50000 || archive_entry_size(entry) > 128LL * 1024 * 1024)
                throw BookLoadError(uiTr("漫画图片过大或页数超出限制"));
            QByteArray xml;
            bool bad = false;
            while (true) {
                const auto n = archive_read_data(reader.get(), chunk.data(), size_t(chunk.size()));
                if (n == 0) break;
                if (n < 0) {
                    if (archive_read_data_skip(reader.get()) < ARCHIVE_WARN)
                        throw BookLoadError(uiTr("无法读取漫画图片 %1，请检查压缩方式或分卷是否齐全").arg(key));
                    bad = true;
                    break;
                }
                if (probe && store->encoded.pos() == start && !ResourcePool::looksLikeImage(chunk.left(qMin<qsizetype>(512, n)))) {
                    archive_read_data_skip(reader.get());
                    bad = true;
                    break;
                }
                if (meta) {
                    if (xml.size() + n > 1024 * 1024) throw BookLoadError(uiTr("ComicInfo 元数据过大"));
                    xml.append(chunk.constData(), qsizetype(n));
                } else if (store->encoded.pos() - start + n > 128LL * 1024 * 1024
                           || store->encoded.pos() + n > 3LL * 1024 * 1024 * 1024
                           || store->encoded.write(chunk.constData(), n) != n)
                    throw BookLoadError(uiTr("无法缓存漫画页面，文件过大或临时目录空间不足"));
            }
            if (bad) {
                if (meta || probe) continue;
                // Keep subsequent page numbers and their annotations stable.
                store->entries.insert(key, {start, 0});
                store->names.append(key);
            } else if (meta) {
                info.parse(xml, book);
            } else if (store->encoded.pos() > start) {
                store->entries.insert(key, {start, store->encoded.pos() - start});
                store->names.append(key);
            }
        }
        if (status != ARCHIVE_EOF) throw BookLoadError(uiTr("漫画目录或分卷不完整"));
    }
    if (store->names.isEmpty() || (store->encoded.isOpen() && !store->encoded.flush()))
        throw BookLoadError(uiTr("没有找到可读漫画图片，或压缩方式不受支持"));
    std::sort(store->names.begin(), store->names.end(), naturalLess);
    book.comicPages = store->names;
    info.apply(book);
    book.imagePage = [store](int index) { return store->read(index); };
    book.previewPage = [store](int index, int edge) { return store->read(index, qBound(16, edge, 4096)); };
    for (int i = 0; i < book.comicPages.size() && book.cover.isEmpty(); ++i) {
        const auto first = book.previewPage((i + info.cover) % book.comicPages.size(), 1200);
        if (!first.isNull()) {
            QBuffer cover(&book.cover);
            cover.open(QIODevice::WriteOnly);
            first.scaled(800, 1200, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&cover, "PNG");
        }
    }
    if (book.cover.isEmpty()) throw BookLoadError(uiTr("压缩包里没有可解码的图片"));
    return book;
#endif
}

} // namespace mread
