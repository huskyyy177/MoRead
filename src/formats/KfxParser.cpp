#include "../core/BookLoader.h"
#include "../core/TextUtils.h"
#include "../core/ZipArchive.h"

#include <algorithm>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QtEndian>

namespace mread {
namespace {
// Binary Ion 1.0 uses a final high bit for variable-length integers.
// We retain shared YJ symbol numbers, so local references survive without
// converting the document into JSON or executing any document content.
struct Ion {
    int type = 0;
    quint64 number = 0;
    QString text;
    QList<Ion> items;
    QMap<quint32, Ion> fields;

    const Ion &field(quint32 key) const
    {
        static const Ion empty;
        const auto it = fields.constFind(key);
        return it == fields.constEnd() ? empty : it.value();
    }
    QString id() const {
        if (type == 7 && !text.isEmpty()) return text;
        return type == 7 || type == 2 ? QStringLiteral("$") + QString::number(number) : text;
    }
    void resolve(const QMap<quint64, QString> &symbols)
    {
        if (type == 7) text = symbols.value(number);
        for (auto &child : items) child.resolve(symbols);
        for (auto &child : fields) child.resolve(symbols);
    }
};

[[noreturn]] void malformed()
{
    throw BookLoadError(QStringLiteral("KFX 容器或 Ion 结构不完整"));
}
struct IonStream {
    QByteArrayView data;
    qsizetype pos = 0;
    int count = 0;

    quint8 byte(qsizetype end)
    {
        if (pos >= end) malformed();
        return quint8(data.at(pos++));
    }
    quint32 varUInt(qsizetype end)
    {
        quint32 n = 0;
        for (int i = 0; i < 5; ++i) {
            const quint8 v = byte(end);
            if (n > (0xffffffffu >> 7)) malformed();
            n = (n << 7) | quint32(v & 127);
            if (v & 128) return n;
        }
        malformed();
    }
    Ion parse(qsizetype end, int depth)
    {
        if (depth > 64 || ++count > 1500000) malformed();
        const quint8 descriptor = byte(end);
        const int type = descriptor >> 4;
        const int scale = descriptor & 15;
        if (scale == 15) return {};
        if (type == 1) return Ion{1, quint64(scale == 1)};
        const qsizetype size = scale == 14 || (type == 13 && scale == 1) ? varUInt(end) : scale;
        if (size > end - pos) malformed();
        const qsizetype stop = pos + size;
        Ion result;
        result.type = type;
        if (type == 2 || type == 7) {
            if (size > 8) malformed();
            while (pos < stop) result.number = (result.number << 8) + byte(stop);
        } else if (type == 8) {
            result.text = QString::fromUtf8(data.data() + pos, size);
        } else if (type == 11 || type == 12) {
            while (pos < stop) {
                auto child = parse(stop, depth + 1);
                if (child.type) result.items.append(std::move(child));
            }
        } else if (type == 13) {
            while (pos < stop) {
                const auto field = varUInt(stop);
                auto child = parse(stop, depth + 1);
                if (child.type) result.fields.insert(field, std::move(child));
            }
        } else if (type == 14) {
            const auto skip = varUInt(stop);
            if (skip >= stop - pos) malformed();
            pos += skip;
            result = parse(stop, depth + 1);
            if (pos != stop) malformed();
        }
        pos = stop;
        return result;
    }
    Ion read()
    {
        if (data.size() >= 4 && data.first(4) == QByteArrayView("\xe0\x01\x00\xea", 4)) pos = 4;
        return parse(data.size(), 0);
    }
};
QByteArrayView sub(QByteArrayView bytes, quint64 pos, quint64 size)
{
    if (pos > quint64(bytes.size()) || size > quint64(bytes.size()) - pos) malformed();
    return bytes.sliced(qsizetype(pos), qsizetype(size));
}
quint32 u32(QByteArrayView bytes, qsizetype offset)
{
    return qFromLittleEndian<quint32>(sub(bytes, offset, 4).data());
}
void requirePlain(const Ion &header)
{
    if (header.type != 13) malformed();
    if (header.field(411).number != 0)
        throw BookLoadError(QStringLiteral("不支持带 DRM 的 KFX 文件"));
    if (header.field(410).number != 0)
        throw BookLoadError(QStringLiteral("此 KFX 使用了不支持的容器压缩方式"));
}
}

BookData parseKfx(const QString &path)
{
    BookData book;
    book.format = BookFormat::Kfx;
    book.sourcePath = path;
    ResourcePool pool(book);
    QMap<QString, Ion> sections, stories, blocks, resources;
    QMap<QString, QByteArrayView> media;
    QStringList sectionNames, order, storyOrder, blockOrder, authors;
    QString coverId;
    const auto keyOf = [](const Ion &item) { return item.id(); };
    quint64 retained = 0;
    int totalEntities = 0;
    auto consume = [&](QByteArrayView bytes) {
        if (bytes.startsWith("DRMION") || bytes.first(qMin<qsizetype>(10, bytes.size())).contains("DRMION"))
            throw BookLoadError(QStringLiteral("KFX 分卷含数字版权保护，无法打开"));
        if (!bytes.startsWith("CONT")) throw BookLoadError(QStringLiteral("缺少有效的 KFX 容器头"));
        const auto headSize = u32(bytes, 6);
        const auto header = sub(bytes, 0, headSize);
        const auto info = IonStream{sub(header, u32(header, 10), u32(header, 14))}.read();
        requirePlain(info);
        const auto index = sub(header, info.field(413).number, info.field(414).number);
        if (index.size() % 24 || (totalEntities += index.size() / 24) > 100000) malformed();
        QMap<quint64, QString> symbols;
        // The local symbol table commonly imports YJ_symbols and then assigns
        // names for stories, media locations and sections.
        if (info.field(416).number) {
            const auto symbolDoc = IonStream{sub(header, info.field(415).number, info.field(416).number)}.read();
            quint64 next = 10;
            for (const auto &import : symbolDoc.field(6).items) next += import.field(8).number;
            for (const auto &name : symbolDoc.field(7).items) symbols.insert(next++, name.text);
        }
        const auto keyFor = [&](quint64 id) { return symbols.value(id, QStringLiteral("$") + QString::number(id)); };
        for (qsizetype i = 0; i < index.size(); i += 24) {
            const quint32 fid = u32(index, i), type = u32(index, i + 4);
            if (type != 145 && type != 259 && type != 260 && type != 164 && type != 417
                && type != 490 && type != 538 && type != 258) continue;
            const auto offset = qFromLittleEndian<quint64>(index.data() + i + 8);
            const auto length = qFromLittleEndian<quint64>(index.data() + i + 16);
            const auto entity = sub(bytes.sliced(headSize), offset, length);
            if (!entity.startsWith("ENTY")) malformed();
            const auto prefix = u32(entity, 6);
            if (prefix < 10 || prefix > entity.size()) malformed();
            if (prefix > 10) requirePlain(IonStream{sub(entity, 10, prefix - 10)}.read());
            const auto body = entity.sliced(prefix);
            if (type == 417) {
                if (body.size() <= 64 * 1024 * 1024) media.insert(keyFor(fid), body);
                continue;
            }
            if ((retained += body.size()) > 128u * 1024 * 1024) throw BookLoadError(QStringLiteral("KFX 正文过大"));
            auto content = IonStream{body}.read();
            // Local symbol numbers can mean different things in each volume.
            // Resolve references before merging the fragments into one book.
            if (!symbols.isEmpty()) content.resolve(symbols);
            const auto key = [&](int id) {
                const auto named = keyOf(content.field(id));
                return named.isEmpty() ? keyFor(fid) : named;
            };
            switch (type) {
            case 538:
            case 258:
                for (const auto &reading : content.field(169).items)
                    for (const auto &s : reading.field(170).items) {
                        const auto section = s.type == 13 ? keyOf(s.field(174)) : keyOf(s);
                        if (!section.isEmpty()) order.append(section);
                    }
                break;
            case 490:
                for (const auto &group : content.field(491).items) {
                    if (group.field(495).text != QStringLiteral("kindle_title_metadata")) continue;
                    for (const auto &pair : group.field(258).items) {
                        const auto name = pair.field(492).text, value = pair.field(307).text.trimmed();
                        if (name == QStringLiteral("title")) book.title = value;
                        if (name == QStringLiteral("author") && !authors.contains(value)) authors.append(value);
                        if (name == QStringLiteral("cover_image")) coverId = value;
                        if (name == QStringLiteral("language")) book.language = value;
                        if (name == QStringLiteral("publisher")) book.publisher = value;
                        if (name == QStringLiteral("description")) book.description = htmlToPlainText(value);
                        if (name == QStringLiteral("isbn")) book.isbn = value;
                    }
                }
                break;
            case 164: resources.insert(key(175), content); break;
            case 259: storyOrder.append(key(176)); stories.insert(storyOrder.last(), content); break;
            case 260: sectionNames.append(key(174)); sections.insert(sectionNames.last(), content); break;
            case 145: blockOrder.append(key(4)); blocks.insert(blockOrder.last(), content); break;
            }
        }
    };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw BookLoadError(QStringLiteral("无法打开 KFX 文件"));
    QList<QByteArray> volumes; // Own the media views until all images have been resolved.
    if (file.peek(4).startsWith("PK")) {
        file.close();
        ZipArchive zip;
        QString error;
        if (!zip.open(path, &error)) throw BookLoadError(QStringLiteral("KFX 分卷包打不开 · ") + error);
        QStringList names = zip.names();
        std::sort(names.begin(), names.end());
        qint64 bytes = 0;
        for (const auto &name : std::as_const(names)) {
            if (name.contains(QStringLiteral("__MACOSX")) || QFileInfo(name).fileName().startsWith(QLatin1Char('.'))) continue;
            const auto ext = QFileInfo(name).suffix().toLower();
            if (ext != u"kfx" && ext != u"azw" && ext != u"azw8" && ext != u"res" && ext != u"azw9" && ext != u"ion") continue;
            const auto size = zip.entrySize(name);
            if (size <= 0) continue;
            if (volumes.size() >= 256 || (bytes += size) > (384LL << 20))
                throw BookLoadError(QStringLiteral("KFX 分卷数量或大小超过上限"));
            bool ok = false;
            auto data = zip.read(name, &ok);
            if (!ok) throw BookLoadError(QStringLiteral("缺失或不可读取的 KFX 分卷 · ") + name);
            if (!data.startsWith("CONT") && !data.left(12).contains("DRMION") && ext != u"kfx") continue;
            volumes.append(std::move(data));
            consume(volumes.constLast());
        }
        if (volumes.isEmpty()) throw BookLoadError(QStringLiteral("压缩包中没有可读的 KFX 主卷或资源卷"));
    } else {
        const auto *memory = reinterpret_cast<const char *>(file.map(0, file.size()));
        if (!memory) throw BookLoadError(QStringLiteral("无法读取 KFX 文件"));
        consume(QByteArrayView(memory, file.size()));
    }
    const auto locateImage = [&](const QString &key) {
        QString location = key;
        for (int level = 0; level < 8; ++level) {
            if (media.contains(location)) return media.value(location);
            if (!resources.contains(location)) break;
            const auto &value = resources.constFind(location).value().field(165);
            location = value.type == 13 ? keyOf(value.field(165)) : keyOf(value);
            if (location.isEmpty()) break;
        }
        return QByteArrayView();
    };
    if (!coverId.isEmpty()) {
        auto cover = locateImage(coverId);
        if (!cover.isEmpty()) book.cover = ResourcePool::normalizeImage(QByteArray(cover.data(), cover.size()), 1400);
    }
    book.author = authors.join(QStringLiteral(" / "));
    QSet<QString> seenStories, seenSections;
    QHash<QString, QString> loadedImages;
    int missing = 0;
    int visits = 0;
    std::function<QString(const Ion &, int)> render;
    render = [&](const Ion &node, int depth) -> QString {
        if (depth > 64 || ++visits > 2000000) malformed();
        if (node.type == 8) return node.text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        QString result;
        if (node.type == 11 || node.type == 12) {
            for (const auto &part : node.items) result += render(part, depth + 1);
            return result;
        }
        if (node.field(159).number == 271 || node.field(175).type) {
            const auto name = keyOf(node.field(175));
            if (!loadedImages.contains(name)) {
                const auto view = locateImage(name);
                if (!view.isEmpty() && view.size() < 32 * 1024 * 1024) {
                    const QByteArray img(view.data(), view.size());
                    loadedImages.insert(name, pool.addImage(img));
                    if (book.cover.isEmpty()) book.cover = ResourcePool::normalizeImage(img, 1400);
                }
            }
            const auto url = loadedImages.value(name);
            if (!url.isEmpty()) result = QStringLiteral("<img src=\"%1\"/>").arg(url);
        }
        const auto &text = node.field(145);
        if (text.type == 8 || text.type == 11) result += render(text, depth + 1);
        else if (text.type == 7 && blocks.contains(keyOf(text))) result += render(blocks.value(keyOf(text)).field(146), depth+1);
        else if (text.type == 13) {
            const auto block = blocks.value(keyOf(text.field(4)));
            const auto &list = block.field(146).items;
            if (text.field(403).number < quint64(list.size())) result += render(list.at(qsizetype(text.field(403).number)), depth + 1);
            else ++missing;
        }
        if (node.field(176).type && !node.field(146).type) {
            const auto ref = keyOf(node.field(176));
            if (stories.contains(ref) && !seenStories.contains(ref)) {
                seenStories.insert(ref);
                result += render(stories.value(ref), depth + 1);
            } else if (!stories.contains(ref)) ++missing;
        }
        for (const auto &entry : node.field(141).items) {
            const auto id = keyOf(entry);
            if ((entry.type == 7 || entry.type == 8) && stories.contains(id)) {
                if (!seenStories.contains(id)) {
                    seenStories.insert(id);
                    result += render(stories.value(id), depth + 1);
                }
            } else result += render(entry, depth + 1);
        }
        for (const auto &entry : node.field(146).items) result += render(entry, depth + 1);
        if (!result.isEmpty() && (node.field(159).number == 269 || node.field(159).number == 270))
            result = QStringLiteral("<div>") + result + QStringLiteral("</div>");
        if (result.size() > 32 * 1024 * 1024) malformed();
        return result;
    };
    auto append = [&](const QString &key, const QString &html) {
        const auto plain = htmlToPlainText(html);
        if (plain.trimmed().isEmpty() && !html.contains(QStringLiteral("<img"))) return;
        Chapter ch;
        ch.id = key;
        const auto firstLine = plain.section(QLatin1Char('\n'), 0, 0).trimmed();
        ch.title = firstLine.size() >= 2 && firstLine.size() <= 50 ? firstLine
                    : QStringLiteral("第 %1 节").arg(book.chapters.size() + 1);
        ch.html = html;
        book.wordCount += estimateWordCount(plain);
        book.chapters.append(std::move(ch));
    };
    if (order.isEmpty()) order = sectionNames;
    for (const auto &section : std::as_const(order)) {
        if (seenSections.contains(section)) continue;
        seenSections.insert(section);
        if (!sections.contains(section)) { ++missing; continue; }
        append(section, render(sections.value(section), 0));
    }
    if (book.chapters.isEmpty()) {
        for (const auto &name : std::as_const(storyOrder)) {
            if (seenStories.contains(name)) continue;
            seenStories.insert(name);
            append(name, render(stories.value(name), 0));
        }
    }
    if (book.chapters.isEmpty() && stories.isEmpty()) {
        for (const auto &name : std::as_const(blockOrder)) {
            QString combined;
            const auto block = blocks.value(name);
            for (const auto &paragraph : block.field(146).items)
                if (paragraph.type == 8) combined += QStringLiteral("<p>") + render(paragraph, 0) + QStringLiteral("</p>");
            append(name, combined);
        }
    }
    if (missing > 0) throw BookLoadError(QStringLiteral("KFX 缺少正文分卷或引用的内容片段"));
    if (book.chapters.isEmpty()) throw BookLoadError(QStringLiteral("此 KFX 容器没有可独立阅读的正文"));
    if (book.title.isEmpty()) book.title = QFileInfo(path).completeBaseName();
    addHeadingOutline(book);
    return book;
}
} // namespace mread
