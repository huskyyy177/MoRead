#include "PublicationFlow.h"
#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <cmath>
#include <limits>

namespace mread::flow {
void importRules(QTextDocument *document)
{
    for (QTextBlock b = document->begin(); b.isValid(); b = b.next()) {
        int state = b.userState();
        if ((state & 0xffff0000) == 0x00520000) state = marker | (state & 0xffff);
        if ((state & 0xfffc0000) != (marker & 0xfffc0000)) continue;
        auto format = b.blockFormat();
        format.setProperty(property, state & 0x3ffff);
        if (state & ExplicitRtl) format.setLayoutDirection(Qt::RightToLeft);
        if (state & ExplicitLtr) format.setLayoutDirection(Qt::LeftToRight);
        b.setUserState(-1);
        QTextCursor(b).setBlockFormat(format);
    }
}

// Use Qt shaping and Unicode line-break opportunities at a range of widths.
// Adjust only the block's available measure, never the text or its offsets.
void balanceLines(QTextDocument *document)
{
    if (!document || document->pageSize().width() <= 0) return;
    struct Change { QTextBlock block; QTextBlockFormat before, after; int lines; };
    QList<Change> changes;
    int budget = 24000;
    for (auto b = document->begin(); b.isValid() && budget > 0; b = b.next()) {
        const auto format = b.blockFormat();
        const auto policy = rule(format);
        if (!(policy & (Balance | Pretty)) || b.length() > 1024 || b.length() < 5 ||
            b.textList() || QTextCursor(b).currentTable() || format.nonBreakableLines()) continue;
        const auto text = b.text();
        if (text.contains(QChar::ObjectReplacementCharacter) || text.contains(QChar::LineSeparator) ||
            text.contains(u'\t') || text.contains(u'\n')) continue;
        document->documentLayout()->blockBoundingRect(b);
        const auto *original = b.layout();
        const int n = original->lineCount();
        if (n < 2 || n > ((policy & Balance) ? 6 : 12)) continue;
        const qreal width = original->lineAt(1).width();
        const qreal indent = format.textIndent();
        if (width < 64 || std::abs(width + format.leftMargin() + format.rightMargin()
            + 2 * document->documentMargin() - document->pageSize().width()) > 1) continue;
        if ((policy & Pretty) && original->lineAt(n-1).naturalTextWidth() > width * .28) continue;
        budget -= b.length();
        QTextLayout probe(text, document->defaultFont());
        probe.setTextOption(original->textOption());
        QList<QTextLayout::FormatRange> ranges;
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            ranges.append({fragment.position()-b.position(), fragment.length(), fragment.charFormat()});
        }
        probe.setFormats(ranges);
        qreal low = width * ((policy & Pretty) ? .88 : .48), high = width, best = width;
        qreal cost = std::numeric_limits<qreal>::max();
        for (int pass = 0; pass < 10; ++pass) {
            const qreal measure = pass ? (low + high) / 2 : width;
            probe.beginLayout();
            qreal shortest = width, longest = 0, last = 0;
            int lines = 0;
            while (lines <= n) {
                auto line = probe.createLine();
                if (!line.isValid()) break;
                line.setLineWidth(qMax(1., measure - (lines ? 0. : indent)));
                last = line.naturalTextWidth();
                shortest = qMin(shortest, last);
                longest = qMax(longest, last);
                ++lines;
            }
            probe.endLayout();
            if (lines != n) {
                if (!pass) break;
                low = measure;
                continue;
            }
            high = measure;
            const qreal penalty = (policy & Pretty) ? qMax(0., .28 * width - last) + (width-measure)*.2
                                                    : longest - shortest;
            if (penalty < cost) { cost = penalty; best = measure; }
        }
        const qreal delta = width - best;
        if (delta < 1.) continue;
        auto updated = format;
        const bool right = format.alignment().testFlag(Qt::AlignRight) ||
                           (b.textDirection() == Qt::RightToLeft && !format.alignment().testFlag(Qt::AlignAbsolute));
        const qreal left = format.alignment().testFlag(Qt::AlignHCenter) ? delta / 2 : right ? delta : 0;
        updated.setLeftMargin(format.leftMargin() + left);
        updated.setRightMargin(format.rightMargin() + delta - left);
        changes.append({b,format,updated,n});
    }
    if (changes.isEmpty()) return;
    document->setLayoutEnabled(false);
    for (const auto &c : std::as_const(changes)) QTextCursor(c.block).setBlockFormat(c.after);
    document->setLayoutEnabled(true);
    // A float or special font may cause the document layout to differ from
    // the probe. Preserve the author's width in that case.
    for (const auto &c : std::as_const(changes)) {
        document->documentLayout()->blockBoundingRect(c.block);
        if (c.block.layout()->lineCount() != c.lines) QTextCursor(c.block).setBlockFormat(c.before);
    }
}

void refinePages(QTextDocument *document, qreal pageHeight)
{
    if (!document || pageHeight <= 0) return;
    const auto *layout = document->documentLayout();
    const auto pageFor = [pageHeight](qreal y) { return int(std::floor(qMax(0., y) / pageHeight)); };
    // Always inspect a complete layout before changing it. Bound the number
    // of passes so long chains of incompatible keep rules cannot loop.
    for (int pass = 0; pass < 3 && document->pageCount() > 1; ++pass) {
        QList<QTextBlock> breaks;
        int lastPage = -1;
        for (auto b = document->begin(); b.isValid(); b = b.next()) {
            const auto bf = b.blockFormat();
            if (bf.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore) || QTextCursor(b).currentTable()) continue;
            const auto *lines = b.layout();
            if (!lines || lines->lineCount() < 1 || b.text().trimmed().isEmpty()) continue;
            const auto bounds = layout->blockBoundingRect(b);
            const int n = lines->lineCount();
            const auto linePage = [&](int i) {
                const auto line = lines->lineAt(i);
                return pageFor(bounds.top() + line.y() + line.height() * .5);
            };
            const int first = linePage(0), last = linePage(n - 1);
            if (first == lastPage || bounds.top() - first * pageHeight <= 1.) continue;
            const int style = rule(bf);
            const auto next = b.next();
            const auto following = next.isValid() ? next.blockFormat() : QTextBlockFormat{};
            const bool paired = next.isValid() && !bf.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysAfter)
                && !following.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore)
                && (bf.headingLevel() > 0 || (style & KeepNext) || (rule(following) & KeepPrevious));
            bool push = paired && pageFor(layout->blockBoundingRect(next).top() + .25) > first;
            if (last != first) {
                int head = 1, tail = 1;
                while (head < n && head < 15 && linePage(head) == first) ++head;
                while (tail < n && tail < 15 && linePage(n - tail - 1) == last) ++tail;
                // The bounding rectangle includes page gaps. Count real lines
                // and estimate the unsplit height from line advances instead.
                qreal total = 0;
                for (int i = 0; i < n && total <= pageHeight; ++i) {
                    auto line = lines->lineAt(i);
                    total += qMax(line.height(), bf.lineHeight(line.height(), 1.0));
                }
                const bool fits = total <= pageHeight;
                const int minFirst = orphans(style) ? orphans(style) : 2;
                const int minLast = widows(style) ? widows(style) : 2;
                push = head < minFirst || (fits && (tail < minLast || (style & KeepTogether) || bf.headingLevel()));
            }
            if (!push) continue;
            // Never insert a second break between an explicitly paired caption
            // and a block which is about to move to the next page.
            auto target = b;
            for (int i = 0; i < 6; ++i) {
                auto prev = target.previous();
                if (!prev.isValid() || QTextCursor(prev).currentTable()) break;
                auto before = prev.blockFormat();
                if (!(rule(before) & KeepNext) && !(rule(target.blockFormat()) & KeepPrevious) && !before.headingLevel()) break;
                const qreal previousTop = layout->blockBoundingRect(prev).top();
                if (pageFor(previousTop + .25) != first || previousTop - first * pageHeight <= 1. ||
                    before.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore)) break;
                target = prev;
            }
            if (target == document->begin()) continue;
            breaks.append(target);
            lastPage = first;
        }
        if (breaks.isEmpty()) break;
        document->setLayoutEnabled(false);
        for (const auto &b : std::as_const(breaks)) {
            auto format = b.blockFormat();
            format.setPageBreakPolicy(format.pageBreakPolicy() | QTextFormat::PageBreak_AlwaysBefore);
            QTextCursor(b).setBlockFormat(format);
        }
        document->setLayoutEnabled(true);
    }
}
} // namespace mread::flow
