#include "ZipArchive.h"
#include "TextUtils.h"

#include <QFile>
#include <QBuffer>
#include <QtEndian>
#include <zlib.h>

namespace mread {

namespace {
constexpr quint32 kLocalSig = 0x04034b50;
constexpr quint32 kCentralSig = 0x02014b50;
constexpr quint32 kEocdSig = 0x06054b50;
constexpr quint32 kZip64EocdSig = 0x06064b50;
constexpr quint32 kZip64LocatorSig = 0x07064b50;
constexpr quint64 kMaxEntrySize = 512ull * 1024 * 1024;
} // namespace

bool ZipArchive::open(const QString &filePath, QString *error)
{
    *this = ZipArchive();
    auto file = QSharedPointer<QFile>::create(filePath);
    if (!file->open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法打开文件：%1").arg(file->errorString());
        return false;
    }
    const qint64 length = file->size();
    if (length >= 16 * 1024 * 1024) {
        if (auto *ptr = file->map(0, length)) {
            m_mapping = file;
            m_data = QByteArray::fromRawData(reinterpret_cast<const char *>(ptr), length);
            return parseDirectory(error);
        }
        if (length > qint64(kMaxEntrySize)) {
            if (error)
                *error = QStringLiteral("无法映射大型 ZIP 文件");
            return false;
        }
    }
    m_data = file->readAll();
    return parseDirectory(error);
}

bool ZipArchive::openFromData(const QByteArray &data, QString *error)
{
    *this = ZipArchive();
    m_data = data;
    return parseDirectory(error);
}

bool ZipArchive::parseDirectory(QString *error)
{
    const QByteArray &data = m_data;
    auto invalid = [&] {
        if (error)
            *error = QStringLiteral("ZIP 目录损坏或不完整");
        m_entries.clear();
        m_foldedNames.clear();
        return false;
    };
    if (data.size() < 22) {
        if (error)
            *error = QStringLiteral("不是有效的 ZIP/EPUB 文件（文件过小）");
        return false;
    }

    const char *base = data.constData();
    const qsizetype size = data.size();
    const qsizetype minPos = qMax<qsizetype>(0, size - (22 + 65535));
    qsizetype eocd = -1;
    for (qsizetype i = size - 22; i >= minPos; --i) {
        if (readLe32(base + i) == kEocdSig) {
            const quint16 commentLen = readLe16(base + i + 20);
            if (i + 22 + commentLen <= size) {
                eocd = i;
                break;
            }
        }
    }
    if (eocd < 0) {
        if (error)
            *error = QStringLiteral("不是有效的 ZIP/EPUB 文件（找不到中央目录）");
        return false;
    }

    quint64 entryCount = readLe16(base + eocd + 10);
    quint64 cdSize = readLe32(base + eocd + 12);
    quint64 cdOffset = readLe32(base + eocd + 16);

    if (readLe16(base + eocd + 4) != 0 || readLe16(base + eocd + 6) != 0)
        return invalid();
    if (entryCount == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
        if (eocd >= 20 && readLe32(base + eocd - 20) == kZip64LocatorSig) {
            const quint64 z64Off = static_cast<quint64>(qFromLittleEndian<quint64>(base + eocd - 12));
            if (eocd >= 76 && z64Off <= static_cast<quint64>(eocd - 76)
                && readLe32(base + z64Off) == kZip64EocdSig) {
                entryCount = qFromLittleEndian<quint64>(base + z64Off + 32);
                cdSize = qFromLittleEndian<quint64>(base + z64Off + 40);
                cdOffset = qFromLittleEndian<quint64>(base + z64Off + 48);
            }
        }
    }

    if (cdOffset > quint64(eocd) || cdSize > quint64(eocd) - cdOffset || entryCount > 200000)
        return invalid();
    m_directoryOffset = cdOffset;
    const quint64 end = cdOffset + cdSize;

    quint64 pos = cdOffset;
    for (quint64 i = 0; i < entryCount; ++i) {
        if (pos + 46 > end || readLe32(base + pos) != kCentralSig)
            return invalid();
        const quint16 flags = readLe16(base + pos + 8);
        Entry e;
        e.method = readLe16(base + pos + 10);
        e.crc = readLe32(base + pos + 16);
        e.compressedSize = readLe32(base + pos + 20);
        e.uncompressedSize = readLe32(base + pos + 24);
        const quint16 nameLen = readLe16(base + pos + 28);
        const quint16 extraLen = readLe16(base + pos + 30);
        const quint16 commentLen = readLe16(base + pos + 32);
        e.localHeaderOffset = readLe32(base + pos + 42);
        e.encrypted = (flags & 0x0001) != 0;

        if (pos + 46 + nameLen + extraLen + commentLen > end)
            return invalid();
        e.rawName = QByteArray(base + pos + 46, nameLen);
        const QString decoded = (flags & 0x0800) ? QString::fromUtf8(e.rawName) : decodeText(e.rawName);
        e.name = cleanZipPath(decoded);
        if (decoded != e.name || decoded.contains(QChar::Null))
            m_nonCanonical = true;

        // ZIP64 extra field
        if (e.uncompressedSize == 0xFFFFFFFFu || e.compressedSize == 0xFFFFFFFFu
            || e.localHeaderOffset == 0xFFFFFFFFu) {
            const char *extra = base + pos + 46 + nameLen;
            int off = 0;
            while (off + 4 <= extraLen) {
                const quint16 id = readLe16(extra + off);
                const quint16 len = readLe16(extra + off + 2);
                if (id == 0x0001 && off + 4 + len <= extraLen) {
                    int fp = off + 4;
                    if (e.uncompressedSize == 0xFFFFFFFFu && fp + 8 <= off + 4 + len) {
                        e.uncompressedSize = qFromLittleEndian<quint64>(extra + fp);
                        fp += 8;
                    }
                    if (e.compressedSize == 0xFFFFFFFFu && fp + 8 <= off + 4 + len) {
                        e.compressedSize = qFromLittleEndian<quint64>(extra + fp);
                        fp += 8;
                    }
                    if (e.localHeaderOffset == 0xFFFFFFFFu && fp + 8 <= off + 4 + len) {
                        e.localHeaderOffset = qFromLittleEndian<quint64>(extra + fp);
                    }
                    break;
                }
                off += 4 + len;
            }
        }

        if (!e.name.isEmpty() && !e.name.endsWith(QLatin1Char('/'))) {
            const QString key = e.name.toLower();
            if (m_foldedNames.contains(key))
                m_nonCanonical = true;
            m_entries.insert(e.name, e);
            m_foldedNames.insert(key, e.name);
        }
        pos += 46 + nameLen + extraLen + commentLen;
    }

    m_valid = !m_entries.isEmpty();
    if (!m_valid && error)
        *error = QStringLiteral("ZIP 压缩包为空");
    return m_valid;
}

const ZipArchive::Entry *ZipArchive::lookup(const QString &name) const
{
    const QString key = cleanZipPath(name);
    auto it = m_entries.constFind(key);
    if (it == m_entries.cend())
        it = m_entries.constFind(m_foldedNames.value(key.toLower()));
    return it == m_entries.cend() ? nullptr : &it.value();
}

bool ZipArchive::contains(const QString &name) const
{
    return lookup(name) != nullptr;
}

QStringList ZipArchive::names() const
{
    return m_entries.keys();
}

qint64 ZipArchive::entrySize(const QString &name) const
{
    const Entry *e = lookup(name);
    return e && e->uncompressedSize <= quint64(std::numeric_limits<qint64>::max()) ? qint64(e->uncompressedSize) : -1;
}

QString ZipArchive::findSuffix(const QString &suffix) const
{
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
        if (it.key().endsWith(suffix, Qt::CaseInsensitive))
            return it.key();
    }
    return {};
}

QByteArray ZipArchive::read(const QString &name, bool *ok) const
{
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    const bool success = extractTo(name, buffer, kMaxEntrySize);
    if (ok)
        *ok = success;
    return success ? data : QByteArray();
}

bool ZipArchive::extractTo(const QString &name, QIODevice &out, quint64 maxSize) const
{
    const Entry *e = lookup(name);
    if (!e || e->encrypted || e->uncompressedSize > maxSize || !out.isWritable()
        || (e->compressedSize && e->uncompressedSize / e->compressedSize > 1200))
        return false;
    const quint64 off = e->localHeaderOffset;
    const char *base = m_data.constData();
    if (m_directoryOffset < 30 || off > m_directoryOffset - 30 || readLe32(base + off) != kLocalSig
        || readLe16(base + off + 8) != e->method || (readLe16(base + off + 6) & 1))
        return false;
    const quint16 nameLen = readLe16(base + off + 26);
    const quint16 extraLen = readLe16(base + off + 28);
    const quint64 dataOff = off + 30 + nameLen + extraLen;
    if (dataOff > m_directoryOffset || e->compressedSize > m_directoryOffset - dataOff
        || QByteArrayView(base + off + 30, nameLen) != e->rawName)
        return false;
    const char *src = base + dataOff;
    quint64 remaining = e->compressedSize;
    quint64 written = 0;
    quint32 crc = 0;
    auto write = [&](const char *bytes, uInt size) {
        if (size > e->uncompressedSize - written || out.write(bytes, size) != size)
            return false;
        crc = ::crc32(crc, reinterpret_cast<const Bytef *>(bytes), size);
        written += size;
        return true;
    };
    constexpr uInt chunkSize = 65536;
    if (e->method == 0) {
        if (remaining != e->uncompressedSize)
            return false;
        while (remaining > 0) {
            const uInt n = uInt(qMin<quint64>(remaining, chunkSize));
            if (!write(src, n))
                return false;
            src += n;
            remaining -= n;
        }
    } else if (e->method == 8) {
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
            return false;
        char chunk[chunkSize];
        int ret = Z_OK;
        while (ret == Z_OK) {
            if (!zs.avail_in && remaining) {
                zs.avail_in = uInt(qMin<quint64>(remaining, chunkSize));
                zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(src));
                src += zs.avail_in;
                remaining -= zs.avail_in;
            }
            zs.next_out = reinterpret_cast<Bytef *>(chunk);
            zs.avail_out = chunkSize;
            ret = inflate(&zs, Z_NO_FLUSH);
            if ((ret == Z_OK || ret == Z_STREAM_END) && zs.avail_out < chunkSize
                && !write(chunk, chunkSize - zs.avail_out)) {
                ret = Z_ERRNO;
                break;
            }
        }
        const bool complete = ret == Z_STREAM_END && !zs.avail_in && !remaining;
        inflateEnd(&zs);
        if (!complete)
            return false;
    } else {
        return false;
    }
    return written == e->uncompressedSize && crc == e->crc;
}

} // namespace mread