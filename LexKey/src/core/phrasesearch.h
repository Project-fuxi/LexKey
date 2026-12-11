#pragma once

#include <QString>
#include <QStringList>
#include <QList>
#include <QPair>

namespace PhraseSearch {

struct Match {
    int score = 0;
    int matchedTerms = 0;
    int fuzzyTerms = 0;
    unsigned fieldMask = 0; // winning fields for each matched term

    bool found() const { return score > 0; }
};

// All terms must match. The fields passed by the caller are scored by their configured weights.
// User-maintained aliases outrank generated pinyin; Chinese text fields remain independently searchable.
QStringList queryTerms(const QString &query);
Match rankTerms(const QStringList &terms, const QStringList &fields);
Match rank(const QString &query, const QStringList &fields);
// Literal UTF-16 ranges in original text, bounded for UI previews.
QList<QPair<int,int>> literalRanges(const QString &text, const QStringList &terms, int limit=64);
// Compact excerpt around a literal match, otherwise the beginning.
QString snippet(const QString &body, const QStringList &terms, int budget=64);

} // namespace PhraseSearch
