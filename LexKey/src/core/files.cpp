#include "core/files.h"

#include "core/phrase.h"
#include "core/settings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#include <windows.h>

namespace Paths {

QString executable() {
    wchar_t buffer[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return QString::fromWCharArray(buffer);
}

QString appDir() {
    if (QCoreApplication::instance()) return QCoreApplication::applicationDirPath();
    return QFileInfo(executable()).absolutePath();
}

namespace { QString selectedProfile; }
bool selectDataDir(const QString &directory) {
    if(directory.isEmpty()){selectedProfile.clear();return true;}
    const QFileInfo info(directory);
    if(!info.isAbsolute()||!info.isDir()||info.canonicalFilePath().isEmpty())return false;
    selectedProfile=info.canonicalFilePath();return true;
}
QString dataDir() {
    return selectedProfile.isEmpty()?appDir()+"/data":selectedProfile;
}

QString settingsFile() {
    return dataDir() + "/settings.json";
}

QString phrasesFile() {
    return dataDir() + "/phrases.json";
}

QString icon(const QString &fileName) {
    return ":/icons/" + fileName;
}

} // namespace Paths

namespace {
QSet<QString> blockedWrites;
QString writeKey(const QString &path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toCaseFolded(); }

// Missing files can be initialized; unreadable files cannot.
bool readDocument(const QString &path, QJsonDocument &doc, bool wantArray) {
    QFile file(path);
    if (!file.exists()) return false;
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        blockedWrites.insert(writeKey(path));
        return false;
    }
    const auto bytes = file.readAll();
    const bool readOk = file.error() == QFileDevice::NoError;
    file.close();
    if (!readOk) {
        blockedWrites.insert(writeKey(path));
        return false;
    }
    doc = QJsonDocument::fromJson(bytes);
    if (wantArray ? doc.isArray() : doc.isObject()) return true;
    DataFile::setAsideBroken(path);
    return false;
}

} // namespace

namespace DataFile {

void migrateLegacyFiles() {
    if(Paths::dataDir()!=Paths::appDir()+"/data")return;
    const QString oldSettings = Paths::appDir() + "/config.json";
    const QString oldPhrases = Paths::appDir() + "/data.json";
    const QString oldGroups = Paths::appDir() + "/tab.json";
    if (!QFile::exists(oldSettings) && !QFile::exists(oldPhrases) && !QFile::exists(oldGroups)) return;

    QJsonObject settings;
    if (!QFile::exists(Paths::settingsFile()) && readObject(oldSettings, settings)) {
        Settings::upgrade(settings);
        if (!writeJson(Paths::settingsFile(), QJsonDocument(settings))) return;
    }
    if (writesBlocked(oldSettings)) {
        blockedWrites.insert(writeKey(Paths::settingsFile()));
        return;
    }
    if (!QFile::exists(Paths::phrasesFile())) {
        QJsonArray groups, phrases;
        const bool hasGroups = readArray(oldGroups, groups);
        const bool hasPhrases = readArray(oldPhrases, phrases);
        if (writesBlocked(oldGroups) || writesBlocked(oldPhrases)) {
            blockedWrites.insert(writeKey(Paths::phrasesFile()));
            return;
        }
        // 两个都没读到（不存在或已当成损坏文件挪开）就不写，留给 PhraseStore::load 写默认内容
        if (hasGroups || hasPhrases) {
            const QJsonArray merged = PhraseStore::fromLegacy(groups, phrases, settings.value(SettingsKey::DefaultItemHeight).toInt(40));
            if (!writeJson(Paths::phrasesFile(), QJsonDocument(PhraseStore::fileContent(merged)))) return;
        }
    }
    QFile::remove(oldSettings);
    QFile::remove(oldPhrases);
    QFile::remove(oldGroups);
}

void setAsideBroken(const QString &path) {
    if (!QFile::rename(path, QString("%1.broken.%2").arg(path).arg(QDateTime::currentMSecsSinceEpoch())))
        blockedWrites.insert(writeKey(path));
}

bool writesBlocked(const QString &path) {
    return blockedWrites.contains(writeKey(path));
}

bool readObject(const QString &path, QJsonObject &out) {
    QJsonDocument doc;
    if (!readDocument(path, doc, false)) return false;
    out = doc.object();
    return true;
}

bool readArray(const QString &path, QJsonArray &out) {
    QJsonDocument doc;
    if (!readDocument(path, doc, true)) return false;
    out = doc.array();
    return true;
}

bool safeExportDestination(const QString &path, QString &error) {
    error.clear();
    const QFileInfo target(path);
    const QString name=target.fileName();
    const QString parent=QFileInfo(target.absolutePath()).canonicalFilePath();
    const QFileInfo profileInfo(Paths::dataDir());
    const QString profile=profileInfo.exists()?profileInfo.canonicalFilePath():QDir::cleanPath(profileInfo.absoluteFilePath());
    if(!target.isAbsolute()||parent.isEmpty()||profile.isEmpty()||name.isEmpty()||
       name.contains(QLatin1Char(':'))||name.endsWith(QLatin1Char('.'))||name.endsWith(QLatin1Char(' '))||target.isSymLink()||target.isDir()){
        error=QStringLiteral("无法验证导出路径，或目标为链接、目录或无效文件名。");return false;
    }
    const QString dest=QDir::cleanPath(parent+"/"+name);
    const QString canonical=target.canonicalFilePath();
    const auto inside=[&](const QString &p){
        const QString prefix=profile.endsWith('/')?profile:profile+"/";
        return p.compare(profile,Qt::CaseInsensitive)==0||p.startsWith(prefix,Qt::CaseInsensitive);
    };
    if(inside(dest)||(!canonical.isEmpty()&&inside(canonical))){
        error=QStringLiteral("请选择当前数据目录之外的导出位置。");return false;
    }
    // Refuse file reparse points, including non-Qt-recognized types.
    const QString native=QDir::toNativeSeparators(dest);
    const DWORD attrs=GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if(attrs!=INVALID_FILE_ATTRIBUTES&&(attrs&FILE_ATTRIBUTE_REPARSE_POINT)){
        error=QStringLiteral("导出目标为重解析点，已拒绝写入。");return false;
    }
    return true;
}

bool writeAtomically(const QString &path, const QByteArray &data, QString &error, bool textMode) {
    if (writesBlocked(path)) {
        error = QStringLiteral("现有数据无法安全读取或保留；请解决文件错误后重启语钥。");
        return false;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(textMode ? QIODevice::WriteOnly | QIODevice::Text : QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    if (file.write(data) != data.size()) {
        error = file.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

bool writeJson(const QString &path, const QJsonDocument &doc) {
    QString error;
    return writeAtomically(path, doc.toJson(), error, true); // 和以前一样按文本模式写（CRLF）
}

} // namespace DataFile
