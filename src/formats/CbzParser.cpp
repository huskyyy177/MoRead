#include "../core/BookData.h"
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
    static const QStringList exts = {
        QStringLiteral(".jpg"), QStringLiteral(".jpeg"), QStringLiteral(".png"), QStringLiteral(".webp"),
        QStringLiteral(".gif"), QStringLiteral(".bmp"),
    };
    const QString lower = name.toLower();
    for (const QString &ext : exts) {
        if (lower.endsWith(ext))
            return true;
    }
    return false;
}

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

BookData parseCbz(const QString &path)
{
    ZipArchive zip;
    QString err;
    if (!zip.open(path, &err))
        throw BookLoadError(QStringLiteral("CBZ 解析失败：%1").arg(err));

    BookData book;
    book.format = BookFormat::Cbz;
    book.sourcePath = path;
    book.fixedLayout = true;
    book.title = QFileInfo(path).completeBaseName();
    book.author = QStringLiteral("佚名");

    // Optional ComicInfo.xml metadata.
    const QString infoPath = zip.findSuffix(QStringLiteral("comicinfo.xml"));
    if (!infoPath.isEmpty()) {
        QDomDocument doc;
        const QString xml = sanitizeXmlForDom(decodeText(zip.read(infoPath)));
        if (doc.setContent(xml)) {
            const auto manga = doc.documentElement().firstChildElement(QStringLiteral("Manga")).text().trimmed();
            book.rightToLeft = manga.compare(QStringLiteral("YesAndRightToLeft"), Qt::CaseInsensitive) == 0;
            const QDomNodeList titles = doc.elementsByTagName(QStringLiteral("Title"));
            if (titles.count() > 0 && !titles.at(0).toElement().text().trimmed().isEmpty())
                book.title = titles.at(0).toElement().text().trimmed();
            QStringList writers;
            const QDomNodeList w = doc.elementsByTagName(QStringLiteral("Writer"));
            for (int i = 0; i < w.count(); ++i) {
                const QString s = w.at(i).toElement().text().trimmed();
                if (!s.isEmpty())
                    writers.append(s);
            }
            if (!writers.isEmpty())
                book.author = writers.join(QStringLiteral(" / "));
            const QDomNodeList sums = doc.elementsByTagName(QStringLiteral("Summary"));
            if (sums.count() > 0)
                book.description = sums.at(0).toElement().text().trimmed().left(500);
        }
    }

    QStringList entries;
    for (const QString &n : zip.names()) {
        if (!n.contains(QStringLiteral("__MACOSX")) && !QFileInfo(n).fileName().startsWith(QLatin1Char('.'))
            && isImageEntry(n) && zip.entrySize(n) > 0)
            entries.append(n);
    }
    std::sort(entries.begin(), entries.end(), naturalLess);
    if (entries.isEmpty())
        throw BookLoadError(QStringLiteral("CBZ 压缩包中没有图片页面"));

    // Decode just the first readable cover. Decode full pages on demand in
    // ReaderEngine and keep page numbers stable even if a later image is bad.
    for (const auto &name : std::as_const(entries)) {
        book.cover = ResourcePool::normalizeImage(zip.read(name), 1400);
        if (!book.cover.isEmpty())
            break;
    }
    if (book.cover.isEmpty())
        throw BookLoadError(QStringLiteral("CBZ 中没有可读取的图片"));
    book.comicPages = std::move(entries);
    book.comicArchive = QSharedPointer<ZipArchive>::create(std::move(zip));
    return book;
}

BookData parseComicArchive(const QString &path, BookFormat format)
{
#ifndef MOREAD_HAS_ARCHIVE
    Q_UNUSED(path);
    Q_UNUSED(format);
    throw BookLoadError(QStringLiteral("此安装包缺少 libarchive，无法读取 CBR 或 CB7"));
#else
    struct ImageStore {
        QTemporaryFile encoded;
        QHash<QString, QPair<qint64, qint64>> entries;
        QStringList names;
        QImage read(int index)
        {
            if (index < 0 || index >= names.size()) return {};
            const auto part = entries.value(names.at(index));
            if (!encoded.seek(part.first)) return {};
            QBuffer bytes;
            bytes.setData(encoded.read(part.second));
            bytes.open(QIODevice::ReadOnly);
            QImageReader reader(&bytes);
            reader.setAutoTransform(true);
            const auto size = reader.size();
            if (!size.isEmpty() && (qint64(size.width()) * size.height() > 16000000 || qMax(size.width(), size.height()) > 32760))
                reader.setScaledSize(size.scaled(4000, 4000, Qt::KeepAspectRatio).expandedTo(QSize(1,1)));
            return reader.read();
        }
    };
    auto store = std::make_shared<ImageStore>();
    if (!store->encoded.open()) throw BookLoadError(QStringLiteral("无法创建漫画临时缓存"));
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) throw BookLoadError(QStringLiteral("无法打开漫画文件"));
    const auto *bytes = input.map(0, input.size());
    if (!bytes) throw BookLoadError(QStringLiteral("无法读取漫画文件"));
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), &archive_read_free);
    if (!reader) throw BookLoadError(QStringLiteral("无法初始化漫画组件"));
    if (format == BookFormat::Cb7) archive_read_support_format_7zip(reader.get());
    else {
        archive_read_support_format_rar(reader.get());
        archive_read_support_format_rar5(reader.get());
    }
    if (archive_read_open_memory(reader.get(), bytes, size_t(input.size())) != ARCHIVE_OK)
        throw BookLoadError(QStringLiteral("漫画压缩包格式不符或目录损坏"));
    BookData book;
    book.sourcePath = path;
    book.format = format;
    book.fixedLayout = true;
    book.title = QFileInfo(path).completeBaseName();
    book.author = QStringLiteral("佚名");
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
        if ((!meta && !isImageEntry(key)) || store->entries.contains(key)) continue;
        if (archive_entry_is_encrypted(entry) > 0) throw BookLoadError(QStringLiteral("不支持加密漫画压缩包"));
        const auto start = store->encoded.pos();
        if (store->names.size() >= 50000 || archive_entry_size(entry) > 128LL * 1024 * 1024)
            throw BookLoadError(QStringLiteral("漫画图片过大或页数超出限制"));
        QByteArray xml;
        while (true) {
            const auto n = archive_read_data(reader.get(), chunk.data(), size_t(chunk.size()));
            if (n == 0) break;
            if (n < 0) throw BookLoadError(QStringLiteral("无法读取漫画图片 %1").arg(key));
            if (meta) {
                if (xml.size() + n > 1024 * 1024) throw BookLoadError(QStringLiteral("ComicInfo 元数据过大"));
                xml.append(chunk.constData(), qsizetype(n));
            } else if (store->encoded.pos() - start + n > 128LL * 1024 * 1024
                       || store->encoded.pos() + n > 3LL * 1024 * 1024 * 1024
                       || store->encoded.write(chunk.constData(), n) != n)
                throw BookLoadError(QStringLiteral("无法缓存漫画页面，文件过大或临时目录空间不足"));
        }
        if (meta) {
            QDomDocument doc;
            if (doc.setContent(sanitizeXmlForDom(decodeText(xml)))) {
                const auto field = [&](const char *id) { return doc.documentElement().firstChildElement(QString::fromLatin1(id)).text().trimmed(); };
                if (!field("Title").isEmpty()) book.title = field("Title");
                if (!field("Writer").isEmpty()) book.author = field("Writer");
                book.description = field("Summary").left(500);
                book.rightToLeft = field("Manga").compare(QStringLiteral("YesAndRightToLeft"), Qt::CaseInsensitive) == 0;
            }
        } else if (store->encoded.pos() > start) {
            store->entries.insert(key, {start, store->encoded.pos() - start});
            store->names.append(key);
        }
    }
    if (status != ARCHIVE_EOF || store->names.isEmpty() || !store->encoded.flush())
        throw BookLoadError(QStringLiteral("没有找到可读漫画图片，或压缩方式不受支持"));
    std::sort(store->names.begin(), store->names.end(), naturalLess);
    book.comicPages = store->names;
    book.imagePage = [store](int index) { return store->read(index); };
    for (int i = 0; i < book.comicPages.size() && book.cover.isEmpty(); ++i) {
        const auto first = book.imagePage(i);
        if (!first.isNull()) {
            QBuffer cover(&book.cover);
            cover.open(QIODevice::WriteOnly);
            first.scaled(800, 1200, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&cover, "PNG");
        }
    }
    if (book.cover.isEmpty()) throw BookLoadError(QStringLiteral("压缩包里没有可解码的图片"));
    return book;
#endif
}

} // namespace mread
