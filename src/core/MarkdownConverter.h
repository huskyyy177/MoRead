#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <functional>

namespace mread {

struct MarkdownOptions {
    std::function<QString(const QString &resolvedPath)> imageResolver;
    std::function<QString(const QByteArray &bytes)> imageBytesSink;
};

struct MarkdownChapter {
    QString title;
    QString html;
    int blockCount = 0;
};

struct MarkdownResult {
    QString title;
    QString author;
    QList<MarkdownChapter> chapters;
    int wordCount = 0;
};

MarkdownResult convertMarkdown(const QString &text, const MarkdownOptions &options);

} // namespace mread