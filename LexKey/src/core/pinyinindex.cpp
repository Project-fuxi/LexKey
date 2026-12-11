#include "core/pinyinindex.h"

#include <QCache>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>

namespace PinyinIndex {
namespace {

QHash<uint, QString> loadReadings() {
    QHash<uint, QString> result;
    QFile file(QStringLiteral(":/data/pinyin/kMandarin_8105.txt"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return result;

    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    const QRegularExpression entry(
        QStringLiteral("^\\s*U\\+([0-9A-Fa-f]{4,6})\\s*:\\s*([^\\s,]+)"));

    while (!stream.atEnd()) {
        const auto match = entry.match(stream.readLine());
        if (!match.hasMatch()) continue;

        bool ok = false;
        const uint codepoint = match.captured(1).toUInt(&ok, 16);
        if (!ok) continue;

        QString syllable = match.captured(2).toLower();
        syllable.replace(QStringLiteral("u:"), QStringLiteral("v"));
        syllable.replace(QChar(0x00FC), QChar(u'v'));
        syllable = syllable.normalized(QString::NormalizationForm_D);

        QString plain;
        plain.reserve(syllable.size());
        for (const QChar ch : syllable) {
            const ushort value = ch.unicode();
            if (value >= 0x0300 && value <= 0x036F) continue; // tone marks
            if (value >= u'a' && value <= u'z') plain.append(ch);
        }
        if (!plain.isEmpty()) result.insert(codepoint, plain);
    }
    return result;
}

const QHash<uint, QString> &readings() {
    static const QHash<uint, QString> value = loadReadings();
    return value;
}

QCache<QString, QString> &aliasCache() {
    static QCache<QString, QString> cache(4096);
    return cache;
}

QMutex &aliasCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QString buildAliases(const QString &text) {
    const auto &table = readings();
    QStringList syllables;
    QStringList initials;

    for (const uint codepoint : text.toUcs4()) {
        const auto it = table.constFind(codepoint);
        if (it == table.cend()) continue;
        syllables.append(it.value());
        initials.append(it.value().left(1));
    }

    if (syllables.isEmpty()) return {};

    const QString fullSpaced = syllables.join(QLatin1Char(' '));
    const QString fullCompact = syllables.join(QString());
    const QString initialsCompact = initials.join(QString());
    const QString initialsSpaced = initials.join(QLatin1Char(' '));
    return QStringList{fullSpaced, fullCompact, initialsCompact, initialsSpaced}
        .join(QLatin1Char(' '));
}

} // namespace

QString searchAliases(const QString &text) {
    if (text.isEmpty()) return {};

    {
        QMutexLocker<QMutex> locker(&aliasCacheMutex());
        if (const auto *cached = aliasCache().object(text)) return *cached;
    }

    const QString aliases = buildAliases(text);
    {
        QMutexLocker<QMutex> locker(&aliasCacheMutex());
        aliasCache().insert(text, new QString(aliases));
    }
    return aliases;
}

} // namespace PinyinIndex
