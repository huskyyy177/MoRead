#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <stop_token>

namespace mread {

// Rows come from the in-memory, filtered research index. No input document
// paths, metadata, source attachments or original HTML are carried over.
struct BilingualBook {
    struct Row { QString source, translation; bool heading; };
    struct Section { int number; QString label; QList<Row> rows; };
    QList<Section> sections;
    bool toEnglish = false;
    static bool available();
    void append(int number, const QString &label, const QString &source, const QString &translation, bool heading);
    QByteArray encode(bool epub, const std::stop_token &stop) const;
private:
    qsizetype length = 0;
};
} // namespace mread
