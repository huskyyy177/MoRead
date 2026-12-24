#pragma once

#include <QByteArray>
#include <QHash>
#include <QSharedPointer>
#include <QFile>
#include <QString>
#include <QStringList>

namespace mread {

// Minimal read-only ZIP archive reader (stored + deflate, ZIP64 aware).
class ZipArchive
{
public:
    bool open(const QString &filePath, QString *error = nullptr);
    bool openFromData(const QByteArray &data, QString *error = nullptr);

    bool requiresExtraCodec() const {
        for (const auto &entry : m_entries)
            if (entry.encrypted || (entry.method != 0 && entry.method != 8)) return true;
        return false;
    }
    bool isValid() const { return m_valid; }
    bool contains(const QString &name) const;
    QStringList names() const;
    QByteArray read(const QString &name, bool *ok = nullptr) const;
    bool extractTo(const QString &name, QIODevice &out, quint64 maxSize) const;
    bool hasNonCanonicalNames() const { return m_nonCanonical; }
    qint64 entrySize(const QString &name) const;
    QString findSuffix(const QString &suffix) const;

private:
    struct Entry {
        QString name;
        QByteArray rawName;
        quint16 method = 0;
        quint32 crc = 0;
        quint64 compressedSize = 0;
        quint64 uncompressedSize = 0;
        quint64 localHeaderOffset = 0;
        bool encrypted = false;
    };

    bool parseDirectory(QString *error);
    const Entry *lookup(const QString &name) const;

    // Keep the mapping alive for the lifetime of the non-owning byte view.
    QSharedPointer<QFile> m_mapping;
    quint64 m_directoryOffset = 0;
    bool m_nonCanonical = false;
    QByteArray m_data;
    QHash<QString, Entry> m_entries; // preserve case-sensitive EPUB resource names
    QHash<QString, QString> m_foldedNames;
    bool m_valid = false;
};

} // namespace mread