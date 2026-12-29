#include "ReaderWindowFixture.h"
#include "core/DocumentInspector.h"
#include "core/OcrService.h"
#include "core/ResearchDesk.h"
#include <QPdfWriter>
#include <QPainter>

using namespace Qt::StringLiterals;

class LiteTests final : public ReaderWindowFixture {
    Q_OBJECT
private slots:
    void initTestCase() { startWindow(true); }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void offlineLibraryAndReader()
    {
        QVERIFY(library->lite());
        QVERIFY(window->title().contains(u"Lite"));
        QVERIFY(!library->ocrService()->available());
        QVERIFY(!reader->localTranslationAvailable());
        auto *inspection=qobject_cast<DocumentInspector*>(reader->inspector());
        QVERIFY(inspection);
        auto *research=qobject_cast<ResearchDesk*>(inspection->research());
        QVERIFY(research && !research->answerAvailable() && !research->semanticAvailable() && !research->translationAvailable());
        QVERIFY(!research->translate(dir.filePath(u"test.html"_s),true));
        QVERIFY(!research->ask({0},true));
        reader->setAllowNetwork(true);
        QVERIFY(!reader->allowNetwork());
        reader->translateText(u"test"_s,true);
        QVERIFY(!reader->lookupLoading() && !reader->lookupVisible());
        reader->lookupText(u"reader"_s);
        QVERIFY(reader->lookupSuccess() && !reader->lookupResult().isEmpty());
        reader->closeLookup();
        click(u"startSettings"_s);
        QTRY_VERIFY(visual(u"setting_uiLanguage"_s));
        QVERIFY(!visual(u"setting_ocrAuto"_s));
        key(Qt::Key_Escape);
        open(library->findBookId(u"阅读的艺术"_s));
        QVERIFY(!reader->ocrSupported() && !visual(u"ocrButton"_s));
        QVERIFY(visual(u"pdfToolsButton"_s));
        QVERIFY(reader->selectPageRange(0,0,-1));
        const auto id=reader->addAnnotationFromSelection(u"underline"_s,u"#1f62a4"_s,{});
        QVERIFY(!id.isEmpty());
        const auto a=library->annotationRecords(reader->bookId()).first();
        QCOMPARE(a.color,u"#1f62a4"_s);
        QVERIFY(!a.rects.isEmpty());
        reader->removeAnnotation(id);
    }

    void keywordSearchWithoutModels()
    {
        ResearchIndex index;
        index.passages={{0,0,u"MoRead Lite offline reading"_s,false,0},{1,0,u"second page"_s,false,0}};
        const auto result=index.search(u"reading"_s,u"keyword"_s,{},[](int){});
        QCOMPARE(result.size(),1);
        QCOMPARE(result.first().toMap().value(u"page"_s).toInt(),0);
        open(library->findBookId(u"山海"_s));
        reader->toggleBookmark();
        QVERIFY(reader->isCurrentPageBookmarked());
        reader->toggleBookmark();
        QVERIFY(!reader->isCurrentPageBookmarked());
    }

    void wordGridAndChapterLink()
    {
        QSignalSpy ready(library.get(), &LibraryModel::structuresReady);
        key(Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(visual(u"toolFilter"_s) && visual(u"toolFilter"_s)->hasActiveFocus());
        type(u"Word 表格"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY(visual(u"structureQuery"_s));
        click(u"structureQuery"_s);
        type(u"读诗与随笔"_s);
        QTRY_VERIFY(!ready.isEmpty() && visual(u"resultGrid"_s));
        const auto list=ready.last().first().toMap().value(u"entries"_s).toList();
        QCOMPARE(list.size(),1);
        const auto table=list.first().toMap();
        QVERIFY(table.value(u"fromWord"_s).toBool());
        QVERIFY(table.value(u"body"_s).toString().contains(u"清晨\t30 分钟\t读诗与随笔"));
        QVERIFY(library->structureCurrent(table));
        QCOMPARE(visual(u"resultGrid"_s)->property("columns").toInt(),3);
        click(u"pinStructure"_s);
        QTRY_VERIFY(visual(u"pinnedGrid"_s));
        click(u"switchGrid"_s);
        QVERIFY(!visual(u"resultGrid"_s));
        click(u"openPinnedStructure"_s);
        QTRY_COMPARE(reader->bookId(),table.value(u"bookId"_s).toString());
        QTRY_COMPARE(reader->currentChapter(),table.value(u"page"_s).toInt());
    }

    void compareSourcesWithoutModels()
    {
        window->resize(1130,760);
        const auto html=dir.filePath(u"Morning.html"_s);
        const auto pdf=dir.filePath(u"Noon.pdf"_s);
        {
            QFile f(html);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("<!DOCTYPE html><html><head><title>Observations</title></head><body>"
                    "<p>At the harbor station the water level reached 129 cm at sunrise.</p></body></html>");
            QPdfWriter writer(pdf);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.setFont(QFont(u"Arial"_s,12));
            painter.drawText(28,60,u"At the harbor station the water level reached 148 cm at noon."_s);
            painter.end();
        }
        auto *inspection=qobject_cast<DocumentInspector*>(reader->inspector());
        QVERIFY(inspection);
        auto *desk=qobject_cast<ResearchDesk*>(inspection->research());
        QVERIFY(desk);
        QVERIFY(QMetaObject::invokeMethod(window,"inspectDocument",Q_ARG(QVariant,QVariant()),Q_ARG(QVariant,QVariant(html))));
        QTRY_VERIFY_WITH_TIMEOUT(!inspection->busy(),30000);
        click(u"inspectionResearch"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!desk->busy() && !inspection->busy(),30000);
        QVERIFY(!visual(u"researchSection_1"_s));
        click(u"researchSection_5"_s);
        click(u"researchKeep_0"_s);
        click(u"researchClose"_s);
        QVERIFY(inspection->inspectFile(pdf));
        QTRY_VERIFY_WITH_TIMEOUT(!inspection->busy(),30000);
        QVERIFY(!visual(u"inspectionSection_5"_s));
        click(u"inspectionResearch"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!desk->busy() && !inspection->busy(),30000);
        click(u"researchSection_5"_s);
        click(u"researchCombine"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!desk->busy(),10000);
        QVERIFY2(desk->combined(),qPrintable(desk->message()));
        click(u"researchGraph"_s);
        QTRY_VERIFY(visual(u"sharedTerms"_s));
        QVERIFY(visual(u"sharedTerms"_s)->property("count").toInt()>1);
        click(u"termChoice_1"_s);
        QTRY_VERIFY(visual(u"termLocation_0"_s) && visual(u"termLocation_1"_s));
        const auto saveShot=[&](const QString &name) {
            const auto folder=qEnvironmentVariable("MOREAD_INSPECTION_SHOTS");
            if (folder.isEmpty()) return;
            QTest::mouseMove(window,QPoint(5,5));
            QTest::qWait(170);
            QVERIFY(window->grabWindow().save(QDir(folder).filePath(name+u".png"_s)));
        };
        saveShot(u"shared-term"_s);
        click(u"closeReferenceGraph"_s);
        click(u"researchCompare"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!desk->busy() && !desk->comparison().isEmpty(),8000);
        QCOMPARE(desk->comparison().value(u"counts"_s).toMap().value(u"changed"_s).toInt(),1);
        click(u"closePassageDiff"_s);
        click(u"researchCombinedSearch"_s);
        click(u"researchQuery"_s);
        type(u"harbor"_s);
        key(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!desk->busy(),10000);
        QCOMPARE(desk->results().size(),2);
        click(u"researchEvidence_0"_s);
        click(u"researchEvidence_1"_s);
        click(u"compareEvidence"_s);
        QTRY_VERIFY(visual(u"evidenceNumbers_0"_s) && visual(u"evidenceNumbers_1"_s));
        const auto readings=visual(u"evidenceNumbers_0"_s)->property("text").toString()+
                            visual(u"evidenceNumbers_1"_s)->property("text").toString();
        QVERIFY2(readings.contains(u"129") && readings.contains(u"148"),qPrintable(readings));
        saveShot(u"evidence-review"_s);
        click(u"closeEvidenceComparison"_s);
        click(u"researchClose"_s);
        click(u"inspectionClose"_s);
    }
};
QTEST_MAIN(LiteTests)
#include "test_lite.moc"
