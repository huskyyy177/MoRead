#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace mread {

// Decode raw text using BOM, strict UTF-8 validation and GB18030 fallback.
QString decodeText(const QByteArray &data, QString *encoding = nullptr);

// Decode Windows-1252 (used by older MOBI files).
QString decodeCp1252(const QByteArray &data);

QString normalizeNewlines(const QString &text);
QString collapseWhitespace(const QString &text);
QString stripHtml(const QString &html);
QString htmlToPlainText(const QString &html);
QString decodeEntities(const QString &text);
QString escapeHtml(const QString &text);
QString readingLink(const QString &href);
QString percentDecode(const QString &text);

QString dirName(const QString &path);
QString baseName(const QString &path);
QString fileStem(const QString &path);
QString joinZipPath(const QString &baseDir, const QString &relative);
QString cleanZipPath(const QString &path);

int estimateWordCount(const QString &plainText);
QString formatBytes(qint64 bytes);

quint16 readBe16(const char *p);
quint32 readBe32(const char *p);
quint16 readLe16(const char *p);
quint32 readLe32(const char *p);

} // namespace mread