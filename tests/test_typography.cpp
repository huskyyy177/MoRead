#include "ReaderWindowFixture.h"
#include "core/FixedPage.h"
#include "core/PublicationFlow.h"
#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#ifndef Q_MOC_RUN
#include "formats/PublicationStyles.h"
#endif
#include "core/BookLoader.h"
#include "core/TextUtils.h"
#include "core/InlineTypesetter.h"
#include "core/MarkdownConverter.h"
#include "core/TextProjection.h"
#include "core/VerticalLayout.h"
#include <QBuffer>
#include <QPainter>
#include <QPdfDocument>
#include <QTextDocument>
#include <QTextImageFormat>

class TypographyTests : public ReaderWindowFixture
{
    Q_OBJECT
    QString pageText() { return reader->property("accessiblePageText").toString(); }
    void add(const QString &name, const QString &content)
    {
        BookRecord book;
        book.id = name;
        book.format = QFileInfo(name).suffix();
        book.title = name;
        book.fileName = dir.filePath(name);
        book.coverName = QStringLiteral("type.png");
        book.formatLabel = book.format.toUpper();
        book.linkMode = true;
        QFile file(book.fileName);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(content.toUtf8()) > 0);
        file.close();
        QVERIFY(LibraryStore::saveRecords({book}));
        library->refresh();
    }
private slots:
    void initTestCase()
    {
        startWindow(false);
        QImage cover(48, 64, QImage::Format_RGB32);
        cover.fill(Qt::gray);
        QVERIFY(cover.save(LibraryStore::coversDir() + QLatin1Char('/') + QStringLiteral("type.png")));
    }
    void cleanup() { checkWindow(); }
    void cleanupTestCase() { stopWindow(); }

    void sourceCaretAndObjectBoundaries()
    {
        TextProjection p;
        const QString raw = QStringLiteral("甲A，乙\u202f图\ufffc末");
        p.build(raw, {1, 2}, {{6, QStringLiteral("sqrt(x)")}});
        QCOMPARE(p.selected(0, 10), QStringLiteral("甲A，乙\u202f图sqrt(x)末"));
        QCOMPARE(p.toView(1), 2);
        QCOMPARE(p.toSource(2), 1);
        QCOMPARE(p.toView(9), 8);
        QCOMPARE(p.toView(9, true), 9);
        QCOMPARE(p.selected(8, 9), QStringLiteral("sqrt(x)"));
    }

    void balancedPublicationTitle()
    {
        const auto input = convertXhtml(QStringLiteral(
            "<html><head><style>body{text-wrap:balance}p{text-align:center}div{text-wrap-style:pretty}</style></head>"
            "<body><p>Winter birds along the coast</p><div>Notes from a research station</div></body></html>"),{});
        QVERIFY(input.ok);
        QTextDocument doc;
        doc.setDocumentMargin(0);
        doc.setHtml(input.html);
        flow::importRules(&doc);
        const auto lead = doc.begin();
        QVERIFY2(flow::rule(lead.blockFormat()) & flow::Balance,qPrintable(input.html));
        QVERIFY(flow::rule(lead.next().blockFormat()) & flow::Pretty);
        const auto original = doc.toPlainText();
        const auto width = QFontMetricsF(doc.defaultFont()).horizontalAdvance(QStringLiteral("Winter birds along the ")) + 1;
        doc.setPageSize(QSizeF(width,500));
        doc.documentLayout()->blockBoundingRect(lead);
        QCOMPARE(lead.layout()->lineCount(),2);
        const auto tail = lead.layout()->lineAt(1).textLength();
        flow::balanceLines(&doc);
        QCOMPARE(doc.toPlainText(),original);
        QCOMPARE(lead.layout()->lineCount(),2);
        QVERIFY(lead.layout()->lineAt(1).textLength() > tail);
        QCOMPARE(lead.blockFormat().leftMargin(),lead.blockFormat().rightMargin());
    }

    void publicationBreaksAndIsolates()
    {
        HtmlConvertOptions opts;
        opts.imageResolver = [](const QString &) { return QStringLiteral("mread:/figure"); };
        const auto book = convertXhtml(QStringLiteral(
            "<html><head><style>body{widows:3;orphans:2}p{margin:0}p.keep{break-inside:avoid;break-after:avoid-page}"
            "img{float:inline-start;width:54px}p.new{break-before:page;text-align:end}</style></head>"
            "<body dir='rtl'><p dir='ltr'>Lead<br/>2<br/>3<br/>4<br/>5</p>"
            "<p class='keep'>Caption<br/>2<br/>3<br/>4</p>"
            "<p class='new' dir='auto'>سلام <bdi>test-123</bdi> <bdo dir='ltr'>XYZ</bdo>"
            "<img src='figure.png' alt='Figure'/></p></body></html>"),opts);
        QVERIFY2(book.ok && book.html.contains(QStringLiteral("float:right")), qPrintable(book.html));
        QVERIFY(book.html.contains(QStringLiteral("width=\"54\"")));
        QVERIFY(book.html.contains(QChar(0x2068)) && book.html.contains(QChar(0x202d)));
        const auto searchable = stripHtml(book.html);
        QVERIFY(searchable.contains(QStringLiteral("test-123")) && !searchable.contains(QChar(0x2069)));
        QTextDocument doc;
        doc.setDocumentMargin(0);
        doc.setHtml(book.html);
        flow::importRules(&doc);
        auto lead = doc.begin(), keep = lead.next(), last = keep.next();
        const auto policy = flow::rule(keep.blockFormat());
        QVERIFY2((policy & flow::KeepTogether) && (policy & flow::KeepNext), qPrintable(book.html));
        QCOMPARE(flow::widows(policy),3);
        QCOMPARE(flow::orphans(policy),2);
        QVERIFY(flow::rule(lead.blockFormat()) & flow::ExplicitLtr);
        QVERIFY(flow::rule(last.blockFormat()) & flow::AlignLeft);
        QVERIFY(last.blockFormat().pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore));
        const qreal line = doc.documentLayout()->blockBoundingRect(lead).height() / 5.;
        doc.setPageSize(QSizeF(320,line * 7.5));
        flow::refinePages(&doc,doc.pageSize().height());
        QVERIFY(keep.blockFormat().pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore));
        QVERIFY(!lead.blockFormat().pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore));
    }

    void accessibleMixedDirectionText()
    {
        const auto name = QStringLiteral("bilingual.html");
        add(name, QStringLiteral("<html><body dir='rtl'><p>مقال <bdi>ABC-29</bdi> مرحبا</p>"
            "<p dir='ltr'>מסמך <span style='direction:rtl;unicode-bidi:isolate'>חתול</span> END</p></body></html>"));
        open(name);
        const auto plain = pageText();
        QVERIFY2(plain.contains(QStringLiteral("ABC-29")) && plain.contains(QStringLiteral("חתול")), qPrintable(plain));
        for (auto c: plain) QVERIFY(!flow::directionControl(c));
        TextProjection projection;
        projection.build(QStringLiteral("a\u2066\u202db\u202c\u2069Z"), {}, {{1,{}},{2,{}},{4,{}},{5,{}}});
        QCOMPARE(projection.text(), QStringLiteral("abZ"));
        QCOMPARE(projection.selected(3,6),QStringLiteral("b"));
        QCOMPARE(projection.toView(1),3);
        QCOMPARE(projection.toView(2,true),4);
    }

    void scopedPublisherStyles()
    {
        const QString html = QStringLiteral(
            "<html lang='zh-CN'><head><style>:root{--accent:rgb(17, 68, 119)}"
            "section > p:first-child + p[data-kind~='example']:lang(zh){margin:7px 9px 11px;"
            "color:var(--accent)!important;background:rgb(248, 230, 190)}"
            "@media print {p{display:none}} @media only screen {p:nth-child(2n+1):not(.lead){display:none}}"
            "p:nth-of-type(4){font-weight:700}</style></head>"
            "<body><section><p class='lead'>Keep</p><p data-kind='good example' style='color:red'>Styled</p>"
            "<p>Hidden</p><p>Bold</p></section></body></html>");
        const auto book = convertXhtml(html, {});
        QVERIFY2(book.ok && book.html.contains(QStringLiteral("Keep")) && !book.html.contains(QStringLiteral("Hidden")), qPrintable(book.html));
        QVERIFY2(book.html.contains(QStringLiteral("color:#114477")), qPrintable(book.html));
        QVERIFY(book.html.contains(QStringLiteral("background-color:#f8e6be")));
        QVERIFY(book.html.contains(QStringLiteral("margin-bottom:11px")));
        QVERIFY(book.html.contains(QStringLiteral("margin-left:9px")));
        QVERIFY(book.html.contains(QStringLiteral("<b>Bold</b>")));
        const auto custom = CssLite::safeStyleSheet(QStringLiteral("p {margin:1em 4px; background:url(https://example.invalid/a);color:rgb(1,2,3)}"));
        QVERIFY(!custom.contains(QStringLiteral("url(")));
        QVERIFY(custom.contains(QStringLiteral("color:#010203")));
    }

    void nativeMathAndCode()
    {
        const auto src = QStringLiteral("中文A，公式 $x^2+1$ 与价格 \\$30。\n\n$$\n\\frac{a}{\\sqrt{b}}\n$$\n\n"
                                       "~~~cpp\nint x = 35; // $code$\n~~~\n");
        auto parsed = convertMarkdown(src, {});
        QVERIFY(!parsed.chapters.isEmpty());
        const auto html = parsed.chapters.first().html;
        QVERIFY2(html.contains(QStringLiteral("mread-inline:/tex/")), qPrintable(html));
        QVERIFY(html.contains(QStringLiteral("mread-inline:/display/")));
        QVERIFY(html.contains(QStringLiteral("color:#8642ac")));
        add(QStringLiteral("formula.md"), src);
        open(QStringLiteral("formula.md"));
        const auto text = pageText();
        QVERIFY2(text.contains(QStringLiteral("x^2+1")), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("\\frac{a}{\\sqrt{b}}")));
        QVERIFY(text.contains(QStringLiteral("$code$")));
        reader->setSearchQuery(QStringLiteral("sqrt"));
        QCOMPARE(reader->searchCount(), 1);
        reader->goToSearchResult(0);
        const auto anchor = reader->currentLocatorVariant();
        QCOMPARE(anchor.value(QStringLiteral("textOffset")).toInt(), text.indexOf(QStringLiteral("\\frac")));
        reader->setFontSize(24);
        QCOMPARE(reader->currentLocatorVariant().value(QStringLiteral("textOffset")), anchor.value(QStringLiteral("textOffset")));
        reader->setTheme(QStringLiteral("night"));
        QImage image(QSize(900, 600), QImage::Format_RGB32);
        image.fill(Qt::black);
        QPainter p(&image);
        reader->paintSpread(&p, QRectF(0, 0, 900, 600), 0);
    }

    void rubyVerticalSelectionAndMathML()
    {
        const auto src = QStringLiteral("<html><head><style>body{writing-mode:vertical-rl} .tag{color:#246234}</style></head>"
            "<body><p class='tag'>小舟<ruby>山<rt>やま</rt></ruby>路见春风。风来一阵。</p>"
            "<p><math><mfrac><mi>x</mi><mn>2</mn></mfrac></math>算式</p></body></html>");
        const auto converted = convertXhtml(src, {});
        QVERIFY(converted.vertical);
        QVERIFY(converted.html.contains(QStringLiteral("color:#246234")));
        add(QStringLiteral("vertical.html"), src);
        open(QStringLiteral("vertical.html"));
        QVERIFY2(pageText().contains(QStringLiteral("小舟山路")), qPrintable(pageText()));
        QVERIFY(pageText().contains(QStringLiteral("(x)/(2)")));
        QVERIFY(!pageText().contains(QStringLiteral("やま")));
        reader->setViewSize(620, 560, 1);
        reader->setWritingMode(QStringLiteral("vertical"));
        QVERIFY(reader->beginSelection(552, 58));
        reader->updateSelection(552, 198);
        reader->finishSelection();
        QVERIFY2(reader->selectedText().contains(QStringLiteral("舟山路")), qPrintable(reader->selectedText()));
        const auto id = reader->addAnnotationFromSelection(QStringLiteral("highlight"), QStringLiteral("blue"), {});
        QVERIFY(!id.isEmpty());
        reader->setCustomCss(QStringLiteral("p {text-indent:0;}"));
        reader->setWritingMode(QStringLiteral("horizontal"));
        reader->goToAnnotation(id);
        const auto a = reader->annotationsVariant().first().toMap();
        QVERIFY(a.value(QStringLiteral("locator")).toMap().value(QStringLiteral("sourceLength")).toInt() > 0);
    }

    void leftOriginIllustrations()
    {
        const auto src = convertXhtml(QStringLiteral("<html><head><style>body{writing-mode:vertical-lr}</style></head>"
                                                    "<body><p>日12月</p></body></html>"), {});
        QVERIFY(src.vertical && src.verticalLtr);
        QTextDocument doc;
        QImage art(72, 90, QImage::Format_RGB32);
        art.fill(Qt::red);
        doc.addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("mread:/red")), art);
        QTextCursor cursor(&doc);
        cursor.insertText(QStringLiteral("日12月"));
        QTextImageFormat img;
        img.setName(QStringLiteral("mread:/red"));
        img.setWidth(art.width());
        img.setHeight(art.height());
        cursor.insertImage(img);
        cursor.insertText(QStringLiteral("木"));
        QTextBlockFormat next;
        next.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
        cursor.insertBlock(next);
        cursor.insertText(QStringLiteral("末"));
        QFont base;
        base.setPixelSize(20);
        VerticalLayout layout;
        QVector<int> pages, blocks;
        layout.layout(&doc, nullptr, QSize(300, 240), base, 1.5, pages, blocks, src.verticalLtr);
        QCOMPARE(pages, QVector<int>({0, 7}));
        QCOMPARE(blocks, QVector<int>({0, 1}));
        QCOMPARE(layout.hitTest({15, 2}, 0), 0);
        QCOMPARE(layout.hitTest({7, 33}, 0), 1);
        QCOMPARE(layout.hitTest({15, 33}, 0), 2);
        QCOMPARE(layout.hitTest({23, 33}, 0), 3);
        QCOMPARE(layout.hitTest({96, 87}, 0), 4);
        QCOMPARE(layout.hitTest({135, 2}, 0), 5);
        QCOMPARE(layout.hitTest({15, 2}, 1), 7);
        QImage view(300, 240, QImage::Format_RGB32);
        view.fill(Qt::white);
        QPainter painter(&view);
        layout.draw(&painter, {}, 0);
        painter.end();
        QCOMPARE(view.pixelColor(75, 120), QColor(Qt::red));
        QCOMPARE(view.pixelColor(225, 120), QColor(Qt::white));
    }

    void streamingBoundaries()
    {
        const auto src = QStringLiteral("甲乙😀Echo，世界。").repeated(37);
        const auto path = dir.filePath(QStringLiteral("slices.txt"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QVERIFY(f.write(src.toUtf8()) > 0);
        f.close();
        const auto book = openTextStream(path, 129);
        QVERIFY(book.chapters.size() > 2);
        QString restored;
        for (int i = 0; i < book.chapters.size(); ++i) {
            QVERIFY(book.chapters.at(i).html.isEmpty());
            restored += htmlToPlainText(chapterHtml(book, i)).trimmed();
        }
        QCOMPARE(restored, src);
    }

    void onDemandNavigationAndReflow()
    {
        QString chapters;
        for (int i = 1; i <= 18; ++i)
            chapters += QStringLiteral("第%1章 片段\n\n独立章节%1 的一段文字。%2\n\n").arg(i)
                            .arg(i == 16 ? QStringLiteral("晚霞") : QStringLiteral("书页"));
        add(QStringLiteral("deferred.txt"), chapters);
        open(QStringLiteral("deferred.txt"));
        QVERIFY(reader->residentChapters() <= 6);
        reader->goToChapter(15);
        QCOMPARE(reader->currentChapter(), 15);
        QVERIFY(pageText().contains(QStringLiteral("晚霞")));
        const auto at = reader->currentLocatorVariant();
        reader->setLineHeight(1.95);
        QTRY_VERIFY_WITH_TIMEOUT(!reader->paginating(), 2500);
        QCOMPARE(reader->currentChapter(), 15);
        reader->setSearchQuery(QStringLiteral("独立章节3 的一段"));
        QTRY_VERIFY_WITH_TIMEOUT(reader->searchCount() == 1, 2000);
        reader->goToSearchResult(0);
        QCOMPARE(reader->currentChapter(), 2);
        QVERIFY(reader->goToLocator(at));
        QCOMPARE(reader->currentChapter(), 15);
        QVERIFY(reader->residentChapters() <= 7);
        QCOMPARE(reader->totalPages(), 18);
    }

    void illustratedFixedPage()
    {
        const auto src = QStringLiteral(
            "<html><head><meta name='viewport' content='width=480,height=300'/>"
            "<style>#annotation{position:absolute;left:200px;top:80px;width:210px;color:#003377}</style>"
            "</head><body><svg width='120' height='60' viewBox='0 0 120 60'>"
            "<rect x='10' y='10' width='100' height='40' fill='#ee2200'/></svg>"
            "<p>Example <span id='annotation'>Inset</span><math><mfrac><mi>a</mi><mi>b</mi></mfrac></math> "
            "<ruby>文<rt>wen</rt></ruby></p></body></html>");
        const auto sheet = layoutFixedPage(src, {});
        int labels = 0, objects = 0;
        for (const auto &node : sheet.items) {
            labels += node.html.count(QStringLiteral("Inset"));
            objects += node.html.count(QStringLiteral("mread-inline:/"));
        }
        QCOMPARE(labels, 1);
        QCOMPARE(objects, 2);
        BookData book;
        book.fixedPages.append(sheet);
        QBuffer buffer;
        buffer.setData(printFixedPages(book));
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QPdfDocument doc;
        doc.load(&buffer);
        const auto image = doc.render(0, QSize(480, 300));
        QVERIFY(!image.isNull());
        const auto color = image.pixelColor(35, 25);
        QVERIFY(color.red() > 200 && color.blue() < 30);
        QCOMPARE(doc.getAllText(0).text().count(QStringLiteral("Inset")), 1);
    }

    void stylesheetBackgroundAndNestedCaption()
    {
        BookData book;
        ResourcePool pool(book);
        QImage stamp(68, 68, QImage::Format_RGB32);
        stamp.fill(QColor(QStringLiteral("#116BCC")));
        QByteArray ink;
        QBuffer out(&ink);
        out.open(QIODevice::WriteOnly);
        stamp.save(&out, "PNG");
        struct Archive {
            QHash<QString, QByteArray> files;
            qint64 entrySize(QString path) const { return files.value(path).size(); }
            QByteArray read(QString path) const { return files.value(path); }
        } zip;
        zip.files.insert(QStringLiteral("styles/main.css"), "@import 'sub/cover.css';");
        zip.files.insert(QStringLiteral("styles/sub/cover.css"),
            "#cover{position:absolute;left:20px;top:15px;width:95px;height:95px;background-image:url('../../art/Blue.png');}"
            "#caption{position:absolute;left:210px;top:130px;width:210px;}");
        PublicationStyles sheets(zip, book);
        HtmlConvertOptions options;
        options.baseDir = QStringLiteral("pages/");
        options.styleResolver = [&](const auto &url) { return sheets.file(url); };
        options.imageResolver = [&](const QString &name) {
            return name == u"art/Blue.png" ? pool.addImage(ink) : QString();
        };
        const auto sheet = layoutFixedPage(QStringLiteral("<html><head><meta name='viewport' content='width=540,height=350'/>"
            "<link rel='stylesheet' href='../styles/main.css'/></head><body><div id='cover'/>"
            "<p>Chapter one</p><p>Scale <math><mfrac><mi>x</mi><mi>y</mi></mfrac></math>"
            "<span id='caption'>Inset photograph</span><ruby>花<rt>hua</rt></ruby></p></body></html>"), options);
        book.fixedPages.append(sheet);
        QBuffer buf;
        buf.setData(printFixedPages(book));
        QVERIFY(buf.open(QIODevice::ReadOnly));
        QPdfDocument doc;
        doc.load(&buf);
        const auto page = doc.render(0, QSize(540,350));
        QVERIFY(page.pixelColor(63,60).blue() > 150 && page.pixelColor(63,60).red() < 50);
        const auto text = doc.getAllText(0).text();
        int from = text.indexOf(QStringLiteral("Inset photograph"));
        QVERIFY2(from >= 0, qPrintable(text));
        const auto label = doc.getSelectionAtIndex(0, from, 5).boundingRectangle();
        QVERIFY(label.left() >= 208 && label.top() >= 128 && label.top() < 152);
    }

    void positionedPageWithSearchableText()
    {
        const auto source = QStringLiteral("<html><head><meta name='viewport' content='width=700,height=430'/>"
            "<style>#box{position:absolute;left:40%;top:120px;width:50%;font-size:22px;color:#114477}</style></head>"
            "<body><p id='box'>A fixed page</p></body></html>");
        auto sheet = layoutFixedPage(source, {});
        QCOMPARE(sheet.viewport, QSizeF(700, 430));
        QCOMPARE(sheet.items.last().rect.topLeft(), QPointF(280, 120));
        BookData book;
        book.fixedPages.append(sheet);
        QBuffer buffer;
        buffer.setData(printFixedPages(book));
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QPdfDocument doc;
        doc.load(&buffer);
        QCOMPARE(doc.pageCount(), 1);
        QCOMPARE(doc.pagePointSize(0), sheet.viewport);
        auto layer = doc.getAllText(0);
        QVERIFY2(layer.text().simplified().contains(QStringLiteral("fixed")), qPrintable(layer.text()));
        QVERIFY(layer.boundingRectangle().left() >= 278);
    }
};
QTEST_MAIN(TypographyTests)
#include "test_typography.moc"
