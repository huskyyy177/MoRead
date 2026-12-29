#include "ReaderWindowFixture.h"
#include <QPdfDocument>

// These cases start with a known SQLite record. They exercise editing an
// existing library independently of the import pipeline.
class EditingTests : public ReaderWindowFixture
{
    Q_OBJECT
    const QString bookId = QStringLiteral("editing");
    const QString initial = QStringLiteral("原来写的想法");
    const QString excerpt = QStringLiteral("在书页之间");

    QString makeNote()
    {
        return library->addAnnotation(bookId, {{QStringLiteral("text"), excerpt},
            {QStringLiteral("note"), initial}, {QStringLiteral("type"), QStringLiteral("note")},
            {QStringLiteral("pos"), 2}, {QStringLiteral("length"), excerpt.size()},
            {QStringLiteral("locator"), QVariantMap{{QStringLiteral("bookId"), bookId},
                                                    {QStringLiteral("resourceId"), QStringLiteral("0")},
                                                    {QStringLiteral("textOffset"), 2}}}});
    }

    void showNotes()
    {
        open(bookId);
        evaluate(QStringLiteral("appWindow.showPanel('annotations')"));
        QTest::qWait(320);
    }

    void edit(const QString &id, const QString &text)
    {
        showNotes();
        click(QStringLiteral("editAnnotation_") + id);
        QTRY_VERIFY(visual(QStringLiteral("annotationEditor")) && visual(QStringLiteral("annotationEditor"))->hasActiveFocus());
        key(Qt::Key_A, Qt::ControlModifier);
        type(text);
        QCOMPARE(visual(QStringLiteral("annotationEditor"))->property("text").toString(), text);
    }

private slots:
    void initTestCase()
    {
        startWindow(false);
        BookRecord book;
        book.id = bookId;
        book.title = QStringLiteral("笔记练习");
        book.fileName = QStringLiteral("editor.txt");
        book.format = QStringLiteral("txt");
        book.formatLabel = QStringLiteral("TXT");
        book.coverName = QStringLiteral("editor.png");
        QImage cover(48, 64, QImage::Format_RGB32);
        cover.fill(Qt::darkBlue);
        QVERIFY(cover.save(LibraryStore::coversDir() + QLatin1Char('/') + book.coverName));
        QFile text(LibraryStore::booksDir() + QLatin1Char('/') + book.fileName);
        QVERIFY(text.open(QIODevice::WriteOnly));
        QVERIFY(text.write(QStringLiteral("我们在书页之间遇见彼此。\n").repeated(260).toUtf8()) > 0);
        text.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
    }

    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void keepBothNoteVersions()
    {
        const auto id = makeNote();
        const auto ours = QStringLiteral("<b>本窗口</b>\n补充一条");
        const auto theirs = QStringLiteral("另一个窗口的新版");
        edit(id, ours);
        LibraryModel other;
        QVERIFY(other.updateAnnotationNote(bookId, id, theirs));
        key(Qt::Key_Return, Qt::ControlModifier);
        QTRY_VERIFY(visual(QStringLiteral("saveAnnotation")));
        QCOMPARE(visual(QStringLiteral("saveAnnotation"))->property("text").toString(), QStringLiteral("另存笔记"));
        click(QStringLiteral("saveAnnotation"));
        QVERIFY(!visual(QStringLiteral("annotationEditor")));
        QList<AnnotationRecord> records;
        QVERIFY(LibraryStore::loadAnnotations(bookId, records));
        QVERIFY(records.size() >= 2);
        QCOMPARE(records.at(0).note, ours);
        QCOMPARE(records.at(0).text, excerpt);
        QCOMPARE(records.at(0).locator.textOffset, 2);
        QVERIFY(records.at(0).id != id);
        QCOMPARE(records.at(1).note, theirs);
        QCOMPARE(records.at(1).id, id);
    }

    void staleDeleteCannotDiscardNewNote()
    {
        const auto id = makeNote();
        showNotes();
        click(QStringLiteral("deleteAnnotation_") + id);
        QTRY_VERIFY(visual(QStringLiteral("confirmAnnotationDelete")));
        LibraryModel other;
        const auto latest = QStringLiteral("在确认框出现后修改");
        QVERIFY(other.updateAnnotationNote(bookId, id, latest));
        click(QStringLiteral("confirmAnnotationDelete"));
        QCOMPARE(reader->annotationsVariant().first().toMap().value(QStringLiteral("note")).toString(), latest);
    }

    void marginSketchUndoAndEraseBetweenSamples()
    {
        open(bookId);
        click(QStringLiteral("marginToggle"));
        auto *sketch = visual(QStringLiteral("marginSketch"));
        QVERIFY(sketch);
        const auto text = QStringLiteral("手写之外的文字要保留。");
        visual(QStringLiteral("marginText"))->setProperty("text", text);
        const auto drag = [&](qreal x1, qreal y1, qreal x2, qreal y2) {
            const auto a = sketch->mapToScene({x1 * sketch->width(), y1 * sketch->height()}).toPoint();
            const auto b = sketch->mapToScene({x2 * sketch->width(), y2 * sketch->height()}).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, a);
            QTest::mouseMove(window, b);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, b);
            QCoreApplication::processEvents();
        };
        auto strokes = [&] { return library->marginNote(bookId).value(QStringLiteral("strokes")).toList(); };
        click(QStringLiteral("sketchPen"));
        click(QStringLiteral("sketchColor"));
        const auto channel = [&](const QString &name, int value) {
            click(name);
            key(Qt::Key_A, Qt::ControlModifier);
            type(QString::number(value));
        };
        channel(QStringLiteral("colorRed"), 18);
        channel(QStringLiteral("colorGreen"), 104);
        channel(QStringLiteral("colorBlue"), 193);
        QCOMPARE(visual(QStringLiteral("colorHexInput"))->property("text").toString(), QStringLiteral("#1268C1"));
        click(QStringLiteral("applyColor"));
        QCOMPARE(reader->penColor(), QStringLiteral("#1268c1"));
        drag(0.1, 0.5, 0.9, 0.5);
        const auto drawn = strokes();
        QCOMPARE(drawn.size(), 1);
        QCOMPARE(drawn.first().toMap().value(QStringLiteral("color")).toString(), QStringLiteral("#1268c1"));
        reader->setPenColor(QStringLiteral("#f18559"));
        QCOMPARE(strokes(), drawn);
        click(QStringLiteral("sketchEraser"));
        drag(0.5, 0.1, 0.5, 0.9);
        QVERIFY(strokes().isEmpty());
        click(QStringLiteral("undoSketch"));
        QCOMPARE(strokes(), drawn);
        click(QStringLiteral("clearSketch"));
        QCOMPARE(strokes(), drawn);
        click(QStringLiteral("confirmAnnotationDelete"));
        QVERIFY(strokes().isEmpty());
        QCOMPARE(library->marginNote(bookId).value(QStringLiteral("text")).toString(), text);
        click(QStringLiteral("undoSketch"));
        QCOMPARE(strokes(), drawn);
    }

    void cursorZoomRetainsPdfTextSelection()
    {
        BookRecord book;
        book.id = QStringLiteral("magnified-selection");
        book.fileName = QStringLiteral(MOREAD_SOURCE_DIR "/tests/data/reading_text.pdf");
        book.format = QStringLiteral("pdf");
        book.formatLabel = QStringLiteral("PDF");
        book.coverName = QStringLiteral("editor.png");
        book.title = QStringLiteral("Zoomed text");
        book.linkMode = true;
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        open(book.id);
        auto *stage = item(QStringLiteral("readingStage"));
        QPdfDocument document;
        QCOMPARE(document.load(book.fileName), QPdfDocument::Error::None);
        const auto bounds = document.getAllText(0).boundingRectangle();
        const auto sheet = document.pagePointSize(0);
        const auto area = stage->boundingRect().adjusted(26, 18, -26, -20);
        const auto scale = qMin(area.width() / sheet.width(), area.height() / sheet.height());
        const auto dy = (bounds.center().y() - sheet.height() / 2) * scale;
        const QPointF focus = area.center() + QPointF(0, dy);
        const auto at = stage->mapToScene(focus);
        QWheelEvent wheel(at, window->mapToGlobal(at), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        QCoreApplication::processEvents();
        QCOMPARE(reader->zoomPercent(), 125);
        QVERIFY(reader->canPan());
        QVERIFY(qAbs(reader->panY() + dy * 0.25) < 1);
        const auto start = at + QPointF((bounds.left() + 1 - sheet.width() / 2) * scale * 1.25, 0);
        const auto end = at + QPointF((bounds.right() - 1 - sheet.width() / 2) * scale * 1.25, 0);
        QTest::mousePress(window, Qt::LeftButton, Qt::ControlModifier, start.toPoint());
        QTest::mouseMove(window, end.toPoint());
        QTest::mouseRelease(window, Qt::LeftButton, Qt::ControlModifier, end.toPoint());
        QTRY_VERIFY(reader->hasSelection());
        QVERIFY(reader->selectedText().contains(QStringLiteral("Reading")));
        QVERIFY(!reader->selectedIsPageArea());
        QVERIFY(qAbs(reader->panY() + dy * 0.25) < 1);
    }

    void exportIncludesLatestBookmarksAndNotes()
    {
        open(bookId);
        const QString marker = QStringLiteral("另一窗口刚写的书签");
        const QString paragraph = QStringLiteral("在其他窗口写的摘录");
        const QString margin = QStringLiteral("刚保存的边注");
        LibraryModel other;
        QVERIFY(!other.addBookmark(bookId, 0, 0, 1, marker).isEmpty());
        const auto ann = other.addAnnotation(bookId, {{QStringLiteral("text"), paragraph}});
        QVERIFY(!ann.isEmpty());
        QVERIFY(other.saveMarginNote(bookId, {{QStringLiteral("text"), margin}}));
        QFile json(reader->exportAnnotations(QStringLiteral("json")));
        QVERIFY(json.open(QIODevice::ReadOnly));
        const auto doc = QJsonDocument::fromJson(json.readAll()).object();
        QCOMPARE(doc.value(QStringLiteral("bookmarks")).toArray().first().toObject().value(QStringLiteral("excerpt")).toString(), marker);
        QCOMPARE(doc.value(QStringLiteral("annotations")).toArray().first().toObject().value(QStringLiteral("id")).toString(), ann);
        QCOMPARE(doc.value(QStringLiteral("marginNote")).toObject().value(QStringLiteral("text")).toString(), margin);
        QTRY_VERIFY(visual(QStringLiteral("openOutputFolder")));
        QVERIFY(!reader->bookmarks().isEmpty());
        QVERIFY(other.removeAnnotation(bookId, ann));
        QFile md(reader->exportAnnotations(QStringLiteral("md")));
        QVERIFY(md.open(QIODevice::ReadOnly));
        const auto saved = QString::fromUtf8(md.readAll());
        QVERIFY(saved.contains(marker));
        QVERIFY(saved.contains(margin));
        QVERIFY(!saved.contains(paragraph));
    }

    void openFailureKeepsCurrentBookAndCanRetry()
    {
        BookRecord missing;
        missing.id = QStringLiteral("unavailable");
        missing.title = QStringLiteral("外接盘上的书");
        missing.fileName = dir.filePath(QStringLiteral("unavailable.txt"));
        missing.linkMode = true;
        missing.coverName = QStringLiteral("editor.png");
        missing.format = QStringLiteral("txt");
        QVERIFY(LibraryStore::saveRecords({missing}));
        key(Qt::Key_F5);
        QCOMPARE(library->findBookId(missing.title), missing.id);
        open(bookId);
        reader->jumpToPage(2);
        const auto page = reader->currentPage();
        const auto tryMissing = [&] {
            QVERIFY(QMetaObject::invokeMethod(window, "openBook", Q_ARG(QVariant, QVariant(missing.id))));
            QVERIFY(!reader->errorMessage().isEmpty());
        };
        tryMissing();
        QCOMPARE(reader->bookId(), bookId);
        QCOMPARE(window->property("currentBookId").toString(), bookId);
        QCOMPARE(reader->currentPage(), page);
        QVERIFY(reader->canGoBack());
        backToShelf();
        tryMissing();
        QVERIFY(!reader->hasBook());
        QFile text(missing.fileName);
        QVERIFY(text.open(QIODevice::WriteOnly));
        QVERIFY(text.write(QStringLiteral("外接盘已重新连接。").toUtf8()) > 0);
        text.close();
        click(QStringLiteral("retryOpen"));
        QCOMPARE(reader->bookId(), missing.id);
        QVERIFY(reader->errorMessage().isEmpty());
        QVERIFY(reader->totalPages() > 0);
    }

    void searchWhileTypingAndJumpToLateChapter()
    {
        BookRecord book;
        book.id = QStringLiteral("many-chapters");
        book.title = QStringLiteral("逐章搜索");
        book.fileName = QStringLiteral("many-chapters.md");
        book.coverName = QStringLiteral("editor.png");
        book.format = QStringLiteral("markdown");
        book.formatLabel = QStringLiteral("Markdown");
        QFile text(LibraryStore::booksDir() + QLatin1Char('/') + book.fileName);
        QVERIFY(text.open(QIODevice::WriteOnly));
        for (int i = 0; i < 110; ++i) {
            const auto body = i >= 107 ? QStringLiteral("新的关键词。") : QStringLiteral("旧的内容。");
            QVERIFY(text.write(QStringLiteral("# 篇目%1\n\n%2\n\n").arg(i).arg(body).toUtf8()) > 0);
        }
        text.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        open(book.id);
        key(Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(visual(QStringLiteral("bookSearchText")) && visual(QStringLiteral("bookSearchText"))->hasActiveFocus());
        reader->setSearchQuery(QStringLiteral("旧的内容"));
        QVERIFY(reader->searching());
        type(QStringLiteral("新的关键词"));
        key(Qt::Key_Return);
        QTRY_COMPARE(reader->currentSearchIndex(), 0);
        QTRY_VERIFY(!reader->searching());
        QCOMPARE(reader->searchPercent(), 100);
        QCOMPARE(reader->searchCount(), 3);
        QCOMPARE(reader->currentChapter(), 107);
        key(Qt::Key_F3);
        QCOMPARE(reader->currentChapter(), 108);
        key(Qt::Key_F3, Qt::ShiftModifier);
        QCOMPARE(reader->currentChapter(), 107);
        reader->setSearchQuery(QStringLiteral("不存在的字句"));
        QVERIFY(reader->searching());
        backToShelf();
        QVERIFY(!reader->searching());
        QCOMPARE(reader->searchCount(), 0);
    }

    void longFootnoteFitsWindowAndClosesOnPageTurn()
    {
        BookRecord book;
        book.id = QStringLiteral("scroll-note");
        book.title = QStringLiteral("注释集");
        book.fileName = QStringLiteral("note.html");
        book.coverName = QStringLiteral("editor.png");
        book.format = QStringLiteral("html");
        book.formatLabel = QStringLiteral("HTML");
        QFile text(QDir(LibraryStore::booksDir()).filePath(book.fileName));
        QVERIFY(text.open(QIODevice::WriteOnly));
        const auto body = QStringLiteral("<html><body><p><a href='#fn1'>查看长注释</a></p>")
                        + QStringLiteral("<p>翻页以后注释应自动关闭。</p>").repeated(60)
                        + QStringLiteral("<aside id='fn1'>") + QStringLiteral("保留完整注释。").repeated(240)
                        + QStringLiteral("注释末尾</aside></body></html>");
        QVERIFY(text.write(body.toUtf8()) > 0);
        text.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        open(book.id);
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
        QTRY_VERIFY(visual(QStringLiteral("footnoteScroll")));
        auto *scroll = visual(QStringLiteral("footnoteScroll"));
        QTRY_VERIFY(scroll->height() > 0);
        QVERIFY(scroll->height() < window->height());
        QVERIFY(scroll->property("contentHeight").toReal() > scroll->height());
        QVERIFY(reader->footnoteText().endsWith(QStringLiteral("注释末尾")));
        scroll->setProperty("contentY", scroll->property("contentHeight").toReal() - scroll->height());
        QTRY_VERIFY(scroll->property("atYEnd").toBool());
        key(Qt::Key_Right);
        QTRY_VERIFY(!reader->footnoteVisible());
        QVERIFY(!visual(QStringLiteral("footnoteScroll")));
    }

    void longBookFinishesOnlyOnLastPage()
    {
        BookRecord book;
        book.id = QStringLiteral("long-progress");
        book.title = QStringLiteral("长篇阅读进度");
        book.fileName = QStringLiteral("progress.md");
        book.format = QStringLiteral("markdown");
        book.formatLabel = QStringLiteral("Markdown");
        QFile text(QDir(LibraryStore::booksDir()).filePath(book.fileName));
        QVERIFY(text.open(QIODevice::WriteOnly));
        for (int i = 1; i <= 250; ++i)
            QVERIFY(text.write(QStringLiteral("# 第%1节\n\n每节占一页。\n\n").arg(i).toUtf8()) > 0);
        text.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
        const auto finished = library->finishedCount();
        const auto reading = library->readingCount();
        open(book.id);
        QCOMPARE(reader->totalPages(), 250);
        QCOMPARE(reader->progressPercent(), 0);
        QCOMPARE(library->heroBook().value(QStringLiteral("progressPercent")).toInt(), 0);
        QCOMPARE(library->readingCount(), reading + 1);
        QCOMPARE(reader->pagePercent(1), 1);
        reader->goToPage(248);
        QVERIFY(reader->progress() > 0.995);
        QCOMPARE(reader->progressPercent(), 99);
        QCOMPARE(reader->pagePercent(248), 99);
        QVERIFY(reader->timeLeftText() != QStringLiteral("已读完"));
        QCOMPARE(library->finishedCount(), finished);
        QCOMPARE(library->heroBook().value(QStringLiteral("progressPercent")).toInt(), 99);
        key(Qt::Key_Right);
        QCOMPARE(reader->progressPercent(), 100);
        QCOMPARE(reader->timeLeftText(), QStringLiteral("已读完"));
        backToShelf();
        QCOMPARE(library->finishedCount(), finished + 1);
        QCOMPARE(library->readingCount(), reading);
        QTRY_VERIFY(visual(QStringLiteral("bookCard_long-progress")));
        QCOMPARE(visual(QStringLiteral("bookCard_long-progress"))->property("progressPercent").toInt(), 100);
    }

    void returnToShelfPreservesScrolledRow()
    {
        QList<BookRecord> books;
        for (int i = 0; i < 36; ++i) {
            BookRecord book;
            book.id = QStringLiteral("scroll-%1").arg(i);
            book.title = QStringLiteral("小书架 第%1册").arg(i);
            book.fileName = QStringLiteral("editor.txt");
            book.coverName = QStringLiteral("editor.png");
            book.format = QStringLiteral("txt");
            book.formatLabel = QStringLiteral("TXT");
            books.append(book);
        }
        QVERIFY(LibraryStore::saveRecords(books));
        library->refresh();
        auto *grid = visual(QStringLiteral("shelfGrid"));
        QVERIFY(grid);
        QTRY_VERIFY(grid->property("contentHeight").toReal() > 2000);
        QCoreApplication::processEvents();
        const auto offset = [grid] {
            return grid->property("contentY").toReal() - grid->property("originY").toReal();
        };
        grid->setProperty("contentY", grid->property("originY").toReal() + 802);
        open(books.at(14).id);
        backToShelf();
        QTRY_VERIFY(grid->property("savedOffset").toReal() < 0);
        QCOMPARE(offset(), 802.0);
        key(Qt::Key_F, Qt::ControlModifier);
        type(QStringLiteral("小书架 第1"));
        key(Qt::Key_Return);
        QTRY_COMPARE(library->count(), 11);
        QTRY_COMPARE(offset(), 0.0);
        key(Qt::Key_Escape);
    }

    void escapeAndWindowCloseKeepInput()
    {
        const auto id = makeNote();
        const auto text = QStringLiteral("退出时保留新内容");
        edit(id, text);
        key(Qt::Key_Escape);
        QTRY_VERIFY(visual(QStringLiteral("discardAnnotationEdit")));
        click(QStringLiteral("cancelAnnotationEdit"));
        QVERIFY(!visual(QStringLiteral("discardAnnotationEdit")));
        QVERIFY(!window->close());
        QVERIFY(window->isVisible());
        QTRY_VERIFY(visual(QStringLiteral("discardAnnotationEdit")));
        QCOMPARE(visual(QStringLiteral("annotationEditor"))->property("text").toString(), text);
        click(QStringLiteral("saveAnnotation"));
        QTRY_VERIFY(!window->isVisible());
        QList<AnnotationRecord> records;
        QVERIFY(LibraryStore::loadAnnotations(bookId, records));
        QVERIFY(!records.isEmpty());
        QCOMPARE(records.first().id, id);
        QCOMPARE(records.first().note, text);
    }
};

QTEST_MAIN(EditingTests)
#include "test_editing.moc"
