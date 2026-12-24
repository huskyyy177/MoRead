// Build-time helper that generates sample covers, a sample PDF, and CBZ pages.
#include "core/CoverFactory.h"
#include "core/TextUtils.h"

#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPdfWriter>
#include <QRadialGradient>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextOption>
#include <cmath>

using namespace mread;

namespace {

bool saveCover(const QString &out, const QString &title, const QString &author, const QString &fmt, const QString &seed)
{
    const QImage img = CoverFactory::generateCover(title, author, fmt, seed);
    return img.save(out, "JPEG", 92);
}

void drawTextPage(QPainter *p, qreal W, qreal H, const QString &chapterNo, const QString &chapterTitle,
                  const QStringList &paragraphs, int pageNo)
{
    const QColor bg("#F7F1E4");
    const QColor ink("#2B2620");
    const QColor accent("#8A5A2C");
    const QColor muted("#8E8170");
    p->fillRect(QRectF(0, 0, W, H), bg);

    const qreal mx = W * 0.115;
    const qreal contentW = W - 2 * mx;

    QFont small;
    small.setFamilies({QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI")});
    small.setPointSizeF(10);

    QFont headFont;
    headFont.setFamilies({QStringLiteral("Microsoft YaHei UI")});
    headFont.setPointSizeF(11);
    headFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);

    p->setFont(headFont);
    p->setPen(muted);
    p->drawText(QRectF(mx, H * 0.060, contentW, H * 0.03), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("阅读的艺术  /  THE ART OF READING"));

    QFont chapterFont;
    chapterFont.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Microsoft YaHei")});
    chapterFont.setPointSize(26);
    chapterFont.setWeight(QFont::DemiBold);

    QFont numFont;
    numFont.setFamilies({QStringLiteral("Georgia")});
    numFont.setPointSize(13);
    numFont.setWeight(QFont::DemiBold);
    numFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);

    p->setFont(numFont);
    p->setPen(accent);
    p->drawText(QRectF(mx, H * 0.135, contentW, H * 0.03), Qt::AlignLeft | Qt::AlignVCenter, chapterNo);

    p->setFont(chapterFont);
    p->setPen(ink);
    p->drawText(QRectF(mx, H * 0.165, contentW, H * 0.065), Qt::AlignLeft | Qt::AlignVCenter, chapterTitle);

    p->setPen(QPen(accent, 2.2));
    p->drawLine(QPointF(mx, H * 0.247), QPointF(mx + W * 0.075, H * 0.247));

    QFont body;
    body.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Microsoft YaHei")});
    body.setPointSizeF(12.5);

    QString html;
    for (const QString &para : paragraphs) {
        html += QStringLiteral("<p style=\"text-indent:33px; margin-bottom:18px;\">") + para.toHtmlEscaped()
                + QStringLiteral("</p>");
    }
    QTextDocument doc;
    doc.setDocumentMargin(0);
    doc.setDefaultFont(body);
    doc.setHtml(html);
    const qreal bodyW = contentW * 0.93;
    doc.setPageSize(QSizeF(bodyW, 100000));
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        QTextCursor c(b);
        QTextBlockFormat bf = b.blockFormat();
        bf.setLineHeight(176, QTextBlockFormat::ProportionalHeight);
        bf.setBottomMargin(20);
        bf.setTextIndent(33);
        bf.setForeground(ink);
        c.setBlockFormat(bf);
    }
    p->save();
    p->translate(mx, H * 0.295);
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.clip = QRectF(0, 0, bodyW, H * 0.56);
    ctx.palette.setColor(QPalette::Text, ink);
    doc.documentLayout()->draw(p, ctx);
    p->restore();

    // Footer.
    p->setFont(small);
    p->setPen(muted);
    p->drawText(QRectF(mx, H * 0.925, contentW, H * 0.03), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("墨阅 · 电子书阅读器示例文档"));
    p->drawText(QRectF(mx, H * 0.925, contentW, H * 0.03), Qt::AlignRight | Qt::AlignVCenter, QString::number(pageNo).rightJustified(2, QLatin1Char('0')));
}

bool makeSamplePdf(const QString &out)
{
    QPdfWriter writer(out);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(144);
    writer.setTitle(QStringLiteral("阅读的艺术"));
    writer.setCreator(QStringLiteral("墨阅 MoRead"));

    QPainter p(&writer);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    // We compute in a 1240 x 1754 coordinate space (A4 at 150 dpi).
    const qreal W = writer.width();
    const qreal H = writer.height();
    const qreal sx = W / 1240.0;
    const qreal sy = H / 1754.0;

    // Page 1: cover.
    {
        p.save();
        p.scale(sx, sy);
        const qreal CW = 1240.0, CH = 1754.0;
        QLinearGradient bg(0, 0, 400, CH);
        bg.setColorAt(0, QColor("#24463A"));
        bg.setColorAt(1, QColor("#122A24"));
        p.fillRect(QRectF(0, 0, CW, CH), bg);

        QRadialGradient glow(QPointF(CW * 0.78, CH * 0.2), 760);
        glow.setColorAt(0, QColor(215, 179, 119, 60));
        glow.setColorAt(1, QColor(215, 179, 119, 0));
        p.fillRect(QRectF(0, 0, CW, CH), glow);

        p.setBrush(Qt::NoBrush);
        for (int i = 0; i < 5; ++i) {
            p.setPen(QPen(QColor(215, 179, 119, 30 + i * 12), 2.2));
            const qreal r = 320 + i * 86;
            p.drawEllipse(QPointF(CW + 40, CH * 0.16), r, r);
        }

        // Fine frame.
        p.setPen(QPen(QColor(244, 236, 216, 92), 2.0));
        p.drawRoundedRect(QRectF(62, 62, CW - 124, CH - 124), 14, 14);
        p.setPen(QPen(QColor(244, 236, 216, 40), 1.4));
        p.drawRoundedRect(QRectF(82, 82, CW - 164, CH - 164), 10, 10);

        QFont small;
        small.setFamilies({QStringLiteral("Georgia"), QStringLiteral("Microsoft YaHei UI")});
        small.setPixelSize(24);
        small.setLetterSpacing(QFont::AbsoluteSpacing, 7);
        p.setFont(small);
        p.setPen(QColor(244, 236, 216, 200));
        p.drawText(QRectF(128, 150, 800, 50), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("MO·READ  /  READING SERIES  01"));

        QFont title;
        title.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Microsoft YaHei")});
        title.setPixelSize(176);
        title.setWeight(QFont::Bold);
        p.setFont(title);
        p.setPen(QColor("#F7F0DF"));
        p.drawText(QRectF(126, 500, 1000, 240), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("阅读的艺术"));

        QFont sub;
        sub.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun")});
        sub.setPixelSize(46);
        p.setFont(sub);
        p.setPen(QColor(244, 236, 216, 214));
        p.drawText(QRectF(132, 760, 1000, 80), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("在字里行间，安放一颗心"));

        p.setPen(QPen(QColor("#D7B377"), 4));
        p.drawLine(QPointF(134, 896), QPointF(300, 896));

        QFont meta;
        meta.setFamilies({QStringLiteral("Microsoft YaHei UI")});
        meta.setPixelSize(30);
        p.setFont(meta);
        p.setPen(QColor(244, 236, 216, 200));
        p.drawText(QRectF(132, 1200, 900, 60), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("墨阅编辑部  编"));
        p.drawText(QRectF(132, 1470, 900, 60), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("2026 · 冬  /  给每一位愿意慢下来的人"));
        p.restore();
        writer.newPage();
    }

    // Page 2.
    {
        p.save();
        p.scale(sx, sy);
        const QStringList paras = {
            QStringLiteral("我们常常以为，阅读是一件关于“更多”的事：更多的书、更快的速度、更密的知识。于是书架越来越满，心却越来越急。翻页的声音还在，目光却早已滑向了下一本书的封面。"),
            QStringLiteral("可真正滋养人的阅读，往往发生在慢下来的那一刻。你在一句话前停住，听见窗外有风经过，纸上的字忽然有了温度。那不是速度带来的，而是停留带来的。"),
            QStringLiteral("这本书想和你分享的，并不是某种高深的读书方法，而是一种朴素的姿态：把一本书读旧，把一段话读透，把一个下午交给一位素未谋面的写作者。"),
            QStringLiteral("慢，不是拖延，而是让理解跟上眼睛。就像喝茶，急急咽下只解渴，细细含住才知回甘。"),
        };
        drawTextPage(&p, 1240, 1754, QStringLiteral("CHAPTER 01"), QStringLiteral("慢下来的目光"), paras, 1);
        p.restore();
        writer.newPage();
    }

    // Page 3.
    {
        p.save();
        p.scale(sx, sy);
        const QStringList paras = {
            QStringLiteral("好的文字有自己的呼吸。句子的长短、段落的疏密、标点的停顿，都是作者留给读者的节奏。当我们放慢目光，就能听见这种节奏。"),
            QStringLiteral("挑选一本书，不妨从“需要”之外开始。允许自己被一个陌生的书名吸引，被一段无用的描写打动。那些看似无用的阅读，常常在多年以后的某个傍晚，突然照亮我们。"),
            QStringLiteral("一个人的书架，就是他精神世界的剖面图。不必急着把它填满，也不必因为别人的书单而焦虑。你真正读过的每一本书，都会成为你的一部分。"),
            QStringLiteral("阅读时，可以握一支笔，或打开一条笔记。不是为了把书变成资料，而是把那一刻的疑问与欢喜留下来。等日后重逢，你会看见过去的自己。"),
        };
        drawTextPage(&p, 1240, 1754, QStringLiteral("CHAPTER 02"), QStringLiteral("把一本书读旧"), paras, 2);
        p.restore();
        writer.newPage();
    }

    // Page 4.
    {
        p.save();
        p.scale(sx, sy);
        const QStringList paras = {
            QStringLiteral("电子阅读让书变轻了，也让图书馆装进了口袋。版式、字体、纸色与行距，这些看似微小的选择，都在悄悄影响我们与文字相处的方式。"),
            QStringLiteral("在夜里，换上一页温柔的深色纸；在午后，把字号调大一点；遇到喜欢的段落，留下一枚书签。阅读器应当像一间安静的房间，你走进去，它就为你亮起合适的灯。"),
            QStringLiteral("技术最好的样子，是退到文字身后。愿墨阅陪你读完下一本书，也愿每一次翻页，都让你离自己更近一点。"),
        };
        drawTextPage(&p, 1240, 1754, QStringLiteral("CHAPTER 03"), QStringLiteral("让阅读来到身边"), paras, 3);

        // A small ornament block at the bottom.
        p.setPen(QPen(QColor("#D7B377"), 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(1010, 1460), 120, 120);
        p.drawEllipse(QPointF(1010, 1460), 82, 82);
        p.drawEllipse(QPointF(1010, 1460), 44, 44);
        p.setFont(QFont(QStringLiteral("Georgia"), 34));
        p.setPen(QColor("#D7B377"));
        p.drawText(QRectF(950, 1438, 120, 44), Qt::AlignCenter, QStringLiteral("fin"));
        p.restore();
    }
    p.end();
    return true;
}

void drawCbzPage(const QString &out, int n)
{
    const int W = 1100, H = 1500;
    QImage img(W, H, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    struct Scene {
        QColor sky1, sky2, sun, hill1, hill2, ink;
        const char *title;
        const char *sub;
    };
    static const Scene scenes[4] = {
        {QColor("#F3D7B0"), QColor("#E9A86C"), QColor("#FFF4D9"), QColor("#9A5537"), QColor("#5E2F24"), QColor("#F9F0E2"), "纸上花园", "第一页 · 清晨"},
        {QColor("#BFD6C8"), QColor("#7FA795"), QColor("#FDF3D2"), QColor("#3F6B5A"), QColor("#25453A"), QColor("#F8F3E6"), "风经过窗台", "第二页 · 午后"},
        {QColor("#D9C7E3"), QColor("#9C86B8"), QColor("#FFF1CF"), QColor("#5B4C7A"), QColor("#352C4D"), QColor("#FBF4EC"), "月亮打翻了牛奶", "第三页 · 傍晚"},
        {QColor("#232B45"), QColor("#101626"), QColor("#F3D9A4"), QColor("#1E2A47"), QColor("#0B1120"), QColor("#F4EBDA"), "晚安，花园", "第四页 · 夜里"},
    };
    const Scene &s = scenes[qBound(0, n, 3)];
    QLinearGradient sky(0, 0, 0, H);
    sky.setColorAt(0, s.sky1);
    sky.setColorAt(1, s.sky2);
    p.fillRect(0, 0, W, H, sky);

    // Sun / moon.
    QRadialGradient sun(QPointF(W * 0.7, H * 0.28), 260);
    sun.setColorAt(0, s.sun);
    QColor c2 = s.sun;
    c2.setAlpha(0);
    sun.setColorAt(1, c2);
    p.setPen(Qt::NoPen);
    p.setBrush(s.sun);
    p.drawEllipse(QPointF(W * 0.7, H * 0.28), 150, 150);

    // Hills.
    QPainterPath hill1;
    hill1.moveTo(0, H * 0.72);
    hill1.cubicTo(W * 0.25, H * 0.58, W * 0.45, H * 0.80, W * 0.72, H * 0.67);
    hill1.cubicTo(W * 0.86, H * 0.61, W * 0.95, H * 0.68, W, H * 0.64);
    hill1.lineTo(W, H);
    hill1.lineTo(0, H);
    hill1.closeSubpath();
    p.setBrush(s.hill1);
    p.drawPath(hill1);

    QPainterPath hill2;
    hill2.moveTo(0, H * 0.82);
    hill2.cubicTo(W * 0.22, H * 0.72, W * 0.5, H * 0.88, W * 0.78, H * 0.76);
    hill2.cubicTo(W * 0.9, H * 0.71, W * 0.97, H * 0.78, W, H * 0.76);
    hill2.lineTo(W, H);
    hill2.lineTo(0, H);
    hill2.closeSubpath();
    p.setBrush(s.hill2);
    p.drawPath(hill2);

    // Stylised plants/stems.
    p.setBrush(Qt::NoBrush);
    for (int i = 0; i < 7; ++i) {
        const qreal x = 90 + i * 140 + (i % 2) * 20;
        const qreal topY = H * (0.58 + (i % 3) * 0.05);
        QColor stem = s.ink;
        stem.setAlpha(150);
        p.setPen(QPen(stem, 5));
        QPainterPath stemPath;
        stemPath.moveTo(x, H * 0.9);
        stemPath.cubicTo(x - 20, H * 0.78, x + 26, topY + 80, x + ((i % 2) ? 30 : -24), topY);
        p.drawPath(stemPath);
        p.setPen(Qt::NoPen);
        p.setBrush(s.ink);
        p.drawEllipse(QPointF(x + ((i % 2) ? 34 : -28), topY + 6), 24, 38);
        QColor petal = s.sun;
        petal.setAlpha(235);
        p.setBrush(petal);
        p.drawEllipse(QPointF(x + ((i % 2) ? 46 : -40), topY - 26), 20, 20);
    }

    // Fine frame.
    const QColor textInk = (n == 3) ? s.ink : QColor("#3B2A22");
    QColor line = textInk;
    line.setAlpha(120);
    p.setPen(QPen(line, 2));
    p.drawRoundedRect(QRectF(46, 46, W - 92, H - 92), 12, 12);

    // Text.
    p.setPen(textInk);
    QFont titleFont;
    titleFont.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Georgia")});
    titleFont.setPixelSize(104);
    titleFont.setWeight(QFont::DemiBold);
    p.setFont(titleFont);
    p.drawText(QRectF(96, H * 0.085, W - 192, 150), Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8(s.title));

    QFont subFont;
    subFont.setFamilies({QStringLiteral("Microsoft YaHei UI")});
    subFont.setPixelSize(30);
    subFont.setLetterSpacing(QFont::AbsoluteSpacing, 3);
    p.setFont(subFont);
    p.drawText(QRectF(102, H * 0.085 + 148, W - 204, 50), Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8(s.sub));

    p.setFont(QFont(QStringLiteral("Georgia"), 24));
    p.drawText(QRectF(96, H - 122, 300, 40), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("PAPER GARDEN"));
    p.drawText(QRectF(W - 220, H - 122, 124, 40), Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("%1 / 4").arg(n + 1));
    p.end();
    const QString path = out + QStringLiteral("/page_%1.png").arg(n + 1);
    img.save(path, "PNG");
}

bool makeIcon(const QString &pngOut, const QString &icoOut)
{
    const int S = 512;
    QImage img(S, S, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    QPainterPath bg;
    bg.addRoundedRect(QRectF(20, 20, S - 40, S - 40), 116, 116);
    QLinearGradient g(0, 0, S * 0.8, S);
    g.setColorAt(0.0, QColor("#2D5D4B"));
    g.setColorAt(0.55, QColor("#1F4639"));
    g.setColorAt(1.0, QColor("#123027"));
    p.fillPath(bg, g);

    // Soft highlight.
    QRadialGradient glow(QPointF(S * 0.28, S * 0.2), S * 0.55);
    glow.setColorAt(0.0, QColor(255, 255, 255, 30));
    glow.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.fillPath(bg, glow);

    p.setPen(QPen(QColor(247, 238, 216, 52), 3));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(40, 40, S - 80, S - 80), 98, 98);

    // Open book pages.
    QPainterPath left;
    left.moveTo(256, 380);
    left.cubicTo(214, 350, 164, 338, 108, 346);
    left.lineTo(108, 176);
    left.cubicTo(164, 168, 216, 184, 256, 222);
    left.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#F8F0DD"));
    p.drawPath(left);

    QPainterPath right;
    right.moveTo(256, 380);
    right.cubicTo(298, 350, 348, 338, 404, 346);
    right.lineTo(404, 176);
    right.cubicTo(348, 168, 296, 184, 256, 222);
    right.closeSubpath();
    p.setBrush(QColor("#EFE3CC"));
    p.drawPath(right);

    // Page lines.
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(138, 90, 44, 92), 7, Qt::SolidLine, Qt::RoundCap));
    for (int i = 0; i < 3; ++i) {
        const qreal y = 236 + i * 34;
        QPainterPath l1;
        l1.moveTo(136, y + 4);
        l1.cubicTo(172, y, 206, y + 8, 232, y + 24);
        p.drawPath(l1);
        QPainterPath l2;
        l2.moveTo(376, y + 4);
        l2.cubicTo(340, y, 306, y + 8, 280, y + 24);
        p.drawPath(l2);
    }
    // Spine.
    p.setPen(QPen(QColor("#B3A184"), 5, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(256, 228), QPointF(256, 376));

    // Gold sun.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#E2BC7E"));
    p.drawEllipse(QPointF(360, 120), 24, 24);
    p.setPen(QPen(QColor("#E2BC7E"), 6, Qt::SolidLine, Qt::RoundCap));
    const qreal kPi = 3.14159265358979323846;
    for (int i = 0; i < 8; ++i) {
        const qreal a = i * kPi / 4.0;
        p.drawLine(QPointF(360 + std::cos(a) * 36, 120 + std::sin(a) * 36), QPointF(360 + std::cos(a) * 48, 120 + std::sin(a) * 48));
    }
    p.end();
    if (!img.save(pngOut, "PNG"))
        return false;

    // Multi-size frame ICO containing a 256px PNG.
    QImage small = img.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    small.save(&buf, "PNG");
    QByteArray ico;
    auto put16 = [&ico](quint16 v) {
        ico.append(char(v & 0xFF));
        ico.append(char((v >> 8) & 0xFF));
    };
    auto put32 = [&ico](quint32 v) {
        ico.append(char(v & 0xFF));
        ico.append(char((v >> 8) & 0xFF));
        ico.append(char((v >> 16) & 0xFF));
        ico.append(char((v >> 24) & 0xFF));
    };
    put16(0);
    put16(1);
    put16(1);
    ico.append(char(0));
    ico.append(char(0));
    ico.append(char(0));
    ico.append(char(0));
    put16(1);
    put16(32);
    put32(static_cast<quint32>(png.size()));
    put32(22);
    ico.append(png);
    QFile f(icoOut);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(ico) == ico.size();
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    // The offscreen QPA plugin on Windows has no system font database; register
    // CJK fonts explicitly so covers, sample PDF pages and CBZ pages show Chinese.
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == QLatin1String("offscreen")) {
        const QStringList fontFiles = {
            QStringLiteral("C:/Windows/Fonts/STSONG.TTF"),
            QStringLiteral("C:/Windows/Fonts/simsun.ttc"),
            QStringLiteral("C:/Windows/Fonts/msyh.ttc"),
            QStringLiteral("C:/Windows/Fonts/msyhbd.ttc"),
            QStringLiteral("C:/Windows/Fonts/simkai.ttf"),
            QStringLiteral("C:/Windows/Fonts/georgia.ttf"),
            QStringLiteral("C:/Windows/Fonts/georgiab.ttf"),
        };
        for (const QString &fontFile : fontFiles) {
            if (!QFileInfo::exists(fontFile))
                continue;
            const int id = QFontDatabase::addApplicationFont(fontFile);
            if (id >= 0)
                qWarning() << "sample-tools font:" << QFileInfo(fontFile).fileName()
                           << QFontDatabase::applicationFontFamilies(id);
        }
    }
    const QStringList args = app.arguments();
    if (args.size() < 3) {
        qWarning("usage: moread_sample_tools cover|pdf|cbz ...");
        return 2;
    }
    const QString mode = args.at(1);
    if (mode == QStringLiteral("cover") && args.size() >= 7) {
        return saveCover(args.at(2), args.at(3), args.at(4), args.at(5), args.at(6)) ? 0 : 1;
    }
    if (mode == QStringLiteral("pdf") && args.size() >= 3) {
        return makeSamplePdf(args.at(2)) ? 0 : 1;
    }
    if (mode == QStringLiteral("cbz") && args.size() >= 3) {
        QDir().mkpath(args.at(2));
        for (int i = 0; i < 4; ++i)
            drawCbzPage(args.at(2), i);
        return 0;
    }
    if (mode == QStringLiteral("icon") && args.size() >= 4) {
        return makeIcon(args.at(2), args.at(3)) ? 0 : 1;
    }
    return 2;
}