#include "LocalDictionary.h"
#include "TextUtils.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QtEndian>
#include <zlib.h>

namespace mread {
namespace {
struct EnglishLexicon {
    QFile data;
    quint32 heads = 0, entries = 0, variants = 0, reverse = 0;

    EnglishLexicon()
    {
        const auto dir = QCoreApplication::applicationDirPath();
        QString filename = dir + QStringLiteral("/English.lex");
#ifdef Q_OS_MACOS
        if (!QFileInfo::exists(filename)) filename = dir + QStringLiteral("/../Resources/English.lex");
#elif defined(Q_OS_LINUX)
        if (!QFileInfo::exists(filename)) filename = dir + QStringLiteral("/../share/moread/English.lex");
#endif
        data.setFileName(filename);
        if (!data.open(QIODevice::ReadOnly)) return;
        const auto header = data.read(24);
        if (header.size() != 24 || !header.startsWith("MRLEX2\r\n")) return;
        const auto total = qFromLittleEndian<quint32>(header.constData() + 12);
        const auto count = qFromLittleEndian<quint32>(header.constData() + 8);
        const auto forms = qFromLittleEndian<quint32>(header.constData() + 16);
        const auto glosses = qFromLittleEndian<quint32>(header.constData() + 20);
        if (!count || qint64(count) + forms + glosses != total || 28 + 4LL * total >= data.size()) return;
        variants = forms;
        reverse = glosses;
        entries = total;
        heads = count;
    }

    QByteArray find(QByteArrayView key)
    {
        quint32 lo = 0, hi = entries;
        while (lo < hi) {
            const auto mid = lo + (hi - lo) / 2;
            if (!data.seek(24 + 4LL * mid)) return {};
            const auto bounds = data.read(8);
            if (bounds.size() != 8) return {};
            const auto start = qFromLittleEndian<quint32>(bounds.constData());
            const auto end = qFromLittleEndian<quint32>(bounds.constData() + 4);
            if (end <= start || end > data.size() || end - start > 32768 || !data.seek(start)) return {};
            const auto record = data.read(end - start);
            const auto tab = record.indexOf('\t');
            if (tab <= 0) return {};
            const int where = key.compare(QByteArrayView(record).first(tab));
            if (where == 0) return record.mid(tab + 1);
            if (where < 0) hi = mid;
            else lo = mid + 1;
        }
        return {};
    }
};

// A dictzip file is a gzip member with an optional random-access header.
// Unpack the selected file once into a private, seekable, auto-removed file.
// Memory usage remains bounded even for a large dictionary.
struct StarFile {
    QFile ordinary;
    QTemporaryFile unpacked;

    QFile *open(const QString &path, const QString &suffix, qint64 limit, const std::stop_token &stop)
    {
        ordinary.setFileName(path);
        if (ordinary.open(QIODevice::ReadOnly)) return ordinary.size() <= limit ? &ordinary : nullptr;
        ordinary.setFileName(path + suffix);
        if (!ordinary.open(QIODevice::ReadOnly) || !unpacked.open()) return nullptr;
        z_stream stream{};
        if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK) return nullptr;
        const auto cleanup = qScopeGuard([&] { inflateEnd(&stream); });
        QByteArray input(64 * 1024, Qt::Uninitialized), output(input.size(), Qt::Uninitialized);
        while (!stop.stop_requested()) {
            if (!stream.avail_in) {
                const auto n = ordinary.read(input.data(), input.size());
                if (n <= 0) return nullptr;
                stream.avail_in = uInt(n);
                stream.next_in = reinterpret_cast<Bytef *>(input.data());
            }
            stream.next_out = reinterpret_cast<Bytef *>(output.data());
            stream.avail_out = uInt(output.size());
            const int state = inflate(&stream, Z_NO_FLUSH);
            if (state != Z_OK && state != Z_STREAM_END) return nullptr;
            const auto n = output.size() - stream.avail_out;
            if (unpacked.pos() + n > limit || unpacked.write(output.constData(), n) != n) return nullptr;
            if (state == Z_STREAM_END) return unpacked.flush() && unpacked.seek(0) ? &unpacked : nullptr;
        }
        return nullptr;
    }
};

bool readTerm(QFile &index, QByteArray &key)
{
    char ch;
    key.clear();
    while (index.getChar(&ch)) {
        if (!ch) return !key.isEmpty();
        if (key.size() >= 1024) return false;
        key += ch;
    }
    return false;
}

bool textFields(const QByteArray &payload, const QByteArray &sequence, QString &out)
{
    qsizetype start = 0;
    int index = 0;
    QStringList fields;
    while (start < payload.size()) {
        if (++index > 128) return false;
        if (!sequence.isEmpty() && index > sequence.size()) return false;
        const char type = sequence.isEmpty() ? payload.at(start++) : sequence.at(index - 1);
        const bool binary = type >= 'A' && type <= 'Z';
        if (!binary && (type < 'a' || type > 'z')) return false;
        const bool last = !sequence.isEmpty() && index == sequence.size();
        qsizetype end = payload.size();
        if (!last && binary) {
            if (start + 4 > end) return false;
            const auto bytes = qFromBigEndian<quint32>(payload.constData() + start);
            start += 4;
            if (bytes > payload.size() - start) return false;
            end = start + bytes;
        } else if (!last) {
            end = payload.indexOf('\0', start);
            if (end < 0) {
                if (!sequence.isEmpty()) return false;
                end = payload.size();
            }
        }
        // Display textual definitions only. Embedded media, links and scripts
        // in dictionary-specific markup are never executed.
        if (!binary && type != 'r') {
            auto field = QString::fromUtf8(payload.constData() + start, end - start).remove(QChar::Null).trimmed();
            if (type == 'h' || type == 'x' || type == 'g' || type == 'k') field = htmlToPlainText(field);
            if (!field.isEmpty()) {
                if (type == 't' && !field.startsWith(QLatin1Char('/'))) field = QLatin1Char('/') + field + QLatin1Char('/');
                fields.append(field);
            }
        }
        start = end + int(!last && !binary);
    }
    out = fields.join(QLatin1Char('\n'));
    return true;
}
} // namespace

QVariantMap dictionaryInfo()
{
    const EnglishLexicon lex;
    return {{QStringLiteral("heads"), lex.heads}, {QStringLiteral("variants"), lex.variants},
            {QStringLiteral("reverse"), lex.reverse}, {QStringLiteral("path"), lex.data.fileName()}};
}

QString englishDefinition(const QString &key)
{
    if (key.isEmpty() || key.size() > 96) return {};
    static const QMap<QString, QString> everyday = {
        {QStringLiteral("你好"), QStringLiteral("hello · hi")},
        {QStringLiteral("早上好"), QStringLiteral("good morning")},
        {QStringLiteral("谢谢"), QStringLiteral("thank you · thanks")},
        {QStringLiteral("再见"), QStringLiteral("goodbye · see you")},
        {QStringLiteral("中文"), QStringLiteral("Chinese")},
        {QStringLiteral("英语"), QStringLiteral("English")},
        {QStringLiteral("离线"), QStringLiteral("offline")},
        {QStringLiteral("翻译"), QStringLiteral("translate · translation · interpret")},
        {QStringLiteral("词典"), QStringLiteral("dictionary · lexicon")},
        {QStringLiteral("阅读"), QStringLiteral("read · reading")},
        {QStringLiteral("苹果"), QStringLiteral("apple")},
        {QStringLiteral("书"), QStringLiteral("book")},
        {QStringLiteral("书籍"), QStringLiteral("books · publications")}
    };
    if (everyday.contains(key)) return QStringLiteral("〔日常汉英〕\n%1\n%2").arg(key, everyday.value(key));
    EnglishLexicon lexicon;
    auto result = lexicon.find(key.toUtf8());
    if (result.isEmpty() && key.endsWith(QStringLiteral("'s"))) result = lexicon.find(key.chopped(2).toUtf8());
    if (result.isEmpty() && key.contains(QStringLiteral("- "))) {
        auto joined = key;
        result = lexicon.find(joined.replace(QStringLiteral("- "), QStringLiteral("-")).toUtf8());
        if (result.isEmpty()) result = lexicon.find(joined.remove(QLatin1Char('-')).toUtf8());
    }
    // Some PDF text layers insert one space per glyph.
    if (result.isEmpty() && key.contains(QLatin1Char(' '))) {
        static const QRegularExpression spaced(QStringLiteral("^(?:[a-z\\p{Han}] ){1,}[a-z\\p{Han}]$"));
        if (spaced.match(key).hasMatch()) result = lexicon.find(QString(key).remove(QLatin1Char(' ')).toUtf8());
    }
    if (result.startsWith('@')) result = lexicon.find(QByteArrayView(result).sliced(1));
    if (result.isEmpty()) return {};
    if (key.front().script() == QChar::Script_Han)
        return QStringLiteral("〔汉英反查 · ECDICT〕\n%1\n%2").arg(key, QString::fromUtf8(result));
    const auto supplement = key == QStringLiteral("hello") ? QStringLiteral("\n你好，您好（问候语）")
                          : key == QStringLiteral("offline") ? QStringLiteral("\n离线的，未联网的") : QString();
    return QStringLiteral("〔英汉词典 · ECDICT〕\n") + QString::fromUtf8(result) + supplement;
}

QString importStarDict(const QString &path, const QString &header, const std::stop_token &stop, const DictionarySink &add)
{
    const auto invalid = QStringLiteral("StarDict 词典数据不完整或格式有误，已保留原词典");
    if (!header.startsWith(QStringLiteral("StarDict"))) return invalid;
    const auto sequence = QRegularExpression(QStringLiteral("(?m)^sametypesequence=([^\\s]+)")).match(header).captured(1).toLatin1();
    const auto expected = QRegularExpression(QStringLiteral("(?m)^wordcount=(\\d+)")).match(header).captured(1).toLongLong();
    const bool wide = header.contains(QStringLiteral("idxoffsetbits=64"));
    const auto base = path.left(path.size() - 4);
    StarFile idx, dict;
    auto *index = idx.open(base + QStringLiteral(".idx"), QStringLiteral(".gz"), 256LL << 20, stop);
    auto *data = dict.open(base + QStringLiteral(".dict"), QStringLiteral(".dz"), 2LL << 30, stop);
    if (!index || !data)
        return QStringLiteral("请将同名的 .ifo、.idx 或 .idx.gz、.dict 或 .dict.dz 放在同一目录，并检查文件是否完整");
    struct Record { qint64 offset; quint32 length; };
    QFile synonyms(base + QStringLiteral(".syn"));
    if (synonyms.exists() && !synonyms.open(QIODevice::ReadOnly)) return invalid;
    QVector<Record> records;
    auto entry = [&](const QByteArray &key, Record value) {
        if (!data->seek(value.offset)) return false;
        const auto raw = data->read(value.length);
        QString text;
        return raw.size() == value.length && textFields(raw, sequence, text) && add(QString::fromUtf8(key), std::move(text));
    };
    qint64 count = 0;
    QByteArray key;
    while (!index->atEnd()) {
        if (stop.stop_requested() || !readTerm(*index, key)) return invalid;
        const int n = wide ? 12 : 8;
        const auto bytes = index->read(n);
        if (bytes.size() != n) return invalid;
        const quint64 offset = wide ? qFromBigEndian<quint64>(bytes.constData()) : qFromBigEndian<quint32>(bytes.constData());
        const auto length = qFromBigEndian<quint32>(bytes.constData() + n - 4);
        if (offset > quint64(data->size()) || length > 2097152 || offset + length > quint64(data->size())) return invalid;
        const Record value{qint64(offset), length};
        if (!entry(key, value)) return invalid;
        if (synonyms.isOpen()) records.append(value);
        ++count;
    }
    if ((expected > 0 && count != expected) || index->error() != QFileDevice::NoError) return invalid;
    while (synonyms.isOpen() && !synonyms.atEnd()) {
        if (stop.stop_requested() || !readTerm(synonyms, key)) return invalid;
        const auto bytes = synonyms.read(4);
        if (bytes.size() != 4) return invalid;
        const auto n = qFromBigEndian<quint32>(bytes.constData());
        if (n >= records.size() || !entry(key, records.at(n))) return invalid;
    }
    return synonyms.error() == QFileDevice::NoError ? QString() : invalid;
}
} // namespace mread
