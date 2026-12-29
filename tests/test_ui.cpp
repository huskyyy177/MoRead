#include "ReaderWindowFixture.h"

class UiTests : public ReaderWindowFixture
{
    Q_OBJECT
private slots:
    void initTestCase() { startWindow(true); }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void startLanguageAndKeyboard()
    {
        window->resize(830, 560);
        const QString pref = QStringLiteral("uiLanguage");
        QCOMPARE(library->preferences().value(pref).toString(), QStringLiteral("zh"));
        const auto first = library->data(library->index(0), LibraryModel::TitleRole);
        click(QStringLiteral("startSettings"));
        auto *language = visual(QStringLiteral("setting_uiLanguage"));
        QVERIFY(language);
        QTRY_VERIFY(language->hasActiveFocus());
        key(Qt::Key_Down);
        QTRY_COMPARE(library->preferences().value(pref).toString(), QStringLiteral("en"));
        QTRY_COMPARE(item(QStringLiteral("shelfHeading"))->property("text").toString(), QStringLiteral("My library"));
        QCOMPARE(window->title(), QStringLiteral("MoRead · Local e-book reader"));
        QCOMPARE(language->property("currentText").toString(), QStringLiteral("English"));
        QCOMPARE(reader->shortcutList().first().toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Next page"));
        QCOMPARE(library->data(library->index(0), LibraryModel::TitleRole),first);
        QVERIFY(!library->setPreference(pref, QStringLiteral("fr")));
        QCOMPARE(QSettings().value(QStringLiteral("preferences/uiLanguage")).toString(), QStringLiteral("en"));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("setting_uiLanguage")));
        open(library->findBookId(QStringLiteral("阅读的艺术")));
        reader->goToPage(2);
        QVERIFY(reader->locationText().startsWith(QStringLiteral("Page")));
        const auto id = reader->bookId();
        key(Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(visual(QStringLiteral("setting_uiLanguage")));
        QCOMPARE(language->property("currentIndex").toInt(), 1);
        key(Qt::Key_Up);
        QTRY_COMPARE(library->preferences().value(pref).toString(), QStringLiteral("zh"));
        QCOMPARE(reader->bookId(), id);
        QCOMPARE(reader->currentPage(), 2);
        QVERIFY(reader->locationText().contains(QStringLiteral("页")));
        key(Qt::Key_Escape);
        window->resize(1380,880);
    }

    void openEveryFormat()
    {
        QStringList ids;
        for (int i = 0; i < library->count(); ++i)
            ids.append(library->data(library->index(i), LibraryModel::IdRole).toString());
        for (const auto &id : ids) {
            open(id);
            QVERIFY(!window->grabWindow().isNull());
            QVERIFY(reader->errorMessage().isEmpty());
            reader->goToPage(0);
            if (reader->totalPages() > 1) {
                key(Qt::Key_Right);
                QCOMPARE(reader->currentPage(), 1);
                key(Qt::Key_Left);
                QCOMPARE(reader->currentPage(), 0);
            }
            backToShelf();
        }
    }

    void pageFieldShortcutsAndScrub()
    {
        open(library->findBookId(QStringLiteral("阅读的艺术")));
        reader->goToPage(0);
        key(Qt::Key_G, Qt::ControlModifier);
        auto *input = item(QStringLiteral("pageInput"));
        QVERIFY(input && input->hasActiveFocus());
        type(QStringLiteral("3"));
        key(Qt::Key_Return);
        QCOMPARE(reader->currentPage(), 2);
        key(Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(reader->currentPage(), 0);
        key(Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(reader->currentPage(), 2);
        QVERIFY(reader->setShortcut(QStringLiteral("bookmark"), QStringLiteral("Ctrl+Shift+M")));
        QVERIFY(!reader->setShortcut(QStringLiteral("search"), QStringLiteral("Ctrl+Shift+M")));
        key(Qt::Key_B, Qt::ControlModifier);
        QVERIFY(reader->bookmarks().isEmpty());
        key(Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(reader->bookmarks().size(), 1);
        key(Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(reader->bookmarks().isEmpty());
        QVERIFY(reader->setShortcut(QStringLiteral("bookmark"), QString()));
        auto *slider = item(QStringLiteral("progressSlider"));
        QVERIFY(slider);
        const auto point = [slider](qreal x) {
            return slider->mapToScene(QPointF(slider->width() * x, slider->height() / 2)).toPoint();
        };
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point(0.65));
        QTest::mouseMove(window, point(0.97));
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point(0.97));
        QCOMPARE(reader->currentPage(), reader->totalPages() - 1);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point(0.02));
        QCOMPARE(reader->currentPage(), 0);
    }

    void marginDoesNotConsumeTypingOrLoseLastEdit()
    {
        const auto id = library->findBookId(QStringLiteral("山海"));
        open(id);
        evaluate(QStringLiteral("appWindow.readerItem().marginOpen = true"));
        auto *edit = item(QStringLiteral("marginText"));
        QVERIFY(edit);
        edit->forceActiveFocus();
        type(QStringLiteral("开头"));
        key(Qt::Key_P);
        key(Qt::Key_C);
        key(Qt::Key_Space);
        key(Qt::Key_D);
        QVERIFY(!reader->penMode());
        QVERIFY(!reader->continuous());
        QCOMPARE(reader->currentPage(), 0);
        const QString text = edit->property("text").toString();
        QCOMPARE(text.toLower(), QStringLiteral("开头pc d"));
        backToShelf(); // Deliberately do not wait for the 650 ms autosave.
        QCOMPARE(library->marginNote(id).value(QStringLiteral("text")).toString(), text);
        open(id);
        QCOMPARE(item(QStringLiteral("marginText"))->property("text").toString(), text);
        reader->lookupText(QStringLiteral("offline"));
        QVERIFY(reader->lookupVisible());
        reader->closeLookup();
        QVERIFY(!reader->lookupVisible() && reader->lookupQuery().isEmpty());
    }

    void searchAndEscape()
    {
        open(library->findBookId(QStringLiteral("山海")));
        key(Qt::Key_F, Qt::ControlModifier);
        QTRY_COMPARE(evaluate(QStringLiteral("appWindow.readerItem().activePanel")).toString(), QStringLiteral("search"));
        type(QStringLiteral("海"));
        key(Qt::Key_Return);
        QTRY_VERIFY(reader->searchCount() > 0);
        QCOMPARE(reader->currentSearchIndex(), 0);
        QCOMPARE(evaluate(QStringLiteral("appWindow.readerItem().activePanel")).toString(), QString());
        key(Qt::Key_P);
        QVERIFY(reader->penMode());
        key(Qt::Key_Escape);
        QVERIFY(!reader->penMode());
        QVERIFY(reader->hasBook());
        key(Qt::Key_Escape);
        QVERIFY(!reader->hasBook());
    }

    void passwordRetryCancelAndUnlock()
    {
        const auto result = library->importFiles({QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/locked.pdf")});
        QCOMPARE(result.value(QStringLiteral("added")).toInt(), 1);
        const auto id = library->findBookId(QStringLiteral("locked"));
        open(id);
        QTRY_VERIFY(item(QStringLiteral("pdfPassword"))->hasActiveFocus());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!reader->hasBook());
        open(id);
        QTRY_VERIFY(item(QStringLiteral("pdfPassword"))->hasActiveFocus());
        type(QStringLiteral("incorrect"));
        key(Qt::Key_Return);
        QVERIFY(reader->pdfPasswordRequired());
        type(QStringLiteral("read-42"));
        key(Qt::Key_Return);
        QTRY_COMPARE(reader->totalPages(), 2);
        QVERIFY(!reader->pdfPasswordRequired());
    }

    void librarySearchOpensMatchingPdfPage()
    {
        QTRY_VERIFY(visual(QStringLiteral("shelfTextSearch")));
        click(QStringLiteral("shelfTextSearch"));
        QTRY_VERIFY(visual(QStringLiteral("libraryFullText")) && visual(QStringLiteral("libraryFullText"))->hasActiveFocus());
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("libraryFullText")));
        key(Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(visual(QStringLiteral("libraryFullText")) && visual(QStringLiteral("libraryFullText"))->hasActiveFocus());
        type(QStringLiteral("让阅读来到身边"));
        key(Qt::Key_Return);
        click(QStringLiteral("libraryHit0"));
        QTRY_COMPARE(reader->bookId(), library->findBookId(QStringLiteral("阅读的艺术")));
        QTRY_COMPARE(reader->currentPage(), 3);
        QCOMPARE(reader->currentSearchIndex(), 0);
        QCOMPARE(reader->searchQuery(), QStringLiteral("让阅读来到身边"));
    }

    void shelfContextMenuFilterAndMultiSelect()
    {
        const auto count = library->totalCount();
        const auto create = [&](const QString &name, const QByteArray &text) {
            QFile f(dir.filePath(name));
            if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
                return QString();
            f.close();
            return f.fileName();
        };
        const QString fileA = create(QStringLiteral("trial-A.txt"), "Sample alpha.");
        const QString fileB = create(QStringLiteral("trial-B.txt"), "Sample beta.");
        QCOMPARE(library->importFiles({fileA, fileB}).value(QStringLiteral("added")).toInt(), 2);
        const auto idA = library->findBookId(QStringLiteral("trial-A"));
        const auto idB = library->findBookId(QStringLiteral("trial-B"));
        const QString card = QStringLiteral("bookCard_") + idA;
        library->setSearchQuery(QStringLiteral("trial-"));
        QTRY_COMPARE(library->count(), 2);
        click(card, Qt::RightButton);
        click(QStringLiteral("bookAction_编辑书籍信息…"));
        click(QStringLiteral("meta_title"));
        key(Qt::Key_A, Qt::ControlModifier);
        type(QStringLiteral("trial-重命名"));
        click(QStringLiteral("saveMetadata"));
        QTRY_COMPARE(library->getBook(idA).value(QStringLiteral("title")).toString(), QStringLiteral("trial-重命名"));
        click(card, Qt::RightButton);
        click(QStringLiteral("bookAction_分类与标签…"));
        click(QStringLiteral("bookCollections"));
        type(QStringLiteral("随笔，文学"));
        click(QStringLiteral("bookTags"));
        type(QStringLiteral("试读"));
        click(QStringLiteral("saveOrganize"));
        QCOMPARE(library->bookCollections(idA).size(), 2);
        QCOMPARE(library->bookTags(idA), QStringList{QStringLiteral("试读")});
        click(QStringLiteral("shelfMore"));
        click(QStringLiteral("shelfAction_分类与标签筛选…"));
        click(QStringLiteral("filter_随笔"));
        QCOMPARE(library->count(), 1);
        QCOMPARE(library->collection(), QStringLiteral("随笔"));
        library->setCollection(QStringLiteral("all"));
        library->setSearchQuery(QStringLiteral("trial-"));
        click(card, Qt::LeftButton, Qt::ControlModifier);
        QTRY_VERIFY(visual(QStringLiteral("removeSelected")));
        click(QStringLiteral("bookCard_") + idB);
        QCOMPARE(item(QStringLiteral("libraryPage"))->property("selectedCount").toInt(), 2);
        click(QStringLiteral("removeSelected"));
        QTRY_VERIFY(visual(QStringLiteral("confirmRemoveBooks")));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!visual(QStringLiteral("confirmRemoveBooks")));
        QCOMPARE(library->totalCount(), count + 2);
        click(QStringLiteral("removeSelected"));
        click(QStringLiteral("confirmRemoveBooks"));
        QCOMPARE(library->totalCount(), count);
        QVERIFY(QFileInfo::exists(fileA));
        QVERIFY(QFileInfo::exists(fileB));
        library->setSearchQuery(QString());
    }

    void textLinkAndNoteSelection()
    {
        QFile f(dir.filePath(QStringLiteral("footnotes.html")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QStringLiteral("<html><body><p><a href='#fn1'>阅读脚注</a></p>"
                               "<p>清晨的阳光照进窗子，一本电子书在桌面上打开，可以选中这一整行字。</p>"
                               "<aside id='fn1'>脚注原文</aside></body></html>").toUtf8());
        f.close();
        QCOMPARE(library->importFiles({f.fileName()}).value(QStringLiteral("added")).toInt(), 1);
        const auto id = library->findBookId(QStringLiteral("footnotes"));
        open(id);
        auto *stage = item(QStringLiteral("readingStage"));
        QPointF link;
        for (int y = 10; y < 250 && link.isNull(); y += 3)
            for (int x = 20; x < stage->width() - 10; x += 4)
                if (reader->hasLinkAt(x, y)) {
                    link = QPointF(x + 2, y + 2);
                    break;
                }
        QVERIFY(!link.isNull());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, stage->mapToScene(link).toPoint());
        QTRY_VERIFY(reader->footnoteVisible());
        QCOMPARE(reader->footnoteText(), QStringLiteral("脚注原文"));
        key(Qt::Key_Escape);
        QTRY_VERIFY(!reader->footnoteVisible());
        const auto drag = [&] {
            auto start = stage->mapToScene(link + QPointF(0, 46)).toPoint();
            auto end = start + QPoint(210, 0);
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
            QTest::mouseMove(window, end);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
            QTRY_VERIFY(reader->hasSelection());
            QVERIFY(!reader->selectedText().isEmpty());
        };
        drag();
        click(QStringLiteral("highlightSelection"));
        QTRY_COMPARE(reader->annotationsVariant().size(), 1);
        drag();
        click(QStringLiteral("underlineSelection"));
        QTRY_COMPARE(reader->annotationsVariant().size(), 2);
        drag();
        click(QStringLiteral("noteSelection"));
        QTRY_VERIFY(visual(QStringLiteral("annotationEditor")) && visual(QStringLiteral("annotationEditor"))->hasActiveFocus());
        type(QStringLiteral("随手记录"));
        const auto selected = reader->selectedText();
        const auto size = window->size();
        window->resize(1120, 740);
        reader->setFontSize(28);
        QTest::qWait(190);
        QVERIFY(reader->hasSelection());
        QCOMPARE(reader->selectedText(), selected);
        click(QStringLiteral("saveAnnotation"));
        window->resize(size);
        QTRY_COMPARE(reader->annotationsVariant().size(), 3);
        backToShelf();
        open(id);
        QCOMPARE(reader->annotationsVariant().size(), 3);
        QCOMPARE(reader->annotationsVariant().first().toMap().value(QStringLiteral("note")).toString(), QStringLiteral("随手记录"));
    }

    void compactReadingControls()
    {
        const auto initial = window->size();
        const auto id = library->findBookId(QStringLiteral("阅读的艺术"));
        window->resize(820, 480);
        click(QStringLiteral("shelfMore"));
        QTRY_VERIFY(visual(QStringLiteral("shelfAction_检测丢失的书籍文件")));
        key(Qt::Key_Escape);
        open(id);
        reader->jumpToPage(3);
        click(QStringLiteral("thumbnailToggle"));
        QTRY_VERIFY(visual(QStringLiteral("thumbnail_3")));
        QTRY_VERIFY(visual(QStringLiteral("thumbnailList"))->property("contentY").toReal() > 0);
        click(QStringLiteral("thumbnail_3"));
        click(QStringLiteral("marginToggle"));
        QVERIFY(!visual(QStringLiteral("thumbnailList")));
        reader->lookupText(QStringLiteral("offline"));
        QTRY_VERIFY(visual(QStringLiteral("lookupInput")));
        click(QStringLiteral("marginPageTab"));
        auto *sketch = visual(QStringLiteral("marginSketch"));
        QVERIFY(sketch);
        const auto box = sketch->mapRectToScene(sketch->boundingRect());
        QVERIFY(window->contentItem()->boundingRect().contains(box));
        const auto *bar = visual(QStringLiteral("marginPanel"));
        QVERIFY(bar && bar->mapRectToScene(bar->boundingRect()).contains(box));
        click(QStringLiteral("displaySettings"));
        QTRY_COMPARE(evaluate(QStringLiteral("appWindow.readerItem().activePanel")).toString(), QStringLiteral("settings"));
        key(Qt::Key_Escape);
        window->resize(initial);
    }

    void importReportAndOpenExisting()
    {
        const auto count = library->totalCount();
        const auto input = QStringLiteral(MOREAD_SOURCE_DIR "/samples/01_山海小记.epub");
        const auto invalid = dir.filePath(QStringLiteral("not-found.txt"));
        QVERIFY(library->startImport({input, invalid}));
        QTRY_VERIFY(!library->busy());
        QTRY_VERIFY(visual(QStringLiteral("closeImportReport")));
        click(QStringLiteral("closeImportReport"));
        QCOMPARE(library->totalCount(), count);
        QVERIFY(library->startImport({input}, false, true));
        QTRY_VERIFY(!library->busy());
        QTRY_VERIFY(reader->hasBook());
        QCOMPARE(reader->bookId(), library->findBookId(QStringLiteral("山海")));
        QCOMPARE(library->totalCount(), count);
    }

    void zoomedWheelBarAndDrag()
    {
        open(library->findBookId(QStringLiteral("阅读的艺术")));
        reader->resetZoom();
        reader->setFitWidth(false);
        reader->setFitHeight(false);
        reader->goToPage(0);
        auto *stage = item(QStringLiteral("readingStage"));
        const auto center = stage->mapToScene(stage->boundingRect().center()).toPoint();
        auto wheel = [&](int delta, Qt::KeyboardModifiers mods) {
            QWheelEvent ev(center, window->mapToGlobal(center), QPoint(), QPoint(0, delta),
                           Qt::NoButton, mods, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &ev);
            QCoreApplication::processEvents();
        };
        QVERIFY(!stage->property("canPan").toBool());
        wheel(120, Qt::ControlModifier);
        QCOMPARE(reader->zoomPercent(), 125);
        QVERIFY(reader->canPan());
        QVERIFY(stage->property("canPan").toBool());
        QTRY_VERIFY(visual(QStringLiteral("verticalThumb")));
        wheel(-120, Qt::NoModifier);
        QVERIFY(reader->panY() < -1);
        QCOMPARE(reader->currentPage(), 0);
        const auto drag = [&](QPoint a, QPoint b) {
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, a);
            QTest::mouseMove(window, b);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, b);
            QCoreApplication::processEvents();
        };
        const auto y = reader->panY();
        click(QStringLiteral("tool_hand"));
        drag(center, center + QPoint(0, 40));
        QVERIFY(reader->panY() > y + 30);
        QTest::qWait(60);
        auto *handle = visual(QStringLiteral("verticalThumb"));
        const auto point = handle->mapToScene(handle->boundingRect().center()).toPoint();
        const auto moved = reader->panY();
        drag(point, point + QPoint(0, 26));
        QVERIFY(reader->panY() < moved);
        wheel(-120, Qt::ControlModifier);
        QCOMPARE(reader->zoomPercent(), 100);
        QVERIFY(!stage->property("canPan").toBool());
        QVERIFY(!visual(QStringLiteral("verticalThumb")));
        QVERIFY(!reader->hasSelection());
    }

    void continuousScreenAndFixedSettings()
    {
        const auto id = library->findBookId(QStringLiteral("阅读的艺术"));
        open(id);
        reader->resetTypography();
        reader->goToPage(0);
        reader->setContinuous(true);
        key(Qt::Key_Space);
        QVERIFY(reader->currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble() > 0.7);
        key(Qt::Key_PageUp);
        QCOMPARE(reader->currentPage(), 0);
        QCOMPARE(reader->currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble(), 0.0);
        key(Qt::Key_Down);
        QVERIFY(reader->currentLocatorVariant().value(QStringLiteral("scrollOffset")).toDouble() > 0);
        key(Qt::Key_Up);
        reader->setContinuous(false);
        click(QStringLiteral("displaySettings"));
        QTest::qWait(320);
        QVERIFY(!visual(QStringLiteral("reflowTypography")));
        click(QStringLiteral("fixed_fitWidth"));
        QVERIFY(reader->fitWidth());
        QVERIFY(reader->canPan());
        click(QStringLiteral("fixed_crop"));
        QVERIFY(reader->cropMargins());
        click(QStringLiteral("fixed_dark"));
        QVERIFY(reader->pdfDark());
        click(QStringLiteral("fixed_fitPage"));
        QVERIFY(!reader->fitWidth() && !reader->fitHeight());
        key(Qt::Key_Escape);
        reader->setDualPage(true);
        reader->jumpToPage(3);
        reader->rotateClockwise();
        reader->zoomIn();
        reader->resetTypography();
        QCOMPARE(reader->rotation(), 0);
        QCOMPARE(reader->zoomPercent(), 100);
        QCOMPARE(reader->currentPage(), 3);
        QVERIFY(!reader->pdfDark() && !reader->cropMargins() && !reader->activeDual());
        backToShelf();
        open(id);
        QCOMPARE(reader->currentPage(), 3);
        QCOMPARE(reader->rotation(), 0);
        QVERIFY(!reader->pdfDark() && !reader->cropMargins() && !reader->activeDual());
    }

    void resolveMarginConflictInWindow()
    {
        const auto id = library->findBookId(QStringLiteral("量子花园"));
        open(id);
        click(QStringLiteral("marginToggle"));
        auto *area = item(QStringLiteral("marginText"));
        QVERIFY(area);
        QVERIFY(library->saveMarginNote(id, {{QStringLiteral("text"), QStringLiteral("另一窗口的内容")}}));
        area->forceActiveFocus();
        type(QStringLiteral("当前内容"));
        QVERIFY(QMetaObject::invokeMethod(window, "closeReader"));
        QTRY_VERIFY(reader->hasBook());
        QTRY_VERIFY(visual(QStringLiteral("mergeMargin")));
        click(QStringLiteral("mergeMargin"));
        const auto merged = library->marginNote(id).value(QStringLiteral("text")).toString();
        QVERIFY(merged.contains(QStringLiteral("另一窗口的内容")));
        QVERIFY(merged.contains(QStringLiteral("当前内容")));
        backToShelf();
        open(id);
        QCOMPARE(item(QStringLiteral("marginText"))->property("text").toString(), merged);
    }

    void closingWindowSavesNotes()
    {
        const auto id = library->findBookId(QStringLiteral("星光"));
        open(id);
        evaluate(QStringLiteral("appWindow.readerItem().marginOpen = true"));
        auto *edit = item(QStringLiteral("marginText"));
        QVERIFY(edit);
        edit->forceActiveFocus();
        type(QStringLiteral("未等计时器"));
        window->close();
        QCOMPARE(library->marginNote(id).value(QStringLiteral("text")).toString(), QStringLiteral("未等计时器"));
        QVERIFY(!reader->hasBook());
    }
};

QTEST_MAIN(UiTests)
#include "test_ui.moc"
