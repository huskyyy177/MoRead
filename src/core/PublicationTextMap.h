#pragma once
#include <QString>
#include <QVector>
#include <algorithm>

namespace mread {

// Both renderers count UTF-16 code units. QTextDocument inserts paragraph
// separators and object placeholders. Chromium collapses runs of whitespace.
// Keep a reversible map for those differences, never save browser pixels.
class PublicationTextMap {
public:
    struct Range {
        int first = -1, last = -1;
        bool valid() const { return first >= 0 && last > first; }
        bool operator==(const Range &) const = default;
    };

    struct Landmark { Range source, dom; };

    void build(const QString &source, const QString &dom, const QVector<Landmark> &anchors = {})
    {
        m_source.build(source);
        m_dom.build(dom);
        m_landmarks.clear();
        m_same = !m_dom.text.isEmpty() && m_dom.text == m_source.text;
        if (!available() || anchors.size()>4096) return;
        // Explicit EPUB fragment IDs can disambiguate short repeated captions.
        // Accept only entire blocks with identical projected text and an
        // unambiguous order. Neither a shared ID nor a similar prefix suffices.
        int budget=3000000;
        for (const auto &pair:anchors) {
            if (!pair.source.valid() || !pair.dom.valid() || pair.source.last>m_source.size ||
                pair.dom.last>m_dom.size) continue;
            const Range a{m_source.at(pair.source.first),m_source.at(pair.source.last)};
            const Range b{m_dom.at(pair.dom.first),m_dom.at(pair.dom.last)};
            if (!a.valid() || !b.valid() || a.last-a.first!=b.last-b.first) continue;
            budget-=a.last-a.first;
            if (budget<0) { m_landmarks.clear(); return; }
            if (QStringView(m_source.text).sliced(a.first,a.last-a.first)!=
                QStringView(m_dom.text).sliced(b.first,b.last-b.first)) continue;
            if (!m_landmarks.isEmpty()) {
                const auto &old=m_landmarks.last();
                if (old.source==a && old.dom==b) continue;
                if (old.source.last>a.first || old.dom.last>b.first) { m_landmarks.clear(); return; }
            }
            if (a.first!=b.first) m_same=false;
            m_landmarks.append(Landmark{a,b});
        }
    }
    bool available() const { return !m_source.text.isEmpty() && !m_dom.text.isEmpty(); }
    Range toSource(int first, int last) const { return map(m_dom, m_source, first, last); }
    Range toDom(int first, int last) const { return map(m_source, m_dom, first, last); }
    static QString compact(const QString &text)
    {
        QString out;
        for (const auto ch : text)
            if (!ignored(ch)) out += ch;
        return out;
    }
private:
    static bool ignored(QChar ch)
    {
        const ushort c = ch.unicode();
        return ch.isSpace() || ch == QChar::ObjectReplacementCharacter ||
               c == 0xad || c == 0xfeff || c == 0x200b || c == 0x200e || c == 0x200f ||
               (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
    }
    struct Index {
        int size = 0;
        QString text;
        QVector<int> offset;
        void build(const QString &raw)
        {
            text.clear();
            offset.clear();
            size = int(raw.size());
            if (size > 1500000) return;
            for (int i = 0; i < size; ++i) {
                if (ignored(raw[i])) continue;
                text += raw[i];
                offset.append(i);
            }
        }
        int at(int pos) const
        {
            return int(std::lower_bound(offset.cbegin(), offset.cend(), pos) - offset.cbegin());
        }
    };
    Range map(const Index &a, const Index &b, int first, int last) const
    {
        if (!available() || first < 0 || first >= last || last > a.size) return {};
        const int start = a.at(first), end = a.at(last), length = end - start;
        if (length <= 0 || a.text[start].isLowSurrogate() || a.text[end-1].isHighSurrogate()) return {};
        int at = -1;
        if (m_same) at = start;
        else if (!m_landmarks.isEmpty()) {
            const bool fromDom=&a==&m_dom;
            const auto found=std::lower_bound(m_landmarks.cbegin(),m_landmarks.cend(),start,
                [fromDom](const Landmark &p,int pos){ return (fromDom?p.dom:p.source).last<=pos; });
            if (found!=m_landmarks.cend()) {
                const auto here=fromDom?found->dom:found->source;
                const auto there=fromDom?found->source:found->dom;
                if (here.first<=start && end<=here.last) at=there.first+start-here.first;
            }
        }
        if (at<0) {
            // Ruby, images, notes and generated headings can differ. A quote
            // must be unique in *both* projections with the same context.
            // Never use a percentage or the first match for an annotation.
            for (const int margin : {64, 28, 12, 5, 0}) {
                const int left = qMax(0, start-margin);
                const int right = qMin(int(a.text.size()), end+margin);
                if (right-left < 4) continue;
                const auto quote = QStringView(a.text).mid(left, right-left);
                const auto match = b.text.indexOf(quote);
                if (match < 0 || b.text.indexOf(quote, match+1) >= 0 ||
                    a.text.indexOf(quote) != left || a.text.indexOf(quote, left+1) >= 0) continue;
                at = int(match) + start-left;
                break;
            }
        }
        if (at < 0 || at+length > b.offset.size()) return {};
        return {b.offset[at], b.offset[at+length-1]+1};
    }
    Index m_source, m_dom;
    QVector<Landmark> m_landmarks;
    bool m_same = false;
};

} // namespace mread
