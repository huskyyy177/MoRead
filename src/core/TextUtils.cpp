#include "TextUtils.h"
#include <QHash>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QUrl>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace mread {

namespace {

bool isValidUtf8(const QByteArray &data)
{
    const auto *s = reinterpret_cast<const unsigned char *>(data.constData());
    const qsizetype n = data.size();
    qsizetype i = 0;
    while (i < n) {
        const unsigned char c = s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        int extra = 0;
        unsigned int cp = 0;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + extra >= n)
            return false;
        for (int k = 1; k <= extra; ++k) {
            const unsigned char cc = s[i + k];
            if ((cc & 0xC0) != 0x80)
                return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800)
            || (extra == 3 && cp < 0x10000) || cp > 0x10FFFF
            || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += extra + 1;
    }
    return true;
}

QString decodeCodePage(const QByteArray &data, unsigned int codePage)
{
#ifdef Q_OS_WIN
    if (data.isEmpty())
        return QString();
    const int needed = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, data.constData(),
                                           static_cast<int>(data.size()), nullptr, 0);
    if (needed <= 0)
        return QString();
    QString out;
    out.resize(needed);
    const int written = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, data.constData(),
                                            static_cast<int>(data.size()),
                                            reinterpret_cast<wchar_t *>(out.data()), needed);
    if (written <= 0)
        return QString();
    out.resize(written);
    return out;
#else
    Q_UNUSED(data);
    Q_UNUSED(codePage);
    return QString();
#endif
}

QString decodeUtf16(const QByteArray &data, bool littleEndian)
{
    QString out;
    const qsizetype n = data.size() / 2;
    out.reserve(n);
    const auto *p = reinterpret_cast<const unsigned char *>(data.constData());
    for (qsizetype i = 0; i < n; ++i) {
        const quint16 lo = p[i * 2];
        const quint16 hi = p[i * 2 + 1];
        const quint16 unit = littleEndian ? static_cast<quint16>(lo | (hi << 8))
                                          : static_cast<quint16>((lo << 8) | hi);
        if (unit == 0xFEFF && i == 0)
            continue;
        out.append(QChar(unit));
    }
    return out;
}

QString decodeUtf32(const QByteArray &data, bool littleEndian)
{
    QString out;
    const qsizetype n = data.size() / 4;
    const auto *p = reinterpret_cast<const unsigned char *>(data.constData());
    for (qsizetype i = 0; i < n; ++i) {
        quint32 cp = 0;
        if (littleEndian)
            cp = quint32(p[i * 4]) | (quint32(p[i * 4 + 1]) << 8) | (quint32(p[i * 4 + 2]) << 16)
                 | (quint32(p[i * 4 + 3]) << 24);
        else
            cp = (quint32(p[i * 4]) << 24) | (quint32(p[i * 4 + 1]) << 16)
                 | (quint32(p[i * 4 + 2]) << 8) | quint32(p[i * 4 + 3]);
        if (cp == 0xFEFF)
            continue;
        if (cp <= 0xFFFF) {
            out.append(QChar(static_cast<char16_t>(cp)));
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            out.append(QChar(static_cast<char16_t>(0xD800 + (cp >> 10))));
            out.append(QChar(static_cast<char16_t>(0xDC00 + (cp & 0x3FF))));
        }
    }
    return out;
}

struct Entity {
    const char *name;
    char16_t value;
};

const Entity kEntities[] = {
    {"nbsp", 0x00A0},   {"ensp", 0x2002},   {"emsp", 0x2003},   {"thinsp", 0x2009},
    {"zwnj", 0x200C},   {"zwj", 0x200D},    {"shy", 0x00AD},    {"ndash", 0x2013},
    {"mdash", 0x2014},  {"hellip", 0x2026}, {"lsquo", 0x2018},  {"rsquo", 0x2019},
    {"sbquo", 0x201A},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"bdquo", 0x201E},
    {"laquo", 0x00AB},  {"raquo", 0x00BB},  {"lsaquo", 0x2039}, {"rsaquo", 0x203A},
    {"bull", 0x2022},   {"middot", 0x00B7}, {"hellip", 0x2026}, {"copy", 0x00A9},
    {"reg", 0x00AE},    {"trade", 0x2122},  {"deg", 0x00B0},    {"plusmn", 0x00B1},
    {"times", 0x00D7},  {"divide", 0x00F7}, {"frac12", 0x00BD}, {"frac14", 0x00BC},
    {"frac34", 0x00BE}, {"sup2", 0x00B2},   {"sup3", 0x00B3},   {"micro", 0x00B5},
    {"para", 0x00B6},   {"sect", 0x00A7},   {"dagger", 0x2020}, {"Dagger", 0x2021},
    {"permil", 0x2030}, {"prime", 0x2032},  {"Prime", 0x2033},  {"larr", 0x2190},
    {"uarr", 0x2191},   {"rarr", 0x2192},   {"darr", 0x2193},   {"harr", 0x2194},
    {"le", 0x2264},     {"ge", 0x2265},     {"ne", 0x2260},     {"asymp", 0x2248},
    {"infin", 0x221E},  {"euro", 0x20AC},   {"pound", 0x00A3},  {"yen", 0x00A5},
    {"cent", 0x00A2},   {"curren", 0x00A4}, {"brvbar", 0x00A6}, {"uml", 0x00A8},
    {"ordf", 0x00AA},   {"ordm", 0x00BA},   {"not", 0x00AC},    {"macr", 0x00AF},
    {"acute", 0x00B4},  {"cedil", 0x00B8},  {"iquest", 0x00BF}, {"iexcl", 0x00A1},
    {"szlig", 0x00DF},  {"alpha", 0x03B1},  {"beta", 0x03B2},   {"gamma", 0x03B3},
    {"delta", 0x03B4},  {"epsilon", 0x03B5}, {"zeta", 0x03B6},  {"eta", 0x03B7},
    {"theta", 0x03B8},  {"iota", 0x03B9},   {"kappa", 0x03BA},  {"lambda", 0x03BB},
    {"mu", 0x03BC},     {"nu", 0x03BD},     {"xi", 0x03BE},     {"omicron", 0x03BF},
    {"pi", 0x03C0},     {"rho", 0x03C1},    {"sigma", 0x03C3},  {"tau", 0x03C4},
    {"upsilon", 0x03C5}, {"phi", 0x03C6},   {"chi", 0x03C7},    {"psi", 0x03C8},
    {"omega", 0x03C9},  {"Alpha", 0x0391},  {"Beta", 0x0392},   {"Gamma", 0x0393},
    {"Delta", 0x0394},  {"Theta", 0x0398},  {"Lambda", 0x039B}, {"Pi", 0x03A0},
    {"Sigma", 0x03A3},  {"Phi", 0x03A6},    {"Psi", 0x03A8},    {"Omega", 0x03A9},
};

} // namespace

QString decodeText(const QByteArray &data, QString *encoding)
{
    auto setEnc = [encoding](const char *name) {
        if (encoding)
            *encoding = QString::fromLatin1(name);
    };
    if (data.isEmpty()) {
        setEnc("UTF-8");
        return QString();
    }

    const auto *raw = reinterpret_cast<const unsigned char *>(data.constData());
    if (data.size() >= 4 && raw[0] == 0xFF && raw[1] == 0xFE && raw[2] == 0x00 && raw[3] == 0x00) {
        setEnc("UTF-32LE");
        return decodeUtf32(data.mid(4), true);
    }
    if (data.size() >= 4 && raw[0] == 0x00 && raw[1] == 0x00 && raw[2] == 0xFE && raw[3] == 0xFF) {
        setEnc("UTF-32BE");
        return decodeUtf32(data.mid(4), false);
    }
    if (data.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        setEnc("UTF-8");
        return QString::fromUtf8(data.mid(3));
    }
    if (data.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        setEnc("UTF-16LE");
        return decodeUtf16(data.mid(2), true);
    }
    if (data.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        setEnc("UTF-16BE");
        return decodeUtf16(data.mid(2), false);
    }

    // Heuristic: UTF-16 without BOM (many zero bytes in ASCII-heavy text).
    if (data.size() >= 8 && data.size() % 2 == 0) {
        int zeroEven = 0;
        int zeroOdd = 0;
        const qsizetype sample = qMin<qsizetype>(data.size(), 4096);
        for (qsizetype i = 0; i < sample; i += 2) {
            if (raw[i] == 0)
                ++zeroEven;
            if (raw[i + 1] == 0)
                ++zeroOdd;
        }
        const int pairs = static_cast<int>(sample / 2);
        if (zeroOdd > pairs / 4 && zeroEven <= pairs / 20) {
            setEnc("UTF-16LE");
            return decodeUtf16(data, true);
        }
        if (zeroEven > pairs / 4 && zeroOdd <= pairs / 20) {
            setEnc("UTF-16BE");
            return decodeUtf16(data, false);
        }
    }

    if (isValidUtf8(data)) {
        setEnc("UTF-8");
        return QString::fromUtf8(data);
    }

    QString gb = decodeCodePage(data, 54936); // GB18030 (also covers GBK / GB2312)
    if (!gb.isEmpty()) {
        setEnc("GB18030");
        return gb;
    }
    QStringDecoder decoder(QStringConverter::Encoding::System);
    const QString sys = decoder.decode(data);
    if (!decoder.hasError() && !sys.isEmpty()) {
        setEnc("System");
        return sys;
    }
    setEnc("UTF-8");
    return QString::fromUtf8(data);
}

QString decodeCp1252(const QByteArray &data)
{
    static const char16_t kCp1252[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    };
    QString out;
    out.reserve(data.size());
    for (const char ch : data) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 0x80 && c <= 0x9F)
            out.append(QChar(kCp1252[c - 0x80]));
        else
            out.append(QChar(ushort(c)));
    }
    return out;
}

QString normalizeNewlines(const QString &text)
{
    QString out = text;
    out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    out.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    out.replace(QChar(0x2029), QLatin1Char('\n'));
    out.replace(QChar(0x2028), QLatin1Char('\n'));
    out.remove(QChar(0xFEFF));
    return out;
}

QString collapseWhitespace(const QString &text)
{
    static const QRegularExpression re(QStringLiteral("[\\s\\x{00A0}\\x{3000}]+"));
    QString s = text;
    s.replace(re, QStringLiteral(" "));
    return s.trimmed();
}

QString decodeEntities(const QString &text)
{
    static const QHash<QString, QString> map = [] {
        QHash<QString, QString> m;
        for (const auto &e : kEntities)
            m.insert(QString::fromLatin1(e.name), QString(QChar(e.value)));
        m.insert(QStringLiteral("amp"), QStringLiteral("&"));
        m.insert(QStringLiteral("lt"), QStringLiteral("<"));
        m.insert(QStringLiteral("gt"), QStringLiteral(">"));
        m.insert(QStringLiteral("quot"), QStringLiteral("\""));
        m.insert(QStringLiteral("apos"), QStringLiteral("'"));
        return m;
    }();

    QString out;
    out.reserve(text.size());
    qsizetype i = 0;
    while (i < text.size()) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('&')) {
            const qsizetype semi = text.indexOf(QLatin1Char(';'), i + 1);
            if (semi > i + 1 && semi - i <= 12) {
                const QString name = text.mid(i + 1, semi - i - 1);
                if (name.startsWith(QLatin1Char('#'))) {
                    bool ok = false;
                    uint code = 0;
                    if (name.size() > 2 && (name.at(1) == QLatin1Char('x') || name.at(1) == QLatin1Char('X')))
                        code = name.mid(2).toUInt(&ok, 16);
                    else
                        code = name.mid(1).toUInt(&ok, 10);
                    if (ok && code > 0 && code <= 0x10FFFF) {
                        out.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&code), 1));
                        i = semi + 1;
                        continue;
                    }
                } else {
                    const auto it = map.constFind(name);
                    if (it != map.constEnd()) {
                        out.append(it.value());
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out.append(c);
        ++i;
    }
    return out;
}

QString stripHtml(const QString &html)
{
    QString s = html;
    static const QRegularExpression scriptRe(
        QStringLiteral("<(script|style|head)[^>]*>.*?</\\1\\s*>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    s.remove(scriptRe);
    static const QRegularExpression brRe(QStringLiteral("<\\s*(br|/p|/div|/h[1-6]|/li|/tr)\\b[^>]*>"),
                                         QRegularExpression::CaseInsensitiveOption);
    s.replace(brRe, QStringLiteral("\n"));
    static const QRegularExpression tagRe(QStringLiteral("<[^>]+>"));
    s.remove(tagRe);
    s = decodeEntities(s);
    static const QRegularExpression controls(QStringLiteral("[\\x{2066}-\\x{2069}\\x{202a}-\\x{202e}]"));
    s.remove(controls);
    s.replace(QChar(0x00A0), QLatin1Char(' '));
    return s;
}

QString htmlToPlainText(const QString &html)
{
    QString plain = stripHtml(html);
    const QStringList lines = plain.split(QLatin1Char('\n'));
    QStringList out;
    for (const QString &line : lines) {
        const QString c = line.simplified();
        if (!c.isEmpty())
            out.append(c);
    }
    return out.join(QLatin1Char('\n'));
}

QString escapeHtml(const QString &text)
{
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&':
            out.append(QStringLiteral("&amp;"));
            break;
        case '<':
            out.append(QStringLiteral("&lt;"));
            break;
        case '>':
            out.append(QStringLiteral("&gt;"));
            break;
        case '"':
            out.append(QStringLiteral("&quot;"));
            break;
        default:
            out.append(c);
            break;
        }
    }
    return out;
}

QString readingLink(const QString &href)
{
    const QString link = href.trimmed();
    if (link.isEmpty() || link.startsWith(QStringLiteral("//")) || link.contains(QLatin1Char('\\')))
        return {};
    const QUrl url(link);
    if (!url.isValid())
        return {};
    const auto scheme = url.scheme();
    if (scheme.isEmpty() || scheme == QStringLiteral("mailto")
        || ((scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) && !url.host().isEmpty()))
        return link;
    return {};
}

QString percentDecode(const QString &text)
{
    return QUrl::fromPercentEncoding(text.toUtf8());
}

QString cleanZipPath(const QString &path)
{
    QString p = path;
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (p.startsWith(QStringLiteral("./")))
        p.remove(0, 2);
    while (p.startsWith(QLatin1Char('/')))
        p.remove(0, 1);
    return p;
}

QString dirName(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash + 1);
}

QString baseName(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? path : path.mid(slash + 1);
}

QString fileStem(const QString &path)
{
    const QString base = baseName(path);
    const qsizetype dot = base.lastIndexOf(QLatin1Char('.'));
    return dot <= 0 ? base : base.left(dot);
}

QString joinZipPath(const QString &baseDir, const QString &relative)
{
    QString rel = relative;
    const qsizetype cut = rel.indexOf(QRegularExpression(QStringLiteral("[?#]")));
    if (cut >= 0)
        rel.truncate(cut);
    rel = percentDecode(rel);
    rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (rel.isEmpty())
        return cleanZipPath(baseDir);
    QString combined = rel.startsWith(QLatin1Char('/')) ? rel.mid(1) : (baseDir + rel);
    QStringList parts;
    const QStringList segs = combined.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &seg : segs) {
        if (seg == QStringLiteral("."))
            continue;
        if (seg == QStringLiteral("..")) {
            if (!parts.isEmpty())
                parts.removeLast();
            continue;
        }
        parts.append(seg);
    }
    return parts.join(QLatin1Char('/'));
}

int estimateWordCount(const QString &plainText)
{
    int count = 0;
    int latinRun = 0;
    auto flush = [&] {
        if (latinRun > 0) {
            ++count;
            latinRun = 0;
        }
    };
    for (const QChar c : plainText) {
        const ushort u = c.unicode();
        if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)
            || (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF)) {
            flush();
            ++count;
        } else if (c.isLetterOrNumber()) {
            ++latinRun;
        } else {
            flush();
        }
    }
    flush();
    return count;
}

QString formatBytes(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

quint16 readBe16(const char *p)
{
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    return static_cast<quint16>((u[0] << 8) | u[1]);
}

quint32 readBe32(const char *p)
{
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    return (quint32(u[0]) << 24) | (quint32(u[1]) << 16) | (quint32(u[2]) << 8) | quint32(u[3]);
}

quint16 readLe16(const char *p)
{
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    return static_cast<quint16>(u[0] | (u[1] << 8));
}

quint32 readLe32(const char *p)
{
    const auto *u = reinterpret_cast<const unsigned char *>(p);
    return quint32(u[0]) | (quint32(u[1]) << 8) | (quint32(u[2]) << 16) | (quint32(u[3]) << 24);
}

} // namespace mread
