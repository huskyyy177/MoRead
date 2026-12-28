#include "UiText.h"

#include <QGuiApplication>
#include <QTranslator>

namespace mread {

bool applyUiLanguage(const QString &language)
{
    auto *app = QCoreApplication::instance();
    if (!app || (language != u"zh" && language != u"en")) return false;
    const auto name = QStringLiteral("MoReadEnglish");
    auto *english = app->findChild<QTranslator *>(name, Qt::FindDirectChildrenOnly);
    if (language == u"en" && !english) {
        english = new QTranslator(app);
        english->setObjectName(name);
        if (!english->load(QStringLiteral(":/moread/i18n/moread_en.qm")) ||
            !QCoreApplication::installTranslator(english)) {
            delete english;
            return false;
        }
    } else if (language == u"zh" && english) {
        QCoreApplication::removeTranslator(english);
        delete english;
    }
    if (qobject_cast<QGuiApplication *>(app))
        QGuiApplication::setApplicationDisplayName(uiTr("墨阅 MoRead"));
    return true;
}
} // namespace mread
