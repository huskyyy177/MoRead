#include "LibraryModel.h"
#include <QHostAddress>
#include <QSettings>

namespace mread {
namespace {
const QVariantMap defaults{
    {QStringLiteral("pageCacheMiB"), 0},
    {QStringLiteral("prefetch"), true},
    {QStringLiteral("ocrAuto"), true},
    {QStringLiteral("ocrImport"), false},
    {QStringLiteral("ocrDetail"), 1},
    {QStringLiteral("ocrEnglish"), false},
    {QStringLiteral("thumbnailWidth"), 158},
    {QStringLiteral("marginWidth"), 366},
    {QStringLiteral("marginFont"), 15},
    {QStringLiteral("compactShelf"), false},
    {QStringLiteral("showContinue"), true},
    {QStringLiteral("allowLookup"), false},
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
    if (key == u"pageCacheMiB") return value.toInt() == 0 ? 0 : qBound(24, value.toInt(), 512);
    if (key == u"ocrDetail") return qBound(0, value.toInt(), 2);
    if (key == u"marginWidth") return qBound(300, value.toInt(), 520);
    if (key == u"thumbnailWidth") return qBound(120, value.toInt(), 240);
    if (key == u"marginFont") return qBound(12, value.toInt(), 22);
    if (key == u"translationTimeout") return qBound(4, value.toInt(), 45);
    if (defaults.value(key).typeId() == QMetaType::Bool) return value.toBool();
    const auto s = value.toString().trimmed();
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
        emit errorOccurred(QStringLiteral("无法写入本机设置，请检查设置目录权限"));
        return false;
    }
    m_preferences.insert(key, valid);
    emit preferenceChanged(key);
    emit preferencesChanged();
    return true;
}

void LibraryModel::resetPreferences()
{
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) setPreference(it.key(), it.value());
}

void LibraryModel::clearPageCaches()
{
    emit clearCachesRequested();
}
} // namespace mread
