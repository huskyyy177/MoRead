#pragma once
#include <QString>
#include <QVector>
#include <algorithm>

namespace mread {
// The document model has three coordinate systems. The source string is used by
// copy/search and new locators. Qt positions include synthetic typography and a
// single object character per formula. Line and page indices are visual only.
class TextProjection
{
public:
    struct Expansion {
        int position;
        QString text;
    };

    void build(QString input, const QVector<int> &insertions, const QVector<Expansion> &objects)
    {
        spans.clear();
        // Keep a single implicitly shared source string for ordinary chapters.
        if (objects.isEmpty()) {
            source = std::move(input);
            int displacement = 0;
            spans.reserve(insertions.size());
            for (int p : insertions) {
                spans.append({p, p, p + displacement, p + displacement + 1});
                ++displacement;
            }
            return;
        }
        source.clear();
        source.reserve(input.size());
        int from = 0, virtualChars = 0, i = 0, j = 0;
        while (i < insertions.size() || j < objects.size()) {
            const bool object = i == insertions.size() || (j < objects.size() && objects.at(j).position < insertions.at(i));
            const int pos = object ? objects.at(j).position : insertions.at(i++);
            source += QStringView(input).mid(from, pos - from);
            const int begin = int(source.size());
            const int view = pos + virtualChars;
            if (object) source += objects.at(j++).text;
            else ++virtualChars;
            from = pos + int(object);
            spans.append({begin, int(source.size()), view, view + 1});
        }
        source += QStringView(input).mid(from);
    }

    int toSource(int pos) const
    {
        auto after = std::upper_bound(spans.cbegin(), spans.cend(), pos, [](int v, const Span &s) { return v < s.viewEnd; });
        if (after != spans.cbegin()) {
            const auto &s = *std::prev(after);
            pos += s.end - s.viewEnd;
        }
        return qBound(0, pos, int(source.size()));
    }
    int toView(int pos, bool rangeEnd = false) const
    {
        pos = qBound(0, pos, int(source.size()));
        auto next = std::lower_bound(spans.cbegin(), spans.cend(), pos, [](const Span &s, int v) { return s.end < v; });
        if (next == spans.cend()) return spans.isEmpty() ? pos : pos + spans.last().viewEnd - spans.last().end;
        if (pos < next->start) return pos + next->view - next->start;
        if (next->start == next->end) {
            if (rangeEnd) return next->view;
            // Adjacent bidi delimiters occupy no logical source characters.
            auto following = std::upper_bound(next, spans.cend(), pos,
                [](int v, const Span &s) { return v < s.end; });
            return std::prev(following)->viewEnd;
        }
        if (pos == next->start) return next->view;
        return rangeEnd || pos == next->end ? next->viewEnd : next->view;
    }
    QString selected(int first, int last) const
    {
        const int from = toSource(first);
        QString text = source.mid(from, qMax(0, toSource(last) - from));
        text.remove(QChar::ObjectReplacementCharacter);
        return text;
    }
    const QString &text() const { return source; }
private:
    struct Span { int start, end, view, viewEnd; };
    QString source;
    QVector<Span> spans;
};
} // namespace mread
