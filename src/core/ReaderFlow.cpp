#include "ReaderEngine.h"
#include "ReaderDocument_p.h"
#include "PublicationFlow.h"
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <cmath>

namespace mread {
namespace {
// A chapter with very few paragraph breaks can contain one enormous block.
// Prefer a full sentence, then a word, then a grapheme. Keep joiners, emoji
// sequences and combining marks attached to the characters they belong to.
int naturalBreak(const QString &text, int target)
{
    static const QString stops = QStringLiteral("。！？；…」』.!?;\n");
    const int first = qMax(0, target - 1536);
    const auto sample = QStringView(text).mid(first, target + 48 - first);
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, sample);
    boundary.setPosition(target - first);
    int fallback = -1, word = -1;
    for (int p = int(boundary.toPreviousBoundary()); p > 0; p = int(boundary.toPreviousBoundary())) {
        const auto left = sample.at(p - 1), right = sample.at(p);
        if (right == QChar(0x2060) || left == QChar(0x2060) || left == QChar(0x202f) || right == QChar(0x202f)) continue;
        if (fallback < 0) fallback = first + p;
        if (left.isSpace() && word < 0) word = first + p;
        if (stops.contains(left)) return first + p;
    }
    return word > 0 ? word : (fallback > 0 ? fallback : target - int(text.at(target).isLowSurrogate()));
}
} // namespace

bool ReaderEngine::splitChapter(int chapter, BookTextDocument *doc)
{
    // Fragments share one projection. No synthetic chapter numbers, offsets
    // or table continuations are ever exposed to the library or the user.
    const int end = doc->characterCount() - 1;
    if (end < 48000 || m_book->chapters.at(chapter).fileOffset >= 0) return false;
    auto &parts = m_fragments[chapter];
    if (!parts.isEmpty() && parts.last().end == end) return true;
    parts.clear();
    auto &blocks = m_blockPages[chapter];
    blocks.clear();
    blocks.reserve(doc->blockCount());
    for (auto b = doc->begin(); b.isValid(); b = b.next()) blocks.append(b.position());

    const qreal perPage = qMax(32., std::floor(m_contentW / (m_fontSize * .85)) *
                                      std::floor(m_contentH / (m_fontSize * m_lineHeight)) * .86);
    const int budget = qBound(8192, int(perPage * 12), 20480);
    int begin = 0;
    QString raw;
    while (begin < end) {
        int stop = end, next = end;
        if (end - begin > budget + 2048) {
            const int goal = begin + budget;
            auto cut = doc->findBlock(goal);
            // Keep a heading with its first paragraph. Do not cut an
            // ordered list in half and restart its numbering.
            if (cut.textList()) {
                auto list = cut.textList();
                while (cut.previous().isValid() && cut.previous().textList() == list) cut = cut.previous();
                if (cut.position() <= begin + budget / 3) {
                    while (cut.isValid() && cut.textList() == list) cut = cut.next();
                }
            }
            for (int i = 0; i < 6 && cut.isValid() && cut.previous().isValid(); ++i) {
                const auto prev = cut.previous().blockFormat();
                const auto here = cut.blockFormat();
                if (!prev.headingLevel() && !(flow::rule(prev) & flow::KeepNext) && !(flow::rule(here) & flow::KeepPrevious)) break;
                if (here.pageBreakPolicy().testFlag(QTextFormat::PageBreak_AlwaysBefore)) break;
                cut = cut.previous();
            }
            if (cut.isValid() && cut.position() > begin + budget / 3) {
                next = cut.position();
                stop = next - 1;
            } else if (cut.isValid() && !doc->findBlock(goal).textList()) {
                if (raw.isEmpty()) raw = doc->toRawText();
                stop = next = naturalBreak(raw, goal);
            }
        }
        FlowFragment part;
        part.begin = begin;
        part.end = stop;
        const int estimate = qMax(1, qCeil((stop - begin) / perPage));
        part.starts.reserve(estimate);
        for (int p = 0; p < estimate; ++p) part.starts.append(int(qint64(stop - begin) * p / estimate));
        parts.append(std::move(part));
        begin = next;
    }
    if (parts.size() < 2) {
        parts.clear();
        return false;
    }
    indexFragments(chapter);
    return true;
}

void ReaderEngine::indexFragments(int chapter)
{
    auto &starts = m_pageStarts[chapter];
    const bool pin = chapter == m_currentChapter && m_totalPages > 0 && !starts.isEmpty() && !m_chapterStart.isEmpty();
    const int local = pin ? m_currentPage - chapterStart(chapter) : -1;
    const int caret = starts.value(local, -1);
    starts.clear();
    bool done = true;
    for (auto &part : m_fragments[chapter]) {
        part.page = int(starts.size());
        for (int pos : std::as_const(part.starts)) starts.append(part.begin + pos);
        done &= part.measured;
    }
    m_chapterPages[chapter] = int(starts.size());
    m_measured[chapter] = done;
    // Earlier fragments can acquire or lose pages in the background. Preserve
    // the original first visible character, not the changing page number.
    if (pin && caret >= 0) m_currentPage = chapterStart(chapter) + pageForPosition(chapter, caret);
}

bool ReaderEngine::measureFragment(int chapter, int fragment, bool keep)
{
    auto &part = m_fragments[chapter][fragment];
    auto *source = m_docs.at(chapter).get();
    if (source->fragments.contains(fragment) || (part.measured && !keep)) return false;
    auto page = std::make_unique<BookTextDocument>(&m_book->resources);
    page->setUndoRedoEnabled(false);
    page->setLayoutEnabled(false);
    page->setDocumentMargin(0);
    page->setDefaultFont(baseFont());
    QTextCursor range(source);
    range.setPosition(part.begin);
    const auto first = range.block();
    range.setPosition(part.end, QTextCursor::KeepAnchor);
    QTextCursor cursor(page.get());
    cursor.insertFragment(QTextDocumentFragment(range));
    cursor.movePosition(QTextCursor::Start);
    auto format = first.blockFormat();
    if (part.begin > first.position()) {
        format.setTextIndent(0);
        format.setTopMargin(0);
    }
    // A break before the first block is already provided by this fragment.
    format.setPageBreakPolicy(format.pageBreakPolicy() & ~QTextFormat::PageBreak_AlwaysBefore);
    if (!first.textList()) cursor.setBlockFormat(format);
    if (source->typesetter) {
        page->typesetter = source->typesetter;
        page->documentLayout()->registerHandler(InlineTypesetter::Type, page->typesetter);
    }
    QVector<int> starts, blocks;
    QVector<QPair<int, int>> runs;
    measureDocument(chapter, page.get(), starts, blocks, runs, true);
    const bool changed = !part.measured || part.starts != starts;
    part.measured = true;
    part.starts = std::move(starts);
    if (keep) source->fragments.emplace(fragment, std::move(page));
    if (changed) indexFragments(chapter);
    return changed;
}

bool ReaderEngine::ensureFragments(int chapter, int localPage)
{
    const auto &parts = m_fragments.at(chapter);
    if (parts.isEmpty()) return false;
    const auto at = std::upper_bound(parts.cbegin(), parts.cend(), localPage,
                                     [](int page, const FlowFragment &p) { return page < p.page; });
    const auto center = qMax(0, int(at - parts.cbegin()) - 1);
    const int caret = m_pageStarts.at(chapter).value(localPage, parts.at(center).end);
    bool changed = measureFragment(chapter, center, true);
    const auto within = qMax(0, pageForPosition(chapter, caret) - parts.at(center).page);
    // Keep a spread and enough neighbours for smooth scrolling across cuts.
    int first = center, last = center;
    int before = within, after = qMax(0, int(parts.at(center).starts.size()) - within - 1);
    while (before < 3 && first > 0) {
        changed |= measureFragment(chapter, --first, true);
        before += int(parts.at(first).starts.size());
    }
    while (after < 5 && last + 1 < parts.size()) {
        changed |= measureFragment(chapter, ++last, true);
        after += int(parts.at(last).starts.size());
    }
    auto &visible = m_docs[chapter]->fragments;
    std::erase_if(visible, [first, last](const auto &entry) {
        return entry.first < first - 1 || entry.first > last + 1;
    });
    return changed;
}

BookTextDocument *ReaderEngine::pageDocument(int chapter, int &localPage, int &offset) const
{
    auto *doc = m_docs.at(chapter).get();
    const auto &parts = m_fragments.at(chapter);
    if (!doc || parts.isEmpty()) return doc;
    const auto after = std::upper_bound(parts.cbegin(), parts.cend(), localPage,
                                        [](int page, const FlowFragment &p) { return page < p.page; });
    if (after == parts.cbegin()) return nullptr;
    const int index = int(after - parts.cbegin()) - 1;
    const auto it = doc->fragments.find(index);
    if (it == doc->fragments.end()) return nullptr;
    localPage -= parts.at(index).page;
    offset = parts.at(index).begin;
    return it->second.get();
}
} // namespace mread
