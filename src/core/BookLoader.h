#pragma once

#include "BookData.h"

#include <QString>

namespace mread {

BookData parseEpub(const QString &path, ZipArchive *archive = nullptr);
BookData parseTxt(const QString &path);
BookData openTextStream(const QString &path, int sliceBytes = 65536);
QString chapterHtml(const BookData &book, int chapter);
BookData parseFb2(const QString &path);
BookData parseHtml(const QString &path, const QString &assetFolder = {}, CompanionData fetch = {});
BookData parseMarkdownBook(const QString &path, const QString &assetFolder = {}, CompanionData fetch = {});
BookData parseDocx(const QString &path, ZipArchive *archive = nullptr);
BookData parseMobi(const QString &path);
BookData parseKindleParts(const QString &path);
BookData parseCbz(const QString &path, ZipArchive *archive = nullptr);
BookData parseComicArchive(const QString &path, BookFormat format, const QString &password = {},
                           QVariantMap *inventory=nullptr);
BookData parseDjvu(const QString &path, CompanionData fetch = {});
BookData parseChm(const QString &path);
BookData parseXps(const QString &path);
BookData parseKfx(const QString &path);

class BookLoader
{
public:
    static BookFormat detectFormat(const QString &path, const QByteArray &head = QByteArray());
    static BookData load(const QString &path, const QString &password = {}, const QString &assetFolder = {}, bool allowFonts = false);
    static QByteArray renderPdfCoverData(const QString &path, int maxWidth = 640);
};

} // namespace mread
