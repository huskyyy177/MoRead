#pragma once
#include <QTextBlockFormat>
#include <QTextDocument>

namespace mread::flow {

// A compact value carried through the HTML importer using -qt-user-state.
// Move it to a document property before cloning chapter fragments.
constexpr int property = QTextFormat::UserProperty + 0x240;
constexpr int marker = 0x00540000;
enum Rule {
    KeepTogether = 1, KeepNext = 2, KeepPrevious = 4, ExplicitLtr = 8,
    ExplicitRtl = 16, AlignLeft = 32, AlignRight = 64, Justify = 128,
    Balance = 1 << 16, Pretty = 1 << 17
};
constexpr int widows(int value) { return (value >> 8) & 15; }
constexpr int orphans(int value) { return (value >> 12) & 15; }
inline int rule(const QTextBlockFormat &format) { return format.intProperty(property); }
inline bool directionControl(QChar c) {
    return (c.unicode() >= 0x2066 && c.unicode() <= 0x2069) ||
           (c.unicode() >= 0x202a && c.unicode() <= 0x202e);
}
void importRules(QTextDocument *document);
void balanceLines(QTextDocument *document);
void refinePages(QTextDocument *document, qreal pageHeight);

} // namespace mread::flow
