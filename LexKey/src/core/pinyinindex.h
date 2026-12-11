#pragma once

#include <QString>

namespace PinyinIndex {

// Returns searchable aliases: spaced pinyin, compact pinyin, compact initials and spaced initials.
// Uses the most-common reading in the bundled 8,105-character table; polyphonic overrides
// should be supplied through each phrase's user-maintained search alias.
QString searchAliases(const QString &text);

} // namespace PinyinIndex
