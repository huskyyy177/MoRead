#pragma once

#include "BookData.h"

#include <QString>

namespace mread {

BookData parseEpub(const QString &path);
BookData parseTxt(const QString &path);
BookData openTextStream(const QString &path, int sliceBytes = 65536);
QString chapterHtml(const BookData &book, int chapter);
BookData parseFb2(const QString &path);
BookData parseHtml(const QString &path, const QString &assetFolder = {});
BookData parseMarkdownBook(const QString &path, const QString &assetFolder = {});
BookData parseDocx(const QString &path);
BookData parseMobi(const QString &path);
BookData parseKindleParts(const QString &path);
BookData parseCbz(const QString &path);
BookData parseComicArchive(const QString &path, BookFormat format, const QString &password = {});
BookData parseDjvu(const QString &path);
BookData parseChm(const QString &path);
BookData parseXps(const QString &path);
BookData parseKfx(const QString &path);

class BookLoader
{
public:
    static BookFormat detectFormat(const QString &path, const QByteArray &head = QByteArray());
    static BookData load(const QString &path);
    static QByteArray renderPdfCoverData(const QString &path, int maxWidth = 640);
};

} // namespace mread
