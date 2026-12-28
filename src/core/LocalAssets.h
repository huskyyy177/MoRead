#pragma once

#include "BookData.h"
#include "ZipArchive.h"

namespace mread {

// Resolve references from local HTML / Markdown. A managed copy stores only
// the images and styles that were actually used, next to the original bytes.
class LocalAssets
{
public:
    LocalAssets(BookData &book, ResourcePool &pool, const QString &assetFolder = {}, CompanionData fetch = {});
    QString image(const QString &url);
    QString style(const QString &url);
    static QString bundlePath(const QString &document);
    static bool save(const BookData &book, const QString &target, QString *error);

private:
    QString resolve(const QString &url, bool isStyle);
    BookData &m_book;
    ResourcePool &m_pool;
    QString m_base;
    ZipArchive m_bundle;
    QString m_oldEntry, m_oldKey;
    bool m_broken = false;
    CompanionData m_fetch;
};

} // namespace mread
