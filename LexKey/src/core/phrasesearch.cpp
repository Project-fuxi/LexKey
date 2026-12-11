#include "core/phrasesearch.h"

#include <QRegularExpression>
#include <QVector>

#include <algorithm>
#include <array>
#include <QStringView>

namespace PhraseSearch {
namespace {

const int kFieldWeights[] = {540, 470, 360, 220, 170, 500}; // manual alias, remark, body, group, hotkey, auto pinyin

QStringList termsOf(const QString &query) {
    QStringList terms;
    const QString normalized = query.toCaseFolded().simplified();
    for (const QString &term : normalized.split(
             QRegularExpression(QStringLiteral("[\\s,，;；、|]+")),
             Qt::SkipEmptyParts)) {
        if (!term.isEmpty() && !terms.contains(term)) terms.append(term);
    }
    return terms;
}

int literalScore(const QString &field, const QString &term, int weight) {
    const int at = field.indexOf(term, 0, Qt::CaseInsensitive);
    if (at < 0) return 0;
    int score = weight + 90;
    if (at == 0) score += 55;
    else score += qMax(0, 24 - at / 2);
    if (field.size() == term.size()) score += 140;
    return score;
}

int editDistance(QStringView a, QStringView b, int stopAfter) {
    if (qAbs(a.size() - b.size()) > stopAfter || b.size()>18) return stopAfter + 1;
    std::array<int,19> previous{}, current{};
    for (int j = 0; j <= b.size(); ++j) previous[j] = j;
    for (int i = 1; i <= a.size(); ++i) {
        current[0] = i;
        int rowBest = current[0];
        for (int j = 1; j <= b.size(); ++j) {
            const int cost = a.at(i - 1) == b.at(j - 1) ? 0 : 1;
            current[j] = qMin(qMin(previous[j] + 1, current[j - 1] + 1),
                              previous[j - 1] + cost);
            rowBest = qMin(rowBest, current[j]);
        }
        if (rowBest > stopAfter) return stopAfter + 1;
        previous.swap(current);
    }
    return previous[b.size()];
}

int fuzzyScore(const QString &field, const QString &term, int weight) {
    // Keep fuzzy matching predictable and cheap. Short queries need exact matches;
    // longer queries allow one or two edits inside a word-like window.
    if (term.size() < 3 || term.size() > 16 || field.size() > 1800) return 0;
    const int maxDistance = term.size() < 6 ? 1 : 2;
    int best = 0;
    int candidates = 0;

    for (int start = 0; start < field.size() && candidates < 24; ++start) {
        if (field.at(start) != term.at(0)) continue;
        ++candidates;
        const int minLength = qMax(1, term.size() - maxDistance);
        const int maxLength = qMin(field.size() - start, term.size() + maxDistance);
        for (int length = minLength; length <= maxLength; ++length) {
            const int distance = editDistance(QStringView(term), QStringView(field).mid(start, length), maxDistance);
            if (distance > maxDistance) continue;
            int score = weight / 2 + (maxDistance - distance) * 18;
            score += start == 0 ? 24 : qMax(0, 10 - start / 20);
            best = qMax(best, score);
        }
    }
    return best;
}

} // namespace

QStringList queryTerms(const QString &query) { return termsOf(query); }

Match rank(const QString &query, const QStringList &fields) {
    return rankTerms(queryTerms(query),fields);
}

Match rankTerms(const QStringList &terms, const QStringList &fields) {
    if (terms.isEmpty()) return {};
    const int count=qMin(int(fields.size()),int(sizeof(kFieldWeights)/sizeof(kFieldWeights[0])));
    QStringList folded;
    folded.reserve(count);
    for(int i=0;i<count;++i)folded.append(fields.at(i).toCaseFolded());
    Match result;
    for (const QString &term : terms) {
        int best = 0;
        unsigned winning=0;
        auto consider=[&](int i,int score){
            if(score>best){best=score;winning=1u<<i;}
            else if(score>0&&score==best)winning|=1u<<i;
        };
        // Literal matches always outrank fuzzy matches, even in low-weight fields.
        for(int i=0;i<count;++i)consider(i,literalScore(folded.at(i),term,kFieldWeights[i]));
        if(!best){
            for(int i=0;i<count;++i)consider(i,fuzzyScore(folded.at(i),term,kFieldWeights[i]));
            if(!best)return {};
            ++result.fuzzyTerms;
        }
        result.fieldMask|=winning;
        ++result.matchedTerms;
        result.score += best;
    }
    // Prefer a single coherent phrase over unrelated low-quality hits that happen to match tokens.
    if (terms.size() > 1) result.score += 30 * result.matchedTerms;
    return result;
}

QList<QPair<int,int>> literalRanges(const QString &text, const QStringList &terms, int limit) {
    QList<QPair<int,int>> spans;
    if(limit<=0)return spans;
    for(const auto &term:terms){
        if(term.isEmpty())continue;
        int from=0;
        for(int n=0;n<limit;++n){
            const auto at=text.indexOf(term,from,Qt::CaseInsensitive);
            if(at<0)break;
            spans.append({int(at),int(term.size())});
            from=int(at+term.size());
        }
    }
    std::sort(spans.begin(),spans.end(),[](const auto &a,const auto &b){
        return a.first==b.first?a.second>b.second:a.first<b.first;
    });
    QList<QPair<int,int>> merged;
    for(const auto &span:spans){
        if(!merged.isEmpty()&&span.first<merged.last().first+merged.last().second){
            auto &last=merged.last();
            last.second=qMax(last.first+last.second,span.first+span.second)-last.first;
        }else if(merged.size()<limit)merged.append(span);
        else break;
    }
    return merged;
}

QString snippet(const QString &body, const QStringList &terms, int budget) {
    if(body.isEmpty()||budget<=0)return {};
    const auto spans=literalRanges(body,terms,1);
    const int size=int(body.size());
    const int at=spans.isEmpty()?0:spans.first().first;
    int start=qMax(0,at-budget/5);
    if(start>0&&body.at(start).isLowSurrogate())--start;
    int end=qMin(size,start+budget);
    if(end<size&&end>start&&body.at(end-1).isHighSurrogate())--end;
    QString result=body.mid(start,end-start).simplified();
    if(start>0)result.prepend(QChar(0x2026));
    if(end<size)result.append(QChar(0x2026));
    return result;
}

} // namespace PhraseSearch
