#pragma once

#include "CssLite.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <functional>

namespace mread {

struct HtmlConvertOptions {
    bool localFile = false;
    QString css;       // CSS text collected from stylesheets
    QString baseDir;   // directory of the source document (with trailing '/', may be empty)
    std::function<QString(const QString &resolvedPath)> imageResolver;
    std::function<QString(const QString &resolvedPath)> styleResolver;
    std::function<QString(const QString &sheet, const QString &baseDir)> inlineStyles;
    std::function<QString(const QByteArray &bytes)> imageBytesSink;
};

struct HtmlConvertResult {
    bool ok = false;
    QString html;
    QString title;
    QString firstHeading;
    int blockCount = 0;
    bool vertical = false;
    bool verticalLtr = false;
    bool rightToLeft = false;
    QHash<QString, QString> footnotes;
    QHash<QString, int> anchors; // anchor id -> zero-based block ordinal
};

// Convert XHTML/XML documents (EPUB chapters, FB2 bodies, ...) into clean, flat block HTML
// understood by QTextDocument and our reading engine.
HtmlConvertResult convertXhtml(const QString &source, const HtmlConvertOptions &options);

// Sanitize an arbitrary HTML fragment; returns an empty result when XML parsing is impossible.
QString sanitizeXmlForDom(const QString &source);
QString localTagName(const QString &name);

} // namespace mread
