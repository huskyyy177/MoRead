#include "core/UiText.h"
#include "LibraryModel.h"
#include "AnnotationColors.h"
#include "LocalExtensions.h"
#include <QHostAddress>
#include <QSettings>

namespace mread {
namespace {
const QVariantMap defaults{
    {QStringLiteral("pageCacheMiB"), 0},
    {QStringLiteral("prefetch"), true},
    {QStringLiteral("bookFonts"), false},
    {QStringLiteral("ocrAuto"), true},
    {QStringLiteral("ocrImport"), false},
    {QStringLiteral("ocrDetail"), 1},
    {QStringLiteral("ocrEnglish"), false},
    {QStringLiteral("ocrHandwriting"), false},
    {QStringLiteral("ocrLayout"), true},
    {QStringLiteral("ocrExtract"), false},
    {QStringLiteral("ocrCandidates"), 8},
    {QStringLiteral("ocrOrient"), false},
    {QStringLiteral("ocrGpu"), false},
    {QStringLiteral("ocrInt8"), false},
    {QStringLiteral("uiLanguage"), QStringLiteral("zh")},
    {QStringLiteral("readerAnnouncements"), true},
    {QStringLiteral("annotationColor"), QStringLiteral("yellow")},
    {QStringLiteral("penColor"), QStringLiteral("blue")},
    {QStringLiteral("recentColors"), QStringList{}},
    {QStringLiteral("thumbnailWidth"), 158},
    {QStringLiteral("marginWidth"), 366},
    {QStringLiteral("marginFont"), 15},
    {QStringLiteral("compactShelf"), false},
    {QStringLiteral("showContinue"), true},
    {QStringLiteral("allowLookup"), false},
    {QStringLiteral("autoDoi"), false},
    {QStringLiteral("translationService"), QStringLiteral("auto")},
    {QStringLiteral("translationDirection"), QStringLiteral("auto")},
    {QStringLiteral("translationTimeout"), 10},
    {QStringLiteral("translationUrl"), QStringLiteral("http://127.0.0.1:5000/translate")},
    {QStringLiteral("pdfAuthor"), QStringLiteral("MoRead")}
};

QString settingsKey(const QString &key)
{
    return (key == u"allowLookup" ? QStringLiteral("network/") : QStringLiteral("preferences/")) + key;
}

QVariant normalized(const QString &key, const QVariant &value)
{
    if (!defaults.contains(key)) return {};
#ifdef MOREAD_LITE
    if (key == u"allowLookup" || key == u"ocrAuto" || key == u"ocrImport") return false;
#endif
    if (key == u"annotationColor" || key == u"penColor") {
        const auto color = AnnotationColors::normalized(value.toString());
        if (color.isEmpty()) return {};
        return color;
    }
    if (key == u"recentColors") {
        QStringList colors;
        const auto items = value.toStringList();
        for (const auto &item : items) {
            if (AnnotationColors::isRgb(item) && !colors.contains(item, Qt::CaseInsensitive))
                colors.append(item.toLower());
            if (colors.size() == 8) break;
        }
        return colors;
    }
    if (key == u"pageCacheMiB") return value.toInt() == 0 ? 0 : qBound(24, value.toInt(), 512);
    if (key == u"ocrCandidates") return qBound(0,value.toInt(),256);
    if (key == u"ocrDetail") return qBound(0, value.toInt(), 2);
    if (key == u"marginWidth") return qBound(300, value.toInt(), 520);
    if (key == u"thumbnailWidth") return qBound(120, value.toInt(), 240);
    if (key == u"marginFont") return qBound(12, value.toInt(), 22);
    if (key == u"translationTimeout") return qBound(4, value.toInt(), 45);
    if (defaults.value(key).typeId() == QMetaType::Bool) return value.toBool();
    const auto s = value.toString().trimmed();
    if (key == u"uiLanguage" && (s == u"zh" || s == u"en")) return s;
    if (key == u"translationService" && (s == u"auto" || s == u"google" || s == u"memory" || s == u"libre"))
        return s;
    if (key == u"translationDirection" && (s == u"auto" || s == u"en" || s == u"zh")) return s;
    if (key == u"pdfAuthor" && !s.isEmpty() && s.size() <= 80 && !s.contains(QChar::Null)) return s.simplified();
    if (key == u"translationUrl") {
        const QUrl url(s, QUrl::StrictMode);
        const bool local = url.host() == u"localhost" || QHostAddress(url.host()).isLoopback();
        if (url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment()
            && (url.scheme() == u"https" || (local && url.scheme() == u"http")))
            return url.toString();
    }
    return {};
}
}

void LibraryModel::loadPreferences()
{
    QSettings settings;
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) {
        const auto value = normalized(it.key(), settings.value(settingsKey(it.key()), it.value()));
        m_preferences.insert(it.key(), value.isValid() ? value : it.value());
    }
    if (!applyUiLanguage(m_preferences.value(QStringLiteral("uiLanguage")).toString()))
        m_preferences.insert(QStringLiteral("uiLanguage"), QStringLiteral("zh"));
}

bool LibraryModel::setPreference(const QString &key, const QVariant &value)
{
    const auto valid = normalized(key, value);
    if (!valid.isValid()) return false;
    if (valid == m_preferences.value(key)) return true;
    QSettings settings;
    settings.setValue(settingsKey(key), valid);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        emit errorOccurred(uiTr("无法写入本机设置，请检查设置目录权限"));
        return false;
    }
    if (key == u"uiLanguage" && !applyUiLanguage(valid.toString())) {
        settings.setValue(settingsKey(key), m_preferences.value(key));
        return false;
    }
    m_preferences.insert(key, valid);
    if (key == u"uiLanguage") {
        emit statsChanged();
        emit heroChanged();
        if (rowCount()) emit dataChanged(index(0), index(rowCount()-1), {LastReadTextRole, AuthorRole});
        if (auto *extensions = qobject_cast<LocalExtensions *>(m_extensions)) extensions->refresh();
    }
    emit preferenceChanged(key);
    emit preferencesChanged();
    return true;
}

void LibraryModel::resetPreferences()
{
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) {
        if (lite() && (it.key().startsWith(u"ocr") || it.key().startsWith(u"translation") || it.key()==u"allowLookup"))
            continue;
        setPreference(it.key(), it.value());
    }
}

void LibraryModel::clearPageCaches()
{
    emit clearCachesRequested();
}
} // namespace mread
