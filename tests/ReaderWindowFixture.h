#pragma once

#include <QtTest>
#include <QInputMethodEvent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QSqlDatabase>
#include <QTemporaryDir>

#include "core/LibraryModel.h"
#include "core/PageItem.h"
#include "core/TablePreview.h"
#include "core/ReaderEngine.h"

using namespace mread;

class ReaderWindowFixture : public QObject
{
protected:
    QTemporaryDir dir;
    std::unique_ptr<LibraryModel> library;
    std::unique_ptr<ReaderEngine> reader;
    std::unique_ptr<QQmlApplicationEngine> qml;
    QQuickWindow *window = nullptr;
    QStringList warnings;

    QVariant evaluate(const QString &code)
    {
        QQmlExpression expr(qml->rootContext(), window, code);
        const auto result = expr.evaluate();
        if (expr.hasError())
            warnings.append(expr.error().toString());
        return result;
    }

    QQuickItem *item(const QString &name)
    {
        return window->findChild<QQuickItem *>(name);
    }

    QQuickItem *visual(const QString &name, QQuickItem *parent = nullptr)
    {
        if (!parent)
            parent = window->contentItem();
        for (auto *child : parent->childItems()) {
            if (!child->isVisible())
                continue;
            if (child->objectName() == name)
                return child;
            if (auto *found = visual(name, child))
                return found;
        }
        return nullptr;
    }

    void click(const QString &name, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        // Allow the view to polish new delegates and menus before mapping their coordinates.
        QTest::qWait(40);
        QTRY_VERIFY2_WITH_TIMEOUT(visual(name), qPrintable(name), 1800);
        auto *target = visual(name);
        const auto center = target->mapToScene(QPointF(target->width() / 2, target->height() / 2)).toPoint();
        QVERIFY2(window->contentItem()->boundingRect().contains(center), qPrintable(name));
        QTest::mouseClick(window, button, mods, center);
        QCoreApplication::processEvents();
    }

    void key(Qt::Key k, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QTest::keyClick(window, k, mods);
        QCoreApplication::processEvents();
    }

    void type(const QString &text)
    {
        QInputMethodEvent event;
        event.setCommitString(text);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    }

    void open(const QString &id)
    {
        QVERIFY(!id.isEmpty());
        QVERIFY(QMetaObject::invokeMethod(window, "openBook", Q_ARG(QVariant, QVariant(id))));
        QTRY_COMPARE(reader->bookId(), id);
        QTRY_VERIFY(reader->totalPages() > 0 || reader->pdfPasswordRequired());
        QVERIFY(item(QStringLiteral("readingStage")));
    }

    void backToShelf()
    {
        QVERIFY(QMetaObject::invokeMethod(window, "closeReader"));
        QTRY_VERIFY(!reader->hasBook());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }

    void startWindow(bool withSamples)
    {
        QVERIFY(dir.isValid());
        qputenv("MOREAD_DATA_DIR", dir.path().toUtf8());
        QCoreApplication::setOrganizationName(QStringLiteral("MoReadUiTests"));
        QCoreApplication::setApplicationName(QStringLiteral("MoReadUiTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        qmlRegisterType<PageItem>("MoRead", 1, 0, "PageItem");
        qmlRegisterType<TablePreview>("MoRead", 1, 0, "TablePreview");
        library = std::make_unique<LibraryModel>();
        if (withSamples) {
            const auto imported = library->importFolder(QStringLiteral(MOREAD_SOURCE_DIR "/samples"));
            QCOMPARE(imported.value(QStringLiteral("added")).toInt(), 8);
        }
        reader = std::make_unique<ReaderEngine>(library.get());
        qml = std::make_unique<QQmlApplicationEngine>();
        connect(library.get(), &LibraryModel::preferenceChanged, qml.get(), [this](const QString &key) {
            if (key == u"uiLanguage") qml->retranslate();
        });
        connect(qml.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings.append(error.toString());
        });
        qml->rootContext()->setContextProperty(QStringLiteral("library"), library.get());
        qml->rootContext()->setContextProperty(QStringLiteral("reader"), reader.get());
        qml->rootContext()->setContextProperty(QStringLiteral("startupBookId"), QString());
        qml->load(QUrl::fromLocalFile(QStringLiteral(MOREAD_SOURCE_DIR "/qml/Main.qml")));
        QVERIFY(!qml->rootObjects().isEmpty());
        window = qobject_cast<QQuickWindow *>(qml->rootObjects().first());
        QVERIFY(window);
        qml->rootContext()->setContextProperty(QStringLiteral("appWindow"), window);
        window->requestActivate();
        QTRY_VERIFY(window->isExposed());
    }

    void checkWindow()
    {
        if (reader->hasBook())
            backToShelf();
        const QString diagnostics = warnings.join(QLatin1Char('\n'));
        warnings.clear();
        QVERIFY2(diagnostics.isEmpty(), qPrintable(diagnostics));
    }

    void stopWindow()
    {
        qml.reset();
        reader.reset();
        library.reset();
        QSqlDatabase::removeDatabase(QStringLiteral("moread_library"));
    }
};
