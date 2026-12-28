#include "CoverFactory.h"
#include "ReadChannel.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImageReader>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QRadialGradient>
#include <QRandomGenerator>
#include <QSaveFile>

namespace mread {

namespace {

struct Palette {
    QColor top;
    QColor bottom;
    QColor ink;
    QColor accent;
    bool verticalStripes;
    bool arcTop;
};

const QList<Palette> &palettes()
{
    static const QList<Palette> p = {
        {QColor("#24463A"), QColor("#16302A"), QColor("#F4ECD8"), QColor("#D7B377"), true, true},
        {QColor("#B0513A"), QColor("#7E2E23"), QColor("#FAF1DF"), QColor("#F0C98A"), false, true},
        {QColor("#243352"), QColor("#111B30"), QColor("#F1E9D8"), QColor("#D9B36C"), true, false},
        {QColor("#D2A052"), QColor("#AD7731"), QColor("#2C2418"), QColor("#FFF5DE"), false, true},
        {QColor("#55374E"), QColor("#32202F"), QColor("#F6ECDD"), QColor("#E0B98A"), true, true},
        {QColor("#3A4A52"), QColor("#212D33"), QColor("#F3EEE2"), QColor("#E4A177"), false, false},
    };
    return p;
}

QStringList wrapTitle(const QString &title, const QFont &font, qreal maxWidth)
{
    QFontMetricsF fm(font);
    QStringList lines;
    const QString clean = title.simplified();
    if (clean.isEmpty())
        return {QStringLiteral("未命名")};

    // Split into wrap units: CJK characters individually, Latin words as units.
    QStringList units;
    QString word;
    auto flushWord = [&] {
        if (!word.isEmpty()) {
            units.append(word);
            word.clear();
        }
    };
    for (const QChar c : clean) {
        const ushort u = c.unicode();
        const bool cjk = (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
                         || (u >= 0xFF00 && u <= 0xFFEF);
        if (cjk) {
            flushWord();
            units.append(QString(c));
        } else if (c == QLatin1Char(' ')) {
            flushWord();
            units.append(QStringLiteral(" "));
        } else {
            word.append(c);
        }
    }
    flushWord();

    QString line;
    for (const QString &u : std::as_const(units)) {
        const QString candidate = line + u;
        if (!line.isEmpty() && fm.horizontalAdvance(candidate) > maxWidth) {
            lines.append(line.trimmed());
            line = (u == QStringLiteral(" ")) ? QString() : u;
        } else {
            line = candidate;
        }
    }
    if (!line.trimmed().isEmpty())
        lines.append(line.trimmed());
    if (lines.isEmpty())
        lines.append(clean.left(1));
    return lines;
}

} // namespace

QImage CoverFactory::generateCover(const QString &title, const QString &author, const QString &formatLabel,
                                   const QString &seed, const QSize &size)
{
    const QSize sz = size.isEmpty() ? QSize(600, 840) : size;
    QImage img(sz, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);

    const auto firstByte = seed.isEmpty() ? title.size() : seed.front().unicode();
    const auto &pal = palettes().at(firstByte % palettes().size());
    const qreal w = sz.width();
    const qreal h = sz.height();
    const qreal scale = w / 600.0;
    const QRectF full(0, 0, w, h);

    // Rounded corners (radius 22 at 600 width).
    const qreal radius = 20.0 * scale;
    QPainterPath clipPath;
    clipPath.addRoundedRect(full, radius, radius);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setClipPath(clipPath);

    // Base gradient.
    QLinearGradient bg(0, 0, w * 0.35, h);
    bg.setColorAt(0.0, pal.top);
    bg.setColorAt(1.0, pal.bottom);
    p.fillRect(full, bg);

    // Soft radial glow.
    QRadialGradient glow(QPointF(w * 0.78, h * 0.16), w * 0.9);
    QColor glowColor = pal.accent;
    glowColor.setAlpha(34);
    glow.setColorAt(0.0, glowColor);
    glowColor.setAlpha(0);
    glow.setColorAt(1.0, glowColor);
    p.fillRect(full, glow);

    // Decorative pattern.
    if (pal.verticalStripes) {
        QColor stripe = pal.ink;
        stripe.setAlpha(10);
        p.setPen(Qt::NoPen);
        p.setBrush(stripe);
        for (int i = 0; i < 9; ++i) {
            const qreal x = w - (34 + i * 26) * scale;
            p.drawRect(QRectF(x, 0, 8 * scale, h));
        }
    }
    if (pal.arcTop) {
        p.setBrush(Qt::NoBrush);
        for (int i = 0; i < 4; ++i) {
            QColor ring = pal.accent;
            ring.setAlpha(26 + i * 9);
            QPen pen(ring, 1.6 * scale);
            p.setPen(pen);
            const qreal r = (100 + i * 30) * scale;
            p.drawEllipse(QPointF(w + 20 * scale, h * 0.12), r, r);
        }
    } else {
        // Fine dotted grid at bottom right.
        QColor dot = pal.accent;
        dot.setAlpha(38);
        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 8; ++c) {
                p.drawEllipse(QPointF(w - (42 + c * 18) * scale, h - (46 + r * 18) * scale), 1.9 * scale, 1.9 * scale);
            }
        }
    }

    // Inner double frame.
    p.setBrush(Qt::NoBrush);
    QColor frame = pal.ink;
    frame.setAlpha(70);
    p.setPen(QPen(frame, 1.4 * scale));
    p.drawRoundedRect(QRectF(26 * scale, 26 * scale, w - 52 * scale, h - 52 * scale), 8 * scale, 8 * scale);
    frame.setAlpha(30);
    p.setPen(QPen(frame, 1.0 * scale));
    p.drawRoundedRect(QRectF(36 * scale, 36 * scale, w - 72 * scale, h - 72 * scale), 5 * scale, 5 * scale);

    // Top label.
    QFont topFont;
    topFont.setFamilies({QStringLiteral("Georgia"), QStringLiteral("Times New Roman"), QStringLiteral("Microsoft YaHei UI")});
    topFont.setPixelSize(int(12.5 * scale));
    topFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.4 * scale);
    p.setFont(topFont);
    QColor soft = pal.ink;
    soft.setAlpha(190);
    p.setPen(soft);
    p.drawText(QRectF(52 * scale, 60 * scale, w - 104 * scale, 24 * scale), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("MO·READ  /  墨阅藏书"));

    // Ornamental line.
    QColor accent = pal.accent;
    accent.setAlpha(220);
    p.setPen(QPen(accent, 2.2 * scale));
    p.drawLine(QPointF(52 * scale, 104 * scale), QPointF(104 * scale, 104 * scale));
    p.setBrush(accent);
    p.setPen(Qt::NoPen);
    const QPointF diamond(118 * scale, 104 * scale);
    QPolygonF poly;
    poly << QPointF(diamond.x(), diamond.y() - 4.5 * scale) << QPointF(diamond.x() + 4.5 * scale, diamond.y())
         << QPointF(diamond.x(), diamond.y() + 4.5 * scale) << QPointF(diamond.x() - 4.5 * scale, diamond.y());
    p.drawPolygon(poly);

    // Title (auto size + wrap).
    const QString cleanTitle = title.simplified().isEmpty() ? QStringLiteral("未命名") : title.simplified();
    qreal titleSize = 78.0 * scale;
    const int titleLen = cleanTitle.size();
    if (titleLen > 4 && titleLen <= 5)
        titleSize = 70.0 * scale;
    else if (titleLen > 5 && titleLen <= 7)
        titleSize = 62.0 * scale;
    else if (titleLen > 7 && titleLen <= 11)
        titleSize = 52.0 * scale;
    else if (titleLen > 11)
        titleSize = 44.0 * scale;

    QFont titleFont;
    titleFont.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Songti SC"),
                           QStringLiteral("Georgia"), QStringLiteral("Microsoft YaHei")});
    titleFont.setPixelSize(int(titleSize));
    titleFont.setWeight(QFont::DemiBold);

    QStringList lines = wrapTitle(cleanTitle, titleFont, w - 132 * scale);
    // Shrink if too many lines.
    while (lines.size() > 5 && titleSize > 34 * scale) {
        titleSize *= 0.9;
        titleFont.setPixelSize(int(titleSize));
        lines = wrapTitle(cleanTitle, titleFont, w - 132 * scale);
    }

    const qreal lineHeight = titleSize * 1.26;
    const qreal blockH = lines.size() * lineHeight;
    qreal y = h * 0.46 - blockH * 0.5;
    y = qMax(y, 160.0 * scale);
    p.setFont(titleFont);
    p.setPen(pal.ink);
    for (const QString &line : lines) {
        p.drawText(QRectF(52 * scale, y, w - 104 * scale, lineHeight), Qt::AlignLeft | Qt::AlignVCenter, line);
        y += lineHeight;
    }

    // Accent rule under title.
    const qreal ruleY = qMin(y + 26 * scale, h - 200 * scale);
    QColor ruleColor = pal.accent;
    ruleColor.setAlpha(200);
    p.setPen(QPen(ruleColor, 1.6 * scale));
    p.drawLine(QPointF(54 * scale, ruleY), QPointF(134 * scale, ruleY));

    // Author.
    QFont authorFont;
    authorFont.setFamilies({QStringLiteral("STSong"), QStringLiteral("SimSun"), QStringLiteral("Microsoft YaHei UI")});
    authorFont.setPixelSize(int(24 * scale));
    p.setFont(authorFont);
    QColor authorColor = pal.ink;
    authorColor.setAlpha(225);
    p.setPen(authorColor);
    const QString authorText = author.simplified().isEmpty() ? QStringLiteral("佚名") : author.simplified();
    p.drawText(QRectF(52 * scale, ruleY + 18 * scale, w - 160 * scale, 40 * scale), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("%1 著").arg(authorText.left(18)));

    // Format pill at bottom right.
    if (!formatLabel.isEmpty()) {
        QFont pillFont;
        pillFont.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei UI")});
        pillFont.setPixelSize(int(13 * scale));
        pillFont.setWeight(QFont::DemiBold);
        pillFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.4 * scale);
        p.setFont(pillFont);
        const QString label = formatLabel.toUpper();
        const QFontMetricsF fm(pillFont);
        const qreal tw = fm.horizontalAdvance(label) + 30 * scale;
        const QRectF pill(w - 54 * scale - tw, h - 84 * scale, tw, 28 * scale);
        QColor pillBg = pal.ink;
        pillBg.setAlpha(22);
        p.setBrush(pillBg);
        QColor pillBorder = pal.ink;
        pillBorder.setAlpha(110);
        p.setPen(QPen(pillBorder, 1.1 * scale));
        p.drawRoundedRect(pill, 14 * scale, 14 * scale);
        p.setPen(pal.ink);
        p.drawText(pill, Qt::AlignCenter, label);
    }

    // Bottom-left small edition line.
    QFont smallFont;
    smallFont.setFamilies({QStringLiteral("Georgia"), QStringLiteral("Microsoft YaHei UI")});
    smallFont.setPixelSize(int(11 * scale));
    smallFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.2 * scale);
    p.setFont(smallFont);
    QColor smallColor = pal.ink;
    smallColor.setAlpha(140);
    p.setPen(smallColor);
    p.drawText(QRectF(52 * scale, h - 84 * scale, 280 * scale, 28 * scale), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("PERSONAL  EDITION"));

    p.end();
    return img;
}

QByteArray CoverFactory::encodeJpeg(const QImage &image, int quality)
{
    if (image.isNull())
        return QByteArray();
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    image.save(&buf, "JPEG", quality);
    return out;
}

static bool writePixels(QImage img,const QString &outPath,int maxDimension);

bool CoverFactory::importCover(const QString &source,const QString &outPath,int maxDimension)
{
    const QFileInfo input(source);
    const QFileInfo output(outPath);
    if (!input.isFile() || input.isSymLink() || input.size()<=0 || input.size()>(64LL<<20) ||
        input==output || output.isSymLink() || maxDimension<1 || maxDimension>2048) return false;
#ifdef MOREAD_READER_SANDBOX
    using namespace Qt::StringLiterals;
    ReadChannel worker;
    const auto info=worker.start(input.absoluteFilePath(),{{u"cmd"_s,u"decodeCover"_s},{u"edge"_s,maxDimension}});
    const QSize size(info.value(u"w"_s).toInt(),info.value(u"h"_s).toInt());
    if (size.isEmpty() || size.width()>maxDimension || size.height()>maxDimension) return false;
    const auto image=worker.image({{u"cmd"_s,u"coverPixels"_s}},size);
    return writePixels(image,outPath,maxDimension);
#else
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto bytes=file.read((64LL<<20)+1);
    return bytes.size()==input.size() && writeCoverFile(bytes,outPath,maxDimension);
#endif
}

bool CoverFactory::writeCoverFile(const QByteArray &rawImage, const QString &outPath, int maxDimension)
{
    QBuffer input;
    input.setData(rawImage);
    if (!input.open(QIODevice::ReadOnly))
        return false;
    QImageReader reader(&input);
    reader.setAutoTransform(true);
    return writePixels(reader.read(),outPath,maxDimension);
}

static bool writePixels(QImage img,const QString &outPath,int maxDimension)
{
    if (img.isNull())
        return false;
    if (qMax(img.width(), img.height()) > maxDimension)
        img = img.scaled(maxDimension, maxDimension, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (img.hasAlphaChannel()) {
        QImage paper(img.size(), QImage::Format_RGB32);
        paper.fill(Qt::white);
        QPainter p(&paper);
        p.drawImage(0, 0, img);
        p.end();
        img = paper;
    }
    QByteArray jpg;
    QBuffer buf(&jpg);
    buf.open(QIODevice::WriteOnly);
    if (!img.save(&buf, "JPEG", 92))
        return false;
    QFileInfo fi(outPath);
    QDir().mkpath(fi.absolutePath());
    QSaveFile f(outPath);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(jpg) == jpg.size() && f.commit();
}

QList<QSize> CoverFactory::coverPalette()
{
    QList<QSize> out;
    for (int i = 0; i < 6; ++i)
        out.append(QSize(600, 840));
    return out;
}

} // namespace mread
