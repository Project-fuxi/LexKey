#include "core/backup.h"

#include "core/files.h"
#include "core/groupmodel.h"
#include "core/phrase.h"
#include "core/settings.h"
#include "core/version.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QVector>
#include <QtMath>

#include <climits>

#include <windows.h>

namespace {

const char *const kBeginMarker = "------------------- QUICKSAY BACKUP BEGIN -------------------";
const char *const kEndMarker = "-------------------- QUICKSAY BACKUP END --------------------";
const char *const kHeaderSeparator = "----------------------------------------------------------------";
const char *const kExportedAtPrefix = "- EXPORTED AT:       ";
const char *const kFormatVersionPrefix = "- FORMAT VERSION:    ";
const char *const kAppVersionPrefix = "- QUICKSAY VERSION:  ";
const char *const kChecksumPrefix = "- SHA256:            ";

// 2.1.0 以前导出的备份：设置是老键名，分组（"groups"，分组名在 "tab"）和短语（"phrases"）是两个数组
const char *const kLegacyFormatVersion = "1.0.0";

bool validateSettings(const QJsonObject &settings, QString &error) {
    using namespace SettingsKey;
    auto integerInRange = [&settings](const char *key, int minimum, int maximum) {
        const QJsonValue value = settings.value(key);
        if (!value.isDouble()) return false;
        const double number = value.toDouble();
        return qIsFinite(number) && number == qFloor(number) && number >= minimum && number <= maximum;
    };

    const char *boolKeys[] = {AlwaysOnTop, BadgeTopLeft, BadgeKeyPassthrough, EnterKeyPassthrough, ArrowKeyPassthrough, BadgeKeyCtrl, EnterKeyCtrl, ArrowKeyCtrl, AutoStart, RunAsAdmin, Pinned, GroupPanelAlwaysVisible, GroupPanelHoverSwitch, SelectFirstOnGroupSwitch, SearchOnSummon, StopOutputOnSwitch, EnhancedHotkey};
    for (const char *key : boolKeys) {
        if (!settings.value(key).isBool()) {
            error = QString("设置字段 %1 无效").arg(key);
            return false;
        }
    }

    const QJsonValue hotkey = settings.value(Hotkey);
    const QJsonValue captureHotkey = settings.value(CaptureHotkey);
    if (!captureHotkey.isString() || captureHotkey.toString().size() > 128) {
        error = QString("设置字段 %1 无效").arg(CaptureHotkey);
        return false;
    }
    if (!hotkey.isString() || hotkey.toString().isEmpty() || hotkey.toString().size() > 128 ||
        !integerInRange(MainWidth, 250, 2000) || !integerInRange(MainHeight, 250, 2000) ||
        !integerInRange(DefaultItemHeight, 10, 100) || !integerInRange(ItemPaddingHorizontal, 0, 100) ||
        !integerInRange(ItemPaddingVertical, 0, 100) || !integerInRange(ScrollStep, 1, 100) || !integerInRange(OutputDelay, 0, 2000) ||
        !integerInRange(GroupPanelDelay, 0, 5000) || !integerInRange(ScrollSafePixels, 0, 1000) ||
        !integerInRange(GroupPanelSafePixels, 0, 1000) ||
        !integerInRange(ToolTipDelay, 0, 5000)) {
        error = "备份中的基础设置无效";
        return false;
    }

    for (WindowSlot slot : {WindowSlot::Main, WindowSlot::Settings, WindowSlot::AddPhrase, WindowSlot::EditPhrase}) {
        const QString prefix = Settings::windowKeyPrefix(slot);
        for (const QString &key : {prefix + "_x", prefix + "_y"}) {
            if (!integerInRange(key.toLatin1().constData(), INT_MIN, INT_MAX)) {
                error = QString("窗口坐标字段 %1 无效").arg(key);
                return false;
            }
        }
    }
    return true;
}

bool validatePhrases(const QJsonArray &phrases, int &total, QString &error) {
    total += phrases.size();
    if (total > 100000) {
        error = "备份中的短语数量过多";
        return false;
    }
    for (const QJsonValue &value : phrases) {
        if (!value.isObject()) {
            error = "备份中存在无效短语";
            return false;
        }
        const QJsonObject phrase = value.toObject();
        if (!phrase.value("text").isString() || !phrase.value("remark").isString() || !phrase.value("hotkey").isString() || phrase.value("hotkey").toString().size() > 128) {
            error = "备份中的短语字段无效";
            return false;
        }
    }
    return true;
}

bool validateGroups(const QJsonArray &groups, QString &error) {
    if (groups.isEmpty() || groups.size() > 10000) {
        error = "备份中的分组数量无效";
        return false;
    }
    QSet<QString> names;
    int totalPhrases = 0;
    for (const QJsonValue &value : groups) {
        if (!value.isObject()) {
            error = "备份中存在无效分组";
            return false;
        }
        const QJsonObject group = value.toObject();
        const QString name = group.value("group").toString();
        const double itemHeight = group.value("item_height").toDouble(-1);
        const double columns = group.value("columns").toDouble(-1);
        if (!group.value("group").isString() || name.isEmpty() || names.contains(name) ||
            !group.value("item_height").isDouble() || itemHeight != qFloor(itemHeight) || itemHeight < 10 || itemHeight > 100 ||
            !group.value("columns").isDouble() || columns != qFloor(columns) || columns < 1 || columns > 10 || !group.value("phrases").isArray()) {
            error = "备份中的分组名称或分组设置无效";
            return false;
        }
        if (!validatePhrases(group.value("phrases").toArray(), totalPhrases, error)) return false;
        names.insert(name);
    }
    return true;
}

} // namespace

namespace Backup {

QByteArray create(const QListWidget &phrases, const GroupModel &groups) {
    // 元数据里固定记 UTC 时间，显示给用户时再转本地时间
    const QString exportedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QJsonObject root;
    root["format_version"] = kBackupFormatVersion;
    root["quicksay_version"] = kAppVersion;
    root["exported_at"] = exportedAt;
    root["settings"] = Settings::json();
    root["groups"] = PhraseStore::toJson(phrases, groups);

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    const QByteArray checksum = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
    const QByteArray base64 = payload.toBase64();
    QByteArray wrapped;
    for (int i = 0; i < base64.size(); i += 64) {
        wrapped += base64.mid(i, 64);
        wrapped += '\n';
    }
    if (!wrapped.isEmpty()) wrapped.chop(1);

    QByteArray result;
    result += QByteArray(kBeginMarker) + "\n";
    result += kExportedAtPrefix + exportedAt.toUtf8() + "\n";
    result += kFormatVersionPrefix + kBackupFormatVersion.toUtf8() + "\n";
    result += kAppVersionPrefix + kAppVersion.toUtf8() + "\n";
    result += kChecksumPrefix + checksum + "\n";
    result += QByteArray(kHeaderSeparator) + "\n";
    result += wrapped + "\n";
    result += kEndMarker;
    return result;
}

bool parse(const QByteArray &fileData, Data &backup, QString &error) {
    if (fileData.isEmpty() || fileData.size() > 64 * 1024 * 1024) {
        error = "文件为空或超过64 MB";
        return false;
    }
    for (char ch : fileData) {
        if (static_cast<unsigned char>(ch) > 127) {
            error = "文件包含无效字符"; // 合法文件只有 ASCII 文件头和 Base64 正文
            return false;
        }
    }

    QString text = QString::fromLatin1(fileData);
    text.replace("\r\n", "\n");
    if (text.contains('\r')) {
        error = "文件换行格式无效";
        return false;
    }
    QStringList lines = text.split('\n');
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast(); // 允许编辑器在末尾补换行
    if (lines.size() < 8 || lines.first() != kBeginMarker || lines.last() != kEndMarker) {
        error = "文件头或结束标记无效";
        return false;
    }
    if (lines.value(5) != kHeaderSeparator) {
        error = "文件头分隔线无效";
        return false;
    }
    auto headerValue = [&lines](int index, const QString &prefix, QString &value) {
        const QString line = lines.value(index);
        if (!line.startsWith(prefix)) return false;
        value = line.mid(prefix.size());
        return !value.isEmpty();
    };
    QString exportedAtText, formatVersion, appVersion, checksumText;
    if (!headerValue(1, kExportedAtPrefix, exportedAtText) ||
        !headerValue(2, kFormatVersionPrefix, formatVersion) ||
        !headerValue(3, kAppVersionPrefix, appVersion) ||
        !headerValue(4, kChecksumPrefix, checksumText)) {
        error = "文件头元数据无效";
        return false;
    }
    const bool legacyFormat = formatVersion == kLegacyFormatVersion;
    if (formatVersion != kBackupFormatVersion && !legacyFormat) {
        error = QString("不支持的备份格式版本：%1").arg(formatVersion);
        return false;
    }
    if (!QRegularExpression("^[A-Za-z0-9._+\\-]{1,40}$").match(appVersion).hasMatch() ||
        !QRegularExpression("^[0-9a-f]{64}$").match(checksumText).hasMatch()) {
        error = "版本号或完整性校验值无效";
        return false;
    }
    const QDateTime exportedAt = QDateTime::fromString(exportedAtText, Qt::ISODateWithMs);
    if (!exportedAt.isValid() || !exportedAtText.endsWith('Z')) {
        error = "UTC导出时间无效";
        return false;
    }

    QString base64Text;
    const QRegularExpression base64Line("^[A-Za-z0-9+/]+={0,2}$");
    for (int i = 6; i < lines.size() - 1; ++i) {
        if (lines[i].isEmpty() || lines[i].size() > 64 || !base64Line.match(lines[i]).hasMatch()) {
            error = "备份正文格式无效";
            return false;
        }
        base64Text += lines[i];
    }
    if (base64Text.isEmpty() || base64Text.size() % 4 != 0) {
        error = "备份正文长度无效";
        return false;
    }
    const QByteArray payload = QByteArray::fromBase64(base64Text.toLatin1());
    if (payload.toBase64() != base64Text.toLatin1()) {
        error = "备份正文Base64编码无效";
        return false;
    }
    if (QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex()) != checksumText) {
        error = "文件完整性校验失败，文件可能已损坏";
        return false;
    }

    QJsonParseError jsonError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &jsonError);
    if (jsonError.error != QJsonParseError::NoError || !document.isObject()) {
        error = "备份正文不是有效的JSON对象";
        return false;
    }
    const QJsonObject root = document.object();
    if (root.value("format_version").toString() != formatVersion || root.value("quicksay_version").toString() != appVersion || root.value("exported_at").toString() != exportedAtText ||
        !root.value("settings").isObject() || !root.value("groups").isArray() || (legacyFormat && !root.value("phrases").isArray())) {
        error = "文件头与备份正文不一致，或未找到完整数据";
        return false;
    }

    QJsonObject settings = root.value("settings").toObject();
    Settings::upgrade(settings);
    if (!validateSettings(settings, error)) return false;

    QJsonArray groups = root.value("groups").toArray();
    if (legacyFormat) groups = PhraseStore::fromLegacy(groups, root.value("phrases").toArray(), settings.value(SettingsKey::DefaultItemHeight).toInt());
    if (!validateGroups(groups, error)) return false;

    backup.settings = settings;
    backup.groups = groups;
    backup.appVersion = appVersion;
    backup.exportedAtUtc = exportedAt.toUTC();
    return true;
}

void moveWindowsOntoScreens(QJsonObject &settings) {
    QScreen *primary = QGuiApplication::primaryScreen();
    if (!primary) return;
    const int mainWidth = settings.value(SettingsKey::MainWidth).toInt();
    const int mainHeight = settings.value(SettingsKey::MainHeight).toInt();
    for (WindowSlot slot : {WindowSlot::Main, WindowSlot::Settings, WindowSlot::AddPhrase, WindowSlot::EditPhrase}) {
        const QString prefix = Settings::windowKeyPrefix(slot);
        const QString xKey = prefix + "_x";
        const QString yKey = prefix + "_y";
        // 只有主窗口用设置里的宽高，其他窗口按 500*500 判断
        const int width = slot == WindowSlot::Main ? mainWidth : 500;
        const int height = slot == WindowSlot::Main ? mainHeight : 500;
        const QRect rect(settings.value(xKey).toInt(), settings.value(yKey).toInt(), width, height);
        bool onAnyScreen = false;
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen && screen->availableGeometry().intersects(rect)) {
                onAnyScreen = true;
                break;
            }
        }
        if (onAnyScreen) continue;
        const QRect primaryRect = primary->availableGeometry();
        settings[xKey] = primaryRect.x() + (primaryRect.width() - width) / 2;
        settings[yKey] = primaryRect.y() + (primaryRect.height() - height) / 2;
    }
}

bool recoverImportTransaction(QString &error) {
    const QString journalPath = Paths::dataDir() + QStringLiteral("/.import-transaction.json");
    if (!QFileInfo::exists(journalPath)) return true;

    QFile journalFile(journalPath);
    if (!journalFile.open(QIODevice::ReadOnly) || journalFile.size() > 64 * 1024) {
        error = QStringLiteral("导入事务日志无法读取；为保护现有数据，启动已阻止。");
        return false;
    }
    const QByteArray journalBytes = journalFile.readAll();
    if (journalFile.error() != QFileDevice::NoError) {
        error = QStringLiteral("导入事务日志读取不完整；为保护现有数据，启动已阻止。");
        return false;
    }
    journalFile.close(); // Windows 不允许删除仍被本进程以读方式打开的事务日志。
    QJsonParseError parseError;
    const QJsonDocument journalDoc = QJsonDocument::fromJson(journalBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !journalDoc.isObject()) {
        error = QStringLiteral("导入事务日志损坏；请保留数据目录并进行人工恢复。");
        return false;
    }

    const QJsonObject root = journalDoc.object();
    const QString token = root.value(QStringLiteral("token")).toString();
    const QString state = root.value(QStringLiteral("state")).toString();
    const QJsonArray records = root.value(QStringLiteral("files")).toArray();
    if (root.value(QStringLiteral("schema")).toInt() != 1 ||
        !QRegularExpression(QStringLiteral("^[A-Za-z0-9-]{8,64}$")).match(token).hasMatch() ||
        (state != QStringLiteral("prepared") && state != QStringLiteral("committed")) ||
        !root.value(QStringLiteral("files")).isArray() || records.size() != 2) {
        error = QStringLiteral("导入事务日志结构无效；原文件未作修改。");
        return false;
    }

    struct Record {
        QString path;
        QString stagedPath;
        QString oldPath;
        QString newHash;
        QString oldHash;
        bool existed = false;
    };
    const QSet<QString> expectedPaths = {Paths::settingsFile(), Paths::phrasesFile()};
    QSet<QString> seenPaths;
    QVector<Record> files;
    for (const QJsonValue &value : records) {
        if (!value.isObject()) {
            error = QStringLiteral("导入事务日志包含无效文件记录。");
            return false;
        }
        const QJsonObject object = value.toObject();
        Record record;
        record.path = object.value(QStringLiteral("path")).toString();
        record.stagedPath = object.value(QStringLiteral("staged")).toString();
        record.oldPath = object.value(QStringLiteral("old")).toString();
        record.newHash = object.value(QStringLiteral("new_sha256")).toString();
        record.oldHash = object.value(QStringLiteral("old_sha256")).toString();
        record.existed = object.value(QStringLiteral("existed")).toBool(false);
        if (!object.value(QStringLiteral("existed")).isBool() ||
            !expectedPaths.contains(record.path) || seenPaths.contains(record.path) ||
            record.stagedPath != record.path + QStringLiteral(".import-new.") + token ||
            record.oldPath != record.path + QStringLiteral(".import-old.") + token ||
            !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(record.newHash).hasMatch() ||
            (record.existed && !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(record.oldHash).hasMatch()) ||
            (!record.existed && !record.oldHash.isEmpty())) {
            error = QStringLiteral("导入事务日志中的路径或校验值无效；原文件未作修改。");
            return false;
        }
        seenPaths.insert(record.path);
        files.append(record);
    }
    if (seenPaths != expectedPaths) {
        error = QStringLiteral("导入事务日志未覆盖完整数据集；原文件未作修改。");
        return false;
    }

    auto hashFile = [](const QString &path, QString &hash) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return false;
        const QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError) return false;
        hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        return true;
    };
    auto removeVerified = [&](const QString &path, const QString &expectedHash) {
        if (!QFileInfo::exists(path)) return true;
        QString actualHash;
        if (!hashFile(path, actualHash) || actualHash != expectedHash) return false;
        return QFile::remove(path);
    };

    if (state == QStringLiteral("committed")) {
        // 提交标记已持久化：新文件是正式数据，只做清理，不回滚。
        for (const Record &file : files) {
            QString actualHash;
            if (!QFileInfo::exists(file.path) || !hashFile(file.path, actualHash) || actualHash != file.newHash) {
                error = QStringLiteral("导入已提交但新数据校验失败；旧快照和事务日志已保留，请勿手动删除。");
                return false;
            }
            if (QFileInfo::exists(file.oldPath) &&
                (!file.existed || !removeVerified(file.oldPath, file.oldHash))) {
                error = QStringLiteral("导入已提交；旧快照清理失败，事务日志已保留供下次启动重试。");
                return false;
            }
            if (!removeVerified(file.stagedPath, file.newHash)) {
                error = QStringLiteral("导入已提交；临时文件清理失败，事务日志已保留供下次启动重试。");
                return false;
            }
        }
    } else {
        // 尚未提交：按旧快照逐项恢复。每一步都可重复执行，崩溃后再次启动可继续。
        for (const Record &file : files) {
            if (file.existed) {
                if (QFileInfo::exists(file.oldPath)) {
                    QString oldHash;
                    if (!hashFile(file.oldPath, oldHash) || oldHash != file.oldHash) {
                        error = QStringLiteral("导入回滚时旧快照校验失败；事务日志和全部可用文件均已保留。");
                        return false;
                    }
                    if (QFileInfo::exists(file.path) && !removeVerified(file.path, file.newHash)) {
                        error = QStringLiteral("导入回滚发现非预期数据文件；为避免覆盖外部修改，已停止恢复。");
                        return false;
                    }
                    if (!QFile::rename(file.oldPath, file.path)) {
                        error = QStringLiteral("导入回滚无法恢复旧文件；请保留事务日志和旧快照后重试。");
                        return false;
                    }
                } else {
                    QString currentHash;
                    if (!QFileInfo::exists(file.path) || !hashFile(file.path, currentHash) || currentHash != file.oldHash) {
                        error = QStringLiteral("导入回滚缺少可验证的旧文件；原始数据未被覆盖，等待人工检查。");
                        return false;
                    }
                }
            } else if (QFileInfo::exists(file.path) && !removeVerified(file.path, file.newHash)) {
                error = QStringLiteral("导入回滚发现意外创建的数据文件；为避免删除外部内容，已停止恢复。");
                return false;
            }
            if (!removeVerified(file.stagedPath, file.newHash)) {
                error = QStringLiteral("导入回滚无法清理校验不一致的临时文件；事务日志已保留。");
                return false;
            }
        }
    }

    if (!QFile::remove(journalPath)) {
        error = QStringLiteral("数据恢复已完成，但事务日志清理失败；下次启动将再次核验。");
        return false;
    }
    return true;
}

bool replaceDataFiles(const Data &backup, QString &error) {
    if (DataFile::writesBlocked(Paths::settingsFile()) || DataFile::writesBlocked(Paths::phrasesFile())) {
        error = QStringLiteral("现有数据无法安全读取或保留，请解决文件问题并重启后再恢复备份。");
        return false;
    }

    QString recoveryError;
    if (!recoverImportTransaction(recoveryError)) {
        error = QStringLiteral("发现未完成的导入事务，无法安全开始新导入：%1").arg(recoveryError);
        return false;
    }

    struct FileChange {
        QString path;
        QString stagedPath;
        QString oldPath;
        QByteArray newData;
        QString newHash;
        QString oldHash;
        bool existed = false;
    };
    const QString token = QStringLiteral("%1-%2")
        .arg(QDateTime::currentMSecsSinceEpoch())
        .arg(GetCurrentProcessId());
    auto change = [&token](const QString &path, const QByteArray &data) {
        FileChange file;
        file.path = path;
        file.stagedPath = path + QStringLiteral(".import-new.") + token;
        file.oldPath = path + QStringLiteral(".import-old.") + token;
        file.newData = data;
        file.newHash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        return file;
    };
    QVector<FileChange> files = {
        change(Paths::settingsFile(), QJsonDocument(backup.settings).toJson()),
        change(Paths::phrasesFile(), QJsonDocument(PhraseStore::fileContent(backup.groups)).toJson()),
    };
    auto cleanupStaged = [&files]() {
        for (const FileChange &file : files)
            if (QFileInfo::exists(file.stagedPath)) QFile::remove(file.stagedPath);
    };
    auto hashFile = [](const QString &path, QString &hash) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return false;
        const QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError) return false;
        hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        return true;
    };

    for (FileChange &file : files) {
        file.existed = QFileInfo::exists(file.path);
        if (file.existed && !hashFile(file.path, file.oldHash)) {
            cleanupStaged();
            error = QStringLiteral("无法读取现有数据并建立旧快照校验；未开始替换。");
            return false;
        }
        if (!file.existed) file.oldHash.clear();
        QString writeError;
        if (!DataFile::writeAtomically(file.stagedPath, file.newData, writeError)) {
            cleanupStaged();
            error = QString("无法准备新数据：%1").arg(writeError);
            return false;
        }
        QString stagedHash;
        if (!hashFile(file.stagedPath, stagedHash) || stagedHash != file.newHash) {
            cleanupStaged();
            error = QStringLiteral("新数据暂存后校验失败；现有数据未改变。");
            return false;
        }
    }

    QJsonArray records;
    for (const FileChange &file : files) {
        records.append(QJsonObject{
            {QStringLiteral("path"), file.path},
            {QStringLiteral("staged"), file.stagedPath},
            {QStringLiteral("old"), file.oldPath},
            {QStringLiteral("existed"), file.existed},
            {QStringLiteral("new_sha256"), file.newHash},
            {QStringLiteral("old_sha256"), file.oldHash}
        });
    }
    const QString journalPath = Paths::dataDir() + QStringLiteral("/.import-transaction.json");
    const QJsonObject journal{
        {QStringLiteral("schema"), 1},
        {QStringLiteral("token"), token},
        {QStringLiteral("state"), QStringLiteral("prepared")},
        {QStringLiteral("files"), records}
    };
    QString journalError;
    if (!DataFile::writeAtomically(journalPath, QJsonDocument(journal).toJson(QJsonDocument::Compact), journalError)) {
        cleanupStaged();
        error = QStringLiteral("无法持久化导入事务日志；现有数据未改变：%1").arg(journalError);
        return false;
    }

    auto rollback = [&](const QString &reason) {
        QString restoreError;
        if (recoverImportTransaction(restoreError)) {
            error = reason + QStringLiteral("；原有数据已恢复。");
        } else {
            error = reason + QStringLiteral("；自动恢复未完成：%1。请保留数据目录，不要手动删除事务文件。").arg(restoreError);
        }
        return false;
    };

    for (const FileChange &file : files) {
        if (!file.existed) continue;
        if (!QFile::rename(file.path, file.oldPath))
            return rollback(QStringLiteral("无法暂存现有数据"));
    }
    for (const FileChange &file : files) {
        if (!QFile::rename(file.stagedPath, file.path))
            return rollback(QStringLiteral("无法安装新数据"));
    }

    QJsonObject committed = journal;
    committed.insert(QStringLiteral("state"), QStringLiteral("committed"));
    if (!DataFile::writeAtomically(journalPath, QJsonDocument(committed).toJson(QJsonDocument::Compact), journalError))
        return rollback(QStringLiteral("无法写入事务提交标记"));

    // 提交后清理失败不撤销已经提交的数据；保留日志和旧快照，下次启动再次校验和清理。
    QString cleanupError;
    recoverImportTransaction(cleanupError);
    return true;
}

} // namespace Backup
