#include "core/UiText.h"
#include "LocalAssets.h"
#include "BackupArchive.h"
#include "TextUtils.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>

namespace mread {

QString LocalAssets::bundlePath(const QString &document)
{
    return document + QStringLiteral(".moread-assets");
}

LocalAssets::LocalAssets(BookData &book, ResourcePool &pool, const QString &assetFolder, CompanionData fetch)
    : m_book(book), m_pool(pool), m_base(QFileInfo(book.sourcePath).canonicalPath()), m_fetch(std::move(fetch))
{
    if (!assetFolder.isEmpty()) {
        m_base = QDir(assetFolder).canonicalPath();
        return;
    }
    const QString bundle = bundlePath(book.sourcePath);
    if (!QFileInfo::exists(bundle)) return;
    if (!m_bundle.open(bundle)) {
        m_book.missingLocalAssets = m_broken = true;
        return;
    }
    // A one-resource legacy sidecar can be matched without its old naming
    // algorithm. Multiple anonymous files require the original directory.
    const auto names = m_bundle.names();
    if (names.size() == 1 && !names.first().startsWith(QStringLiteral("r-"))) m_oldEntry = names.first();
}

QString LocalAssets::image(const QString &url)
{
    return resolve(url, false);
}

QString LocalAssets::style(const QString &url)
{
    return resolve(url, true);
}

QString LocalAssets::resolve(const QString &url, bool isStyle)
{
    if (m_broken) return {};
    const QUrl ref(QString(url).replace(QLatin1Char('\\'), QLatin1Char('/')));
    if (!ref.isValid() || !ref.isRelative() || !ref.authority().isEmpty())
        return {};
    const QString rel = QDir::cleanPath(ref.path(QUrl::FullyDecoded));
    if (rel.isEmpty() || rel == QStringLiteral(".") || QDir::isAbsolutePath(rel) || rel == QStringLiteral("..") || rel.startsWith(QStringLiteral("../"))
        || rel.contains(QLatin1Char(':')) || rel.contains(QLatin1Char('\\')) || rel.contains(QChar::Null))
        return {};
    if (isStyle && QFileInfo(rel).suffix().compare(QStringLiteral("css"), Qt::CaseInsensitive) != 0)
        return {};
    // Only report missing local references. Remote URLs and paths outside
    // the book folder are intentionally ignored above.
    const auto missing = [this]() -> QString {
        m_book.missingLocalAssets = true;
        return {};
    };
    const QString key = QStringLiteral("r-") + QString::fromLatin1(rel.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    const qint64 limit = (isStyle ? 2 : 16) * 1024 * 1024;
    QByteArray bytes;
    QString source;
    if (m_bundle.isValid()) {
        auto entry = key;
        if (!m_bundle.contains(key) && !m_oldEntry.isEmpty() && (m_oldKey.isEmpty() || m_oldKey == key))
            entry = m_oldEntry;
        if (m_bundle.entrySize(entry) > 0 && m_bundle.entrySize(entry) <= limit) bytes = m_bundle.read(entry);
        if (bytes.isEmpty()) return missing();
        if (entry == m_oldEntry && isStyle && (bytes.contains('\0') || !bytes.contains('{'))) return missing();
    } else if (m_fetch) {
        bytes = m_fetch(isStyle ? QStringLiteral("style") : QStringLiteral("image"), rel);
        if (bytes.isEmpty() || bytes.size() > limit) return missing();
        source = rel;
    } else {
        const QDir base(m_base);
        source = QFileInfo(base.filePath(rel)).canonicalFilePath();
        if (m_base.isEmpty() || source.isEmpty() || base.relativeFilePath(source).startsWith(QStringLiteral("../"))
            || QDir::isAbsolutePath(base.relativeFilePath(source)))
            return missing();
        QFile file(source);
        if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly) || file.size() > limit)
            return missing();
        bytes = file.readAll();
    }
    const QString result = isStyle ? decodeText(bytes) : m_pool.addImage(bytes);
    if (!m_oldEntry.isEmpty() && !result.isEmpty()) m_oldKey = key;
    if (result.isEmpty()) return missing();
    if (!source.isEmpty())
        m_book.localAssetFiles.insert(key, source);
    return result;
}

bool LocalAssets::save(const BookData &book, const QString &target, QString *error)
{
    if (book.format != BookFormat::Html && book.format != BookFormat::Markdown)
        return true;
    const QString bundle = bundlePath(target);
    if (book.localAssetFiles.isEmpty()) {
        const auto src = bundlePath(book.sourcePath);
        if (!QFileInfo::exists(src))
            return true;
        if (QFile::copy(src, bundle))
            return true;
        if (error)
            *error = uiTr("无法复制图书的图片与样式包");
        return false;
    }
    QList<QPair<QString, QString>> entries;
    for (auto it = book.localAssetFiles.cbegin(); it != book.localAssetFiles.cend(); ++it)
        entries.append({it.key(), it.value()});
    return backup::write(bundle, entries, error);
}

} // namespace mread
