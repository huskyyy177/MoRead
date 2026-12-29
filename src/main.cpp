#include <QDir>
#include "core/TablePreview.h"
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QNetworkProxyFactory>
#include <QScreen>
#include <QTimer>

#include "core/LibraryModel.h"
#include "core/LibraryStore.h"

#include <QImageReader>
#include "core/PageItem.h"
#include "core/ReaderEngine.h"

namespace {

// Finder can send several documents in separate events, including while
// another import is running. Keep the delivery order and use the same path
// as command-line files, with no second application instance required.
class DocumentEvents final : public QObject
{
    mread::LibraryModel &library;
    QVariantList waiting;
    QTimer timer;
public:
    explicit DocumentEvents(mread::LibraryModel &model) : library(model)
    {
        timer.setSingleShot(true);
        timer.setInterval(45);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (waiting.isEmpty() || library.busy()) return;
            QVariantList files;
            files.swap(waiting);
            library.startImport(files, false, files.size() == 1);
        });
        connect(&library, &mread::LibraryModel::busyChanged, this, [this] {
            if (!waiting.isEmpty() && !library.busy()) timer.start();
        });
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() != QEvent::FileOpen) return false;
        const auto url = static_cast<QFileOpenEvent *>(event)->url();
        if (!url.isLocalFile() || !QFileInfo(url.toLocalFile()).isFile()) return false;
        if (!waiting.contains(url.toLocalFile())) waiting.append(url.toLocalFile());
        timer.start();
        return true;
    }
};

class UiAutomation : public QObject
{
public:
    UiAutomation(QQmlApplicationEngine *engine, mread::LibraryModel *library, mread::ReaderEngine *reader,
                 const QString &scriptPath, QObject *parent = nullptr)
        : QObject(parent)
        , m_engine(engine)
        , m_library(library)
        , m_reader(reader)
        , m_scriptPath(scriptPath)
    {
        QTimer::singleShot(900, this, [this]() { runStep(0); });
    }

private:
    void sendMouse(QQuickWindow *win, QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
                   Qt::MouseButtons buttons)
    {
        const QPointF global = win->mapToGlobal(pos);
        QMouseEvent ev(type, pos, global, button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(win, &ev);
    }

    void runStep(int index)
    {
        if (index >= m_steps.size()) {
            auto *win = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
            if (win)
                win->close();
            QCoreApplication::quit();
            return;
        }
        const QJsonObject step = m_steps.at(index).toObject();
        auto *rootWin = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
        const QJsonArray clickArr = step.value(QStringLiteral("click")).toArray();
        if (rootWin && clickArr.size() >= 2) {
            const QPointF pos(clickArr.at(0).toDouble(), clickArr.at(1).toDouble());
            sendMouse(rootWin, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
            sendMouse(rootWin, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        }
        const QJsonArray dragArr = step.value(QStringLiteral("drag")).toArray();
        if (rootWin && dragArr.size() >= 4) {
            const QPointF a(dragArr.at(0).toDouble(), dragArr.at(1).toDouble());
            const QPointF b(dragArr.at(2).toDouble(), dragArr.at(3).toDouble());
            sendMouse(rootWin, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
            for (int k = 1; k <= 6; ++k) {
                const qreal t = qreal(k) / 6.0;
                const QPointF p(a.x() + (b.x() - a.x()) * t, a.y() + (b.y() - a.y()) * t);
                sendMouse(rootWin, QEvent::MouseMove, p, Qt::NoButton, Qt::LeftButton);
            }
            sendMouse(rootWin, QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton);
        }
        const QString typeText = step.value(QStringLiteral("type")).toString();
        if (rootWin && !typeText.isEmpty()) {
            QInputMethodEvent ime;
            ime.setCommitString(typeText);
            QCoreApplication::sendEvent(rootWin, &ime);
        }
        const QString keyName = step.value(QStringLiteral("key")).toString();
        if (rootWin && !keyName.isEmpty()) {
            const QKeySequence seq(keyName);
            const QKeyCombination combo = seq[0];
            const int key = combo.key();
            const Qt::KeyboardModifiers mods = combo.keyboardModifiers();
            QKeyEvent press(QEvent::KeyPress, key, mods);
            QCoreApplication::sendEvent(rootWin, &press);
            QKeyEvent release(QEvent::KeyRelease, key, mods);
            QCoreApplication::sendEvent(rootWin, &release);
        }
        const QString eval = step.value(QStringLiteral("eval")).toString();
        if (!eval.isEmpty()) {
            QQmlExpression expr(m_engine->rootContext(), m_engine->rootObjects().value(0), eval);
            expr.evaluate();
            if (expr.hasError())
                qWarning().noquote() << "MoRead automation:" << expr.error().toString();
        }
        const QString engineMethod = step.value(QStringLiteral("engine")).toString();
        if (!engineMethod.isEmpty()) {
            const QJsonArray args = step.value(QStringLiteral("args")).toArray();
            QVariantList vals;
            for (const QJsonValue &v : args)
                vals.append(v.toVariant());
            QMetaObject::invokeMethod(m_reader, engineMethod.toUtf8().constData(), Q_ARG(QVariant, vals.value(0)),
                                      Q_ARG(QVariant, vals.value(1)), Q_ARG(QVariant, vals.value(2)));
        }
        const QString grab = step.value(QStringLiteral("grab")).toString();
        const int delay = step.value(QStringLiteral("wait")).toInt(450);
        QTimer::singleShot(qMax(0, delay), this, [this, index, step, grab]() {
            if (!grab.isEmpty()) {
                auto *win = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
                if (win) {
                    QDir().mkpath(QFileInfo(grab).absolutePath());
                    const QImage shot = win->grabWindow();
                    const bool ok = !shot.isNull() && shot.save(grab, "PNG");
                    if (!ok)
                        qWarning("MoRead automation: screenshot failed (%s)", qPrintable(grab));
                } else {
                    qWarning("MoRead automation: no window for screenshot");
                }
            }
            runStep(index + 1);
        });
    }

public:
    void loadScript(int initialDelayMs = 1200)
    {
        QFile f(m_scriptPath);
        if (!f.open(QIODevice::ReadOnly)) {
            qWarning("MoRead automation: cannot open script");
            return;
        }
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        if (doc.isArray())
            m_steps = doc.array();
        if (err.error != QJsonParseError::NoError || !doc.isArray())
            qWarning().noquote() << "Invalid MoRead test script:" << err.errorString();
    }

private:
    QQmlApplicationEngine *m_engine = nullptr;
    mread::LibraryModel *m_library = nullptr;
    mread::ReaderEngine *m_reader = nullptr;
    QString m_scriptPath;
    QJsonArray m_steps;
};

} // namespace

namespace {

QString g_logFile;

void moreadMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    Q_UNUSED(context);
    const char *level = type == QtDebugMsg ? "DEBUG" : type == QtWarningMsg ? "WARN"
                      : type == QtCriticalMsg ? "CRITICAL" : type == QtFatalMsg ? "FATAL" : "INFO";
    const QString line = QStringLiteral("%1 [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                                  QString::fromLatin1(level), msg);
    if (!g_logFile.isEmpty()) {
        QFile f(g_logFile);
        if (f.open(QIODevice::Append | QIODevice::Text)) {
            f.write(line.toUtf8());
        }
    }
    fprintf(stderr, "%s", line.toUtf8().constData());
    fflush(stderr);
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QGuiApplication app(argc, argv);
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    app.setOrganizationName(QStringLiteral("MoRead"));
    app.setOrganizationDomain(QStringLiteral("moread.local"));
    app.setApplicationName(QStringLiteral("MoRead"));
    app.setApplicationVersion(QStringLiteral(MOREAD_VERSION));
    app.setWindowIcon(QIcon(QStringLiteral(":/assets/icon.png")));
    if (!qEnvironmentVariableIsEmpty("MOREAD_DATA_DIR")) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, mread::LibraryStore::dataDir());
    }

    // Local diagnostic log (rotated at ~4 MB) — logs live next to the library data.
    QDir().mkpath(mread::LibraryStore::logsDir());
    g_logFile = mread::LibraryStore::logsDir() + QStringLiteral("/moread.log");
    if (QFileInfo(g_logFile).size() > 4LL * 1024 * 1024)
        QFile::remove(g_logFile);
    qInstallMessageHandler(moreadMessageHandler);
    // Guard against decompression bombs in embedded images (512 MB decoded cap).
    QImageReader::setAllocationLimit(512);
    QString startupBookId;
    const QStringList args = app.arguments();
    QVariantList startupFiles;
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QStringLiteral("--book") && i + 1 < args.size())
            startupBookId = args.at(++i);
        else if (!args.at(i).startsWith(QLatin1Char('-')))
            startupFiles.append(args.at(i));
    }
    qInfo().noquote() << "MoRead" << app.applicationVersion() << "starting; data dir:" << mread::LibraryStore::dataDir();

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QFont appFont;
    appFont.setFamilies({QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei"),
                         QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC"),
                         QStringLiteral("WenQuanYi Micro Hei"), QStringLiteral("Segoe UI"), QStringLiteral("Noto Sans")});
    appFont.setPointSizeF(10.0);
    app.setFont(appFont);

    qmlRegisterType<mread::PageItem>("MoRead", 1, 0, "PageItem");
    qmlRegisterType<mread::TablePreview>("MoRead", 1, 0, "TablePreview");

    mread::LibraryModel library;
    DocumentEvents documents(library);
    app.installEventFilter(&documents);
    mread::ReaderEngine reader(&library);

    QQmlApplicationEngine engine;
    QObject::connect(&library, &mread::LibraryModel::preferenceChanged, &engine, [&engine](const QString &key) {
        if (key == u"uiLanguage") engine.retranslate();
    });
    engine.rootContext()->setContextProperty(QStringLiteral("library"), &library);
    engine.rootContext()->setContextProperty(QStringLiteral("reader"), &reader);
    engine.rootContext()->setContextProperty(QStringLiteral("startupBookId"), startupBookId);
    const auto *screen = app.primaryScreen();
    const QSize desktop = screen && app.platformName() != QStringLiteral("offscreen")
        ? screen->availableGeometry().size() : QSize();
    engine.rootContext()->setContextProperty(QStringLiteral("initialDesktop"), desktop);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    engine.rootContext()->setContextProperty(QStringLiteral("appWindow"), engine.rootObjects().value(0));

    if (startupBookId.isEmpty() && !startupFiles.isEmpty())
        library.startImport(startupFiles, false, startupFiles.size() == 1 && !QFileInfo(startupFiles.first().toString()).isDir());

    const QString scriptPath = qEnvironmentVariable("MOREAD_UI_SCRIPT");
    if (!scriptPath.isEmpty()) {
        auto *automation = new UiAutomation(&engine, &library, &reader, scriptPath, &app);
        automation->loadScript();
    }

    return app.exec();
}
