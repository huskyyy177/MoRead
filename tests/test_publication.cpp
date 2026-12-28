// Isolated WebView layout cases plus a two-engine test using the sample EPUB.
#include "core/LibraryModel.h"
#include "core/ReaderEngine.h"
#include "core/PublicationView.h"
#include "core/PublicationTextMap.h"
#include <QtTest>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QSqlDatabase>
#include <qt_windows.h>
#include <wrl.h>
#include <WebView2.h>
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

class PublicationTests final : public QObject {
    Q_OBJECT
    QWindow window;
    ComPtr<ICoreWebView2> web;
    ComPtr<ICoreWebView2Controller> controller;
    QTemporaryDir prefDir;
    QString program;
    bool initialized=false, finished=false, navigated=false;
    HRESULT status=E_FAIL;
    QJsonObject output;
    void load(const QString &html) {
        finished=navigated=false;
        QVERIFY(SUCCEEDED(web->NavigateToString(reinterpret_cast<LPCWSTR>(html.utf16()))));
        QTRY_VERIFY_WITH_TIMEOUT(finished,6000);
        QVERIFY(navigated);
    }
    void evaluate(const QString &source) {
        finished=false;
        output={};
        const auto hr=web->ExecuteScript(reinterpret_cast<LPCWSTR>(source.utf16()),
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>([this](HRESULT h,LPCWSTR json) {
                status=h;
                if (json) output=QJsonDocument::fromJson(QString::fromWCharArray(json).toUtf8()).object();
                finished=true;
                return S_OK;
            }).Get());
        QVERIFY(SUCCEEDED(hr));
        QTRY_VERIFY_WITH_TIMEOUT(finished,5000);
        QVERIFY(SUCCEEDED(status));
        QVERIFY(!output.isEmpty() && !output.value(u"error"_s).toBool());
    }
    void apply(QJsonObject input={}) {
        if (!input.contains(u"paged"_s)) input.insert(u"paged"_s,true);
        if (!input.contains(u"position"_s)) input.insert(u"position"_s,0.);
        if (!input.contains(u"zoom"_s)) input.insert(u"zoom"_s,1.);
        evaluate(program+u"("_s+QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact))+u")"_s);
    }
private slots:
    void initTestCase() {
        if (QGuiApplication::platformName()!=u"windows") QSKIP("Needs a Windows HWND and Microsoft Edge WebView2");
        QVERIFY(prefDir.isValid());
        qputenv("MOREAD_DATA_DIR",prefDir.path().toUtf8());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,prefDir.path());
        QQuickStyle::setStyle(u"Basic"_s);
        QFile resource(u":/moread/epub/PublicationLayout.js"_s);
        QVERIFY(resource.open(QIODevice::ReadOnly));
        program=QString::fromUtf8(resource.readAll());
        initialized=SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
        QVERIFY(initialized);
        window.resize(800,600);
        window.show();
        const auto folder=QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+u"/OfflineLayout"_s;
        QVERIFY(QDir().mkpath(folder));
        const auto dir=QDir::toNativeSeparators(folder).toStdWString();
        const auto result=CreateCoreWebView2EnvironmentWithOptions(nullptr,dir.c_str(),nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT h,ICoreWebView2Environment *env) {
                ComPtr<ICoreWebView2Environment10> advanced;
                ComPtr<ICoreWebView2ControllerOptions> config;
                if (FAILED(h) || !env || FAILED(env->QueryInterface(IID_PPV_ARGS(&advanced))) ||
                    FAILED(advanced->CreateCoreWebView2ControllerOptions(&config)) ||
                    FAILED(config->put_IsInPrivateModeEnabled(TRUE))) { finished=true; return S_OK; }
                status=advanced->CreateCoreWebView2ControllerWithOptions(reinterpret_cast<HWND>(window.winId()),config.Get(),
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [this](HRESULT h,ICoreWebView2Controller *ctrl) {
                            status=h;
                            controller=ctrl;
                            finished=true;
                            return S_OK;
                        }).Get());
                if (FAILED(status)) finished=true;
                return S_OK;
            }).Get());
        QVERIFY(SUCCEEDED(result));
        QTRY_VERIFY_WITH_TIMEOUT(finished,15000);
        QVERIFY(SUCCEEDED(status) && controller);
        QVERIFY(SUCCEEDED(controller->get_CoreWebView2(&web)));
        ComPtr<ICoreWebView2Settings> settings;
        QVERIFY(SUCCEEDED(web->get_Settings(&settings)));
        QVERIFY(SUCCEEDED(settings->put_IsScriptEnabled(FALSE)));
        QVERIFY(SUCCEEDED(settings->put_IsWebMessageEnabled(FALSE)));
        QVERIFY(SUCCEEDED(settings->put_AreHostObjectsAllowed(FALSE)));
        EventRegistrationToken token{};
        QVERIFY(SUCCEEDED(web->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [this](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs *args) {
                BOOL ok=FALSE;
                args->get_IsSuccess(&ok);
                navigated=ok;
                finished=true;
                return S_OK;
            }).Get(),&token)));
        QVERIFY(SUCCEEDED(controller->put_Bounds(RECT{0,0,800,600})));
        QVERIFY(SUCCEEDED(controller->put_IsVisible(TRUE)));
    }

    void verticalPagesAndLocator() {
        load(uR"(<!doctype html><meta charset="utf-8"><style>
            html{writing-mode:vertical-rl}
            body{font:24px/1.6 sans-serif}
            @media screen{p+p{page-break-before:always!important}}
            </style><body><p>第一节序言与前言</p><p>第二节湖面上的风景</p>
            <p>第三节回家的旅途</p><p>第四节结束语</p></body>)"_s);
        apply({{u"reflow"_s,true},{u"seek"_s,2}});
        QVERIFY(output.value(u"vertical"_s).toBool() && output.value(u"rightToLeft"_s).toBool());
        QCOMPARE(output.value(u"pages"_s).toInt(),4);
        QCOMPARE(output.value(u"leaf"_s).toInt(),2);
        const auto bookmark=output.value(u"path"_s).toArray();
        if (bookmark.isEmpty()) {
            evaluate(u"({size:[innerWidth,innerHeight],scroll:[scrollX,scrollY],texts:[...document.querySelectorAll('p')].map(e=>{let r=document.createRange();r.selectNodeContents(e);return r.getBoundingClientRect().toJSON()})})"_s);
            QFAIL(qPrintable(QString::fromUtf8(QJsonDocument(output).toJson(QJsonDocument::Compact))));
        }
        QVERIFY(!output.value(u"excerpt"_s).toString().isEmpty());
        apply({{u"move"_s,1}});
        QCOMPARE(output.value(u"leaf"_s).toInt(),3);
        // Give a deliberately different progress. The DOM path takes priority.
        apply({{u"reflow"_s,true},{u"mode"_s,u"horizontal-tb"_s},{u"position"_s,.95},
               {u"css"_s,u"p{font-size:30px!important}"_s},{u"path"_s,bookmark}});
        QCOMPARE(output.value(u"leaf"_s).toInt(),2);
        QVERIFY(!output.value(u"vertical"_s).toBool());
        apply({{u"reflow"_s,true},{u"paged"_s,false}});
        evaluate(u"({pageBreak:getComputedStyle(document.querySelector('p+p')).breakBefore})"_s);
        QCOMPARE(output.value(u"pageBreak"_s).toString(),u"page"_s);
    }

    void fixedViewportAndScale() {
        load(uR"(<!doctype html><meta name="viewport" content="width=1200,height=600">
            <body><div style="width:1200px;height:600px;position:absolute">Canvas</div></body>)"_s);
        apply({{u"reflow"_s,true},{u"fixed"_s,true}});
        QCOMPARE(output.value(u"pages"_s).toInt(),1);
        evaluate(uR"((() => {const r=document.body.getBoundingClientRect();
            return {fill:r.width/innerWidth,ratio:r.width/r.height,center:(2*r.top+r.height)/innerHeight}})())"_s);
        QVERIFY(qAbs(output.value(u"fill"_s).toDouble()-1.)<.01);
        QVERIFY(qAbs(output.value(u"ratio"_s).toDouble()-2.)<.01);
        QVERIFY(qAbs(output.value(u"center"_s).toDouble()-1.)<.01);
        apply({{u"reflow"_s,true},{u"fixed"_s,true},{u"zoom"_s,1.8}});
        QVERIFY(output.value(u"pages"_s).toInt()>=2);
    }

    void rightToLeftAndEdge() {
        load(uR"(<!doctype html><html dir="rtl"><body><p>א</p>
            <p style="break-before:page">ב</p><p style="break-before:page">ג</p></body></html>)"_s);
        apply({{u"reflow"_s,true},{u"seek"_s,3}});
        QVERIFY(output.value(u"rtl"_s).toBool());
        QCOMPARE(output.value(u"leaf"_s).toInt(),3);
        apply({{u"move"_s,1}});
        QVERIFY(output.value(u"edge"_s).toBool());
        apply({{u"move"_s,-1}});
        QVERIFY(!output.value(u"edge"_s).toBool());
        QCOMPARE(output.value(u"leaf"_s).toInt(),2);
    }

    void compactToolbar() {
        {
            mread::LibraryModel library;
            mread::ReaderEngine reader(&library);
            QQmlEngine qml;
            qml.rootContext()->setContextProperty(u"library"_s,&library);
            QSignalSpy warnings(&qml,&QQmlEngine::warnings);
            QQmlComponent component(&qml,QUrl::fromLocalFile(QStringLiteral(MOREAD_SOURCE_DIR "/qml/components/PublicationWindow.qml")));
            QVERIFY2(component.isReady(),qPrintable(component.errorString()));
            std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"engine"_s,QVariant::fromValue(&reader)}}));
            auto *view=qobject_cast<QQuickWindow*>(object.get());
            QVERIFY2(view,qPrintable(component.errorString()));
            view->resize(view->minimumWidth(),410);
            view->show();
            QTRY_VERIFY(view->isExposed());
            for (const auto &name: {u"cssPage"_s,u"cssChapter"_s,u"cssSync"_s,u"cssStyle"_s}) {
                auto *child=view->findChild<QQuickItem*>(name);
                QVERIFY(child && child->isVisible());
                const auto bounds=child->mapRectToScene(child->boundingRect());
                QVERIFY(bounds.left()>=0 && bounds.right()<=view->width() && bounds.top()>=0 && bounds.bottom()<=94);
            }
            view->close();
            QCOMPARE(warnings.size(),0);
        }
        QSqlDatabase::removeDatabase(u"moread_library"_s);
    }
    void repeatedLabelsWithIndependentFragmentIds() {
        load(uR"(<!doctype html><meta charset="utf-8"><body>
            <p id="t1">参<em>见</em></p><div hidden id="skip">不可见</div>
            <p id="t2">参见</p><p id="twice">末</p><p id="twice">末</p>
            <p id="bad">差异文字</p></body>)"_s);
        apply({{u"index"_s,true},{u"reflow"_s,true}});
        const auto raw=output.value(u"chapterText"_s).toString();
        const auto ids=output.value(u"chapterAnchors"_s).toArray();
        QCOMPARE(ids.size(),3);
        QCOMPARE(ids[0].toArray().first().toString(),u"t1"_s);
        QCOMPARE(ids[1].toArray().first().toString(),u"t2"_s);
        const auto source=u"导语\n参见\n参见\n附录"_s;
        using Map=mread::PublicationTextMap;
        Map map;
        const auto span=[&](int i) {
            const auto a=ids[i].toArray();
            return Map::Range{a[1].toInt(),a[2].toInt()};
        };
        map.build(source,raw,{{{3,5},span(0)},{{6,8},span(1)},{{9,11},span(2)}});
        const auto second=map.toDom(6,8);
        QVERIFY(second==span(1));
        QCOMPARE(map.toSource(second.first,second.last).first,6);
        QCOMPARE(map.toSource(span(0).first+1,span(0).last).last,5);
        QVERIFY(!map.toDom(9,11).valid());
        map.build(source,raw,{{{6,8},span(0)},{{3,5},span(1)}});
        QVERIFY(!map.toSource(span(1).first,span(1).last).valid());
    }

    void multiNodeSelectionAndAnchor() {
        load(uR"(<!doctype html><meta charset="utf-8"><body><p>序言</p>
            <div hidden>隐藏指示</div><div style="display:none"><span>隐形段落</span></div>
            <p>甲方读到<strong>一行</strong>文字</p>
            <p id="target" style="break-before:page">乙方读到<strong>一行</strong>文字</p></body>)"_s);
        apply({{u"index"_s,true},{u"reflow"_s,true}});
        const auto raw=output.value(u"chapterText"_s).toString();
        QVERIFY(!raw.contains(u"隐藏") && !raw.contains(u"隐形") && raw.contains(u"乙方读到一行文字"));
        const auto source=u"章节标题\n序言\n甲方读到一行文字\n乙方读到一行文字"_s;
        mread::PublicationTextMap map;
        map.build(source,raw);
        const int begin=int(source.lastIndexOf(u"读到一行文"));
        const auto span=map.toDom(begin,begin+5);
        QVERIFY(span.valid());
        QJsonArray marks;
        marks.append(QJsonArray{span.first,span.last,5});
        marks.append(QJsonArray{span.first+2,span.first+4,6});
        apply({{u"focus"_s,QJsonArray{span.first,span.last}}, {u"marks"_s,marks}});
        QCOMPARE(output.value(u"leaf"_s).toInt(),2);
        QCOMPARE(output.value(u"markCount"_s).toInt(),2);
        evaluate(uR"((() => {const p=document.getElementById('target'), r=document.createRange();
            r.setStart(p.firstChild,2); r.setEnd(p.lastChild,1);
            const s=getSelection();s.removeAllRanges();s.addRange(r);
            return {quote:String(s), mark:String([...CSS.highlights.get('mr-note')][0])}})())"_s);
        QCOMPARE(output.value(u"quote"_s),output.value(u"mark"_s));
        apply();
        const auto range=output.value(u"selection"_s).toArray();
        QCOMPARE(range.size(),2);
        const auto native=map.toSource(range.at(0).toInt(),range.at(1).toInt());
        QCOMPARE(native.first,begin);
        QCOMPARE(native.last,begin+5);
        map.build(u"唯一短句 唯一短句"_s,u"唯一短句"_s);
        QVERIFY(!map.toSource(0,4).valid());
        map.build(u"两段 🪶 文字"_s,u"两段🪶文字"_s);
        QVERIFY(!map.toSource(2,3).valid());
        QVERIFY(map.toSource(2,4).valid());
    }

    void integratedSearchAndNote() {
        {
            mread::LibraryModel library;
            const auto file=QStringLiteral(MOREAD_SOURCE_DIR "/samples/01_山海小记.epub");
            const auto imported=library.importFilesLinked({file});
            QCOMPARE(imported.value(u"added"_s).toInt(),1);
            const auto id=library.data(library.index(0),mread::LibraryModel::IdRole).toString();
            mread::ReaderEngine reader(&library);
            QVERIFY(reader.openBook(id));
            reader.setViewSize(940,650,1.);
            auto *pub=qobject_cast<mread::PublicationView*>(reader.publication());
            QVERIFY(pub && pub->supported());
            QQmlEngine qml;
            qml.rootContext()->setContextProperty(u"library"_s,&library);
            QSignalSpy warnings(&qml,&QQmlEngine::warnings);
            QQmlComponent component(&qml,QUrl::fromLocalFile(QStringLiteral(MOREAD_SOURCE_DIR "/qml/components/PublicationWindow.qml")));
            QVERIFY2(component.isReady(),qPrintable(component.errorString()));
            std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"engine"_s,QVariant::fromValue(&reader)}}));
            auto *view=qobject_cast<QQuickWindow*>(object.get());
            QVERIFY(view);
            view->resize(820,580);
            view->show();
            view->requestActivate();
            QTRY_VERIFY_WITH_TIMEOUT(pub->active() || !pub->message().isEmpty(),16000);
            QVERIFY2(pub->active(),qPrintable(pub->message()));
            pub->find(u"废弃的凉亭"_s);
            QTRY_COMPARE(reader.searchCount(),1);
            pub->showResult(0);
            QTRY_VERIFY_WITH_TIMEOUT(pub->linked() || !pub->message().isEmpty(),12000);
            QVERIFY2(pub->linked(),qPrintable(pub->message()));
            QTRY_COMPARE_WITH_TIMEOUT(pub->selectionText(),u"废弃的凉亭"_s,8000);
            QVERIFY(pub->painted()>0);
            const auto chapter=pub->chapter();
            const auto saved=pub->annotate(u"note"_s,u"green"_s,u"核对景物描写"_s);
            QVERIFY2(!saved.isEmpty(),qPrintable(pub->feedback()));
            QCOMPARE(reader.annotationCount(),1);
            const auto mark=reader.annotationsVariant().at(0).toMap();
            QCOMPARE(mark.value(u"text"_s).toString(),u"废弃的凉亭"_s);
            QCOMPARE(mark.value(u"chapter"_s).toInt(),chapter);
            QCOMPARE(mark.value(u"note"_s).toString(),u"核对景物描写"_s);
            reader.clearSearch();
            pub->jump(chapter+1);
            QTRY_VERIFY_WITH_TIMEOUT(pub->active() && pub->chapter()==chapter+1,10000);
            pub->showAnnotation(saved);
            QTRY_VERIFY_WITH_TIMEOUT(pub->chapter()==chapter && pub->painted()==1,10000);
            QCOMPARE(reader.currentChapter(),chapter);
            pub->sync();
            view->resize(520,410);
            view->setProperty("mode",u"search"_s);
            QTest::qWait(180);
            for (const auto &name: {u"cssFind"_s,u"cssQuery"_s,u"cssRunSearch"_s,u"cssSync"_s}) {
                auto *child=view->findChild<QQuickItem*>(name);
                QVERIFY(child);
                if (!child->isVisible()) continue;
                const auto bounds=child->mapRectToScene(child->boundingRect());
                QVERIFY2(bounds.left()>=0 && bounds.right()<=view->width() && bounds.bottom()<=134,qPrintable(name));
            }
            view->close();
            QVERIFY(!pub->active() && pub->selectionText().isEmpty());
            QCOMPARE(warnings.size(),0);
        }
        QSqlDatabase::removeDatabase(u"moread_library"_s);
    }
    void embeddedExactAnchorAndReturn() {
        {
            mread::LibraryModel library;
            const auto source=QStringLiteral(MOREAD_SOURCE_DIR "/samples/01_山海小记.epub");
            const auto imported=library.importFilesLinked({source});
            QCOMPARE(imported.value(u"added"_s).toInt(),1);
            mread::ReaderEngine reader(&library);
            QVERIFY(reader.openBook(library.data(library.index(0),mread::LibraryModel::IdRole).toString()));
            reader.setViewSize(845,550,1.);
            auto *pub=qobject_cast<mread::PublicationView*>(reader.publication());
            QVERIFY(pub && pub->supported());
            QQmlEngine qml;
            qml.rootContext()->setContextProperty(u"library"_s,&library);
            QSignalSpy warnings(&qml,&QQmlEngine::warnings);
            QQuickWindow shell;
            shell.resize(880,615);
            shell.show();
            shell.requestActivate();
            QQmlComponent component(&qml,QUrl::fromLocalFile(QStringLiteral(MOREAD_SOURCE_DIR "/qml/components/PublicationHost.qml")));
            QVERIFY2(component.isReady(),qPrintable(component.errorString()));
            std::unique_ptr<QObject> host(component.createWithInitialProperties({{u"engine"_s,QVariant::fromValue(&reader)}}));
            auto *item=qobject_cast<QQuickItem*>(host.get());
            QVERIFY2(item,qPrintable(component.errorString()));
            item->setSize(QSizeF(844,570));
            item->setPosition(QPointF(14,28));
            item->setParentItem(shell.contentItem());
            auto *view=item->property("window").value<QWindow*>();
            QVERIFY(view && view->property("embedded").toBool());
            QTRY_COMPARE(view->parent(),static_cast<QWindow*>(&shell));
            QTRY_VERIFY_WITH_TIMEOUT(pub->active() || !pub->message().isEmpty(),20000);
            QVERIFY2(pub->active(),qPrintable(pub->message()));
            QTRY_COMPARE(view->size(),QSize(844,570));
            int n=-1;
            const auto titles=pub->chapters();
            for (int i=0;i<titles.size();++i) if (titles[i].contains(u"河边")) n=i;
            QVERIFY2(n>=0,qPrintable(titles.join(u',')));
            pub->jump(n);
            QTRY_VERIFY_WITH_TIMEOUT(pub->chapter()==n && pub->linked(),15000);
            QTRY_VERIFY_WITH_TIMEOUT(view->property("mappedPosition").toBool(),5000);
            QCOMPARE(reader.currentChapter(),n);
            QVERIFY(reader.currentChapterTitle().contains(u"河边"));
            item->setSize(QSizeF(682,505));
            QTRY_COMPARE(view->size(),QSize(682,505));
            pub->find(u"旧书店"_s);
            QTRY_COMPARE_WITH_TIMEOUT(reader.searchCount(),1,6000);
            pub->showResult(0);
            QTRY_COMPARE_WITH_TIMEOUT(pub->selectionText(),u"旧书店"_s,8000);
            view->setProperty("mode",u"select"_s);
            auto *button=view->findChild<QQuickItem*>(u"cssUse"_s);
            QVERIFY(button && button->isVisible());
            QSignalSpy leaving(item,SIGNAL(dismissed()));
            QVERIFY(QMetaObject::invokeMethod(button,"clicked"));
            QTRY_COMPARE(leaving.size(),1);
            QTRY_VERIFY(!pub->active());
            QCOMPARE(reader.selectedText(),u"旧书店"_s);
            QCOMPARE(reader.currentChapter(),n);
            QVERIFY(shell.isVisible());
            QCOMPARE(warnings.size(),0);
        }
        QSqlDatabase::removeDatabase(u"moread_library"_s);
    }
    void cleanupTestCase() {
        if (controller) controller->Close();
        web.Reset();
        controller.Reset();
        if (initialized) CoUninitialize();
    }
};
QTEST_MAIN(PublicationTests)
#include "test_publication.moc"
