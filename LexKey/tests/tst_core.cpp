#include <QScreen>
#include "core/backup.h"
#include "core/files.h"
#include "core/groupmodel.h"
#include "core/phrase.h"
#include "core/phrasesearch.h"
#include "core/pinyinindex.h"
#include "core/settings.h"
#include "core/version.h"
#include "output/outputparser.h"
#include "output/clipboardsnapshot.h"
#include "output/outputtarget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>

#include <windows.h>

class CoreTest : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir tempDir_;
    QString imagePath_;

    static QVector<OutputAction> parse(const QString &text) {
        return parseOutputActions(text);
    }

    // 2.1.0 以前放在 exe 旁边的数据文件
    static QString legacyFile(const QString &name) {
        return QCoreApplication::applicationDirPath() + "/" + name;
    }

    static void writeFile(const QString &path, const QByteArray &content) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    static QJsonObject readObject(const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return QJsonObject();
        return QJsonDocument::fromJson(file.readAll()).object();
    }

    static void removeDataFiles() {
        QFile::remove(Paths::settingsFile());
        QFile::remove(Paths::phrasesFile());
    }

    static QStringList texts(const QListWidget &list) {
        QStringList result;
        for (int i = 0; i < list.count(); ++i)
            result << PhraseItem::text(list.item(i)) + "@" + PhraseItem::group(list.item(i));
        return result;
    }

    // 把 Backup::create 出来的文件换成另一份正文（文件头固定 6 行：开始标记、导出时间、格式版本、程序版本、校验和、分隔线）
    static QByteArray rewrapBackup(const QByteArray &file, QJsonObject root, const QString &formatVersion) {
        QList<QByteArray> lines = file.split('\n');
        const QJsonObject original = QJsonDocument::fromJson(QByteArray::fromBase64(lines.mid(6, lines.size() - 7).join())).object();
        root["format_version"] = formatVersion;
        root["quicksay_version"] = original["quicksay_version"];
        root["exported_at"] = original["exported_at"];
        const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
        QByteArray result = lines[0] + "\n" + lines[1] + "\n";
        result += "- FORMAT VERSION:    " + formatVersion.toUtf8() + "\n" + lines[3] + "\n";
        result += "- SHA256:            " + QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex() + "\n" + lines[5] + "\n";
        const QByteArray base64 = payload.toBase64();
        for (int i = 0; i < base64.size(); i += 64)
            result += base64.mid(i, 64) + "\n";
        return result + lines.last();
    }

  private slots:
    void initTestCase() {
        QVERIFY(tempDir_.isValid());
        imagePath_ = tempDir_.filePath("pic.png");
        QFile file(imagePath_);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not really a png"); // <img> 只要求文件存在
    }

    void exportDestinationProtectsLiveProfile(){
        QTemporaryDir parent;
        QVERIFY(parent.isValid());
        QVERIFY(QDir().mkpath(parent.filePath("profile/sub")));
        QVERIFY(QDir().mkpath(parent.filePath("profile-copy")));
        const auto previous=Paths::dataDir();
        const bool portable=previous==Paths::appDir()+"/data";
        QVERIFY(Paths::selectDataDir(parent.filePath("profile")));
        struct Restore{QString path;~Restore(){Paths::selectDataDir(path);}} restore{portable?QString():previous};
        QString error;
        const auto live=parent.filePath("profile/phrases.json");
        writeFile(live,"synthetic live file");
        QVERIFY(!DataFile::safeExportDestination(live,error));
        QVERIFY(!DataFile::safeExportDestination(parent.filePath("profile/sub/new.json"),error));
        QVERIFY(!DataFile::safeExportDestination(parent.filePath("profile/../profile/other.json"),error));
        QVERIFY(!DataFile::safeExportDestination(parent.filePath("profile-copy/backup.json:stream"),error));
        QVERIFY(!DataFile::safeExportDestination(parent.filePath("profile-copy/backup.json."),error));
        QVERIFY(!DataFile::safeExportDestination(parent.filePath("profile-copy"),error));
        QVERIFY(DataFile::safeExportDestination(parent.filePath("profile-copy/backup.json"),error));
        QFile f(live);QVERIFY(f.open(QIODevice::ReadOnly));QCOMPARE(f.readAll(),QByteArray("synthetic live file"));
    }

    void nativeClipboardLockedTransaction(){
        unsigned long sequence=10;int clears=0,sets=0;
        auto read=[&]{return sequence;};
        auto empty=[&]{++clears;++sequence;return true;};
        auto set=[&]{++sets;++sequence;return true;};
        auto stale=OutputTarget::replaceLockedClipboard(9,read,empty,set);
        QVERIFY(!stale.touched);QCOMPARE(clears,0);QCOMPARE(sets,0);
        auto zero=OutputTarget::replaceLockedClipboard(0,read,empty,set);
        QVERIFY(!zero.touched);QCOMPARE(clears,0);
        auto refused=OutputTarget::replaceLockedClipboard(10,read,[]{return false;},set);
        QVERIFY(!refused.touched);QCOMPARE(sets,0);
        auto failed=OutputTarget::replaceLockedClipboard(10,read,empty,[&]{++sets;return false;});
        QVERIFY(failed.touched);QVERIFY(!failed.installed);QCOMPARE(failed.sequence,11ul);
        auto ok=OutputTarget::replaceLockedClipboard(11,read,empty,set);
        QVERIFY(ok.touched);QVERIFY(ok.installed);QCOMPARE(ok.sequence,13ul);
        QCOMPARE(clears,2);QCOMPARE(sets,2);
    }
    void mumuClipboardCompatibilityPolicy(){
        using namespace OutputTarget;
        QVERIFY(mumuClipboardCompatibility("MuMuNxMain.exe",false,true));
        QVERIFY(mumuClipboardCompatibility("mUMUnXDevice.EXE",false,true));
        QVERIFY(!mumuClipboardCompatibility("MuMuNxMain.exe",true,true));
        QVERIFY(!mumuClipboardCompatibility("MuMuNxMain.exe",false,false));
        QVERIFY(!mumuClipboardCompatibility("chrome.exe",false,true));
        QVERIFY(!mumuClipboardCompatibility("not-MuMuNxMain.exe",false,true));
        QVERIFY(!mumuClipboardCompatibility("",false,true));
        QCOMPARE(textClipboardReadyMs(false),50);QCOMPARE(clipboardRestoreMs(false),160);
        QCOMPARE(textClipboardReadyMs(true),300);QCOMPARE(clipboardRestoreMs(true),600);
    }
    void outputFocusLockPolicy(){
        QVERIFY(OutputTarget::requiresExactFocus(false,true,false,false));
        QVERIFY(OutputTarget::requiresExactFocus(true,false,false,false));
        QVERIFY(OutputTarget::requiresExactFocus(false,false,true,true));
        QVERIFY(!OutputTarget::requiresExactFocus(false,false,true,false));
        QVERIFY(!OutputTarget::requiresExactFocus(false,false,false,true));
    }
    void clipboardSequencePolicy() {
        QVERIFY(OutputTarget::clipboardUnchanged(42, 42));
        QVERIFY(!OutputTarget::clipboardUnchanged(42, 43));
        QVERIFY(!OutputTarget::clipboardUnchanged(0, 0));
        QVERIFY(!OutputTarget::clipboardUnchanged(42, 0));
    }

    void clipboardSnapshotPreservesMultipleMimeFormats() {
        QMimeData source;
        source.setText(QStringLiteral("original clipboard text"));
        source.setHtml(QStringLiteral("<b>original clipboard text</b>"));
        source.setData(QStringLiteral("application/x-lexkey-test"),
                       QByteArray("custom-format-payload"));

        ClipboardSnapshot snapshot;
        QVERIFY(snapshot.capture(&source));
        QVERIFY(snapshot.isValid());
        QVERIFY(snapshot.byteSize() > 0);
        QVERIFY(snapshot.formats().contains(QStringLiteral("text/plain")));
        QVERIFY(snapshot.formats().contains(QStringLiteral("text/html")));
        QVERIFY(snapshot.formats().contains(QStringLiteral("application/x-lexkey-test")));
        QCOMPARE(snapshot.formats(), source.formats());

        std::unique_ptr<QMimeData> restored(snapshot.createMimeData());
        QVERIFY(restored);
        QCOMPARE(restored->text(), QStringLiteral("original clipboard text"));
        QCOMPARE(restored->html(), QStringLiteral("<b>original clipboard text</b>"));
        QCOMPARE(restored->data(QStringLiteral("application/x-lexkey-test")),
                 QByteArray("custom-format-payload"));

        source.setText(QStringLiteral("source changed after snapshot"));
        QCOMPARE(restored->text(), QStringLiteral("original clipboard text"));
    }

    void clipboardSnapshotPreservesImageAndUrls() {
        QMimeData source;
        QImage image(3, 2, QImage::Format_ARGB32);
        image.fill(qRgba(20, 40, 60, 255));
        source.setImageData(image);
        const QList<QUrl> urls{
            QUrl(QStringLiteral("file:///C:/Temp/clipboard-one.txt")),
            QUrl(QStringLiteral("https://example.com/clipboard"))
        };
        source.setUrls(urls);

        ClipboardSnapshot snapshot;
        QVERIFY(snapshot.capture(&source));
        std::unique_ptr<QMimeData> restored(snapshot.createMimeData());
        QVERIFY(restored);
        QVERIFY(restored->hasImage());
        QCOMPARE(restored->imageData().value<QImage>(), image);
        QCOMPARE(restored->urls(), urls);
    }

    void clipboardSnapshotRejectsOversizedPayload() {
        QMimeData source;
        source.setData(QStringLiteral("application/x-large"), QByteArray(32, 'x'));
        source.setData(QStringLiteral("application/x-second"), QByteArray(8, 'y'));

        ClipboardSnapshot snapshot;
        QVERIFY(!snapshot.capture(&source, 24));
        QVERIFY(!snapshot.isValid());
        QCOMPARE(snapshot.byteSize(), qsizetype(0));
        QVERIFY(snapshot.createMimeData() == nullptr);
    }

    void clipboardSnapshotPreservesEmptyClipboard() {
        QMimeData source;
        ClipboardSnapshot snapshot;
        QVERIFY(snapshot.capture(&source));
        QVERIFY(snapshot.isValid());
        QCOMPARE(snapshot.byteSize(), qsizetype(0));
        std::unique_ptr<QMimeData> restored(snapshot.createMimeData());
        QVERIFY(restored);
        QVERIFY(restored->formats().isEmpty());
        snapshot.clear();
        QVERIFY(!snapshot.isValid());
    }

    void clipboardTextTransactionRejectsIdenticalExternalReplacement() {
        const QString text=QStringLiteral("same payload");
        QVERIFY(OutputTarget::clipboardTextTransactionUnchanged(100,100,100,text,text,true));
        QVERIFY(!OutputTarget::clipboardTextTransactionUnchanged(100,101,101,text,text,true));
        QVERIFY(!OutputTarget::clipboardTextTransactionUnchanged(100,100,101,text,text,true));
        QVERIFY(!OutputTarget::clipboardTextTransactionUnchanged(100,100,100,text,text,false));
        QVERIFY(!OutputTarget::clipboardTextTransactionUnchanged(100,100,100,text,QStringLiteral("changed"),true));
        QVERIFY(!OutputTarget::clipboardTextTransactionUnchanged(0,0,0,text,text,true));
    }
    void clipboardTextOwnershipAndContentPolicy() {
        const QString expected = QStringLiteral("phrase");
        QVERIFY(OutputTarget::clipboardTextUnchanged(expected, expected, true));
        QVERIFY(!OutputTarget::clipboardTextUnchanged(expected, QStringLiteral("new user text"), true));
        QVERIFY(!OutputTarget::clipboardTextUnchanged(expected, expected, false));
        QVERIFY(!OutputTarget::clipboardTextUnchanged(expected, QString(), true));
    }

    void unreadableDataCannotBeOverwritten() {
        const QString path = tempDir_.filePath("locked-original.json");
        const QByteArray original = "{\"original\":true}";
        writeFile(path, original);
        const HANDLE locked = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, 0,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(locked != INVALID_HANDLE_VALUE);
        QJsonObject read;
        const bool readable = DataFile::readObject(path, read);
        CloseHandle(locked);
        QVERIFY(!readable);
        QVERIFY(DataFile::writesBlocked(path));
        QString error;
        QVERIFY(!DataFile::writeAtomically(path, QByteArray("{}"), error));
        QVERIFY(!error.isEmpty());
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }

    void outputOriginalFocusIdentity(){
        QVERIFY(OutputTarget::sameFocusedTarget(10,11,100,10,11,100));
        QVERIFY(!OutputTarget::sameFocusedTarget(10,11,100,10,12,100));
        QVERIFY(!OutputTarget::sameFocusedTarget(10,11,100,20,11,100));
        QVERIFY(!OutputTarget::sameFocusedTarget(10,11,100,10,11,101));
        QVERIFY(!OutputTarget::sameFocusedTarget(10,0,100,10,0,100));
    }
    void outputTargetPolicy_data() {
        QTest::addColumn<quintptr>("initialWindow");
        QTest::addColumn<unsigned long>("initialProcess");
        QTest::addColumn<quintptr>("currentWindow");
        QTest::addColumn<unsigned long>("currentProcess");
        QTest::addColumn<bool>("direct");
        QTest::addColumn<bool>("stopOnSwitch");
        QTest::addColumn<bool>("allowed");
        auto row = [](const char *name, quintptr iw, unsigned long ip,
                      quintptr cw, unsigned long cp, bool d, bool s, bool a) {
            QTest::newRow(name) << iw << ip << cw << cp << d << s << a;
        };
        row("same", 10, 100, 10, 100, false, true, true);
        row("same-process-new-window", 10, 100, 11, 100, false, true, true);
        row("switched-process", 10, 100, 20, 200, false, true, false);
        row("switch-opt-out", 10, 100, 20, 200, false, false, true);
        row("no-initial-window", 0, 100, 20, 200, false, false, false);
        row("no-current-process", 10, 100, 20, 0, false, false, false);
        row("self-initial", 10, 999, 20, 200, false, false, false);
        row("self-current", 10, 100, 20, 999, false, false, false);
        row("direct-same", 10, 100, 10, 100, true, false, true);
        row("direct-new-window", 10, 100, 11, 100, true, false, false);
        row("direct-reused-handle", 10, 100, 10, 200, true, false, false);
        row("no-current-window", 10, 100, 0, 100, false, true, false);
    }

    void outputTargetPolicy() {
        QFETCH(quintptr, initialWindow);
        QFETCH(unsigned long, initialProcess);
        QFETCH(quintptr, currentWindow);
        QFETCH(unsigned long, currentProcess);
        QFETCH(bool, direct);
        QFETCH(bool, stopOnSwitch);
        QFETCH(bool, allowed);
        QCOMPARE(OutputTarget::allows(initialWindow, initialProcess, currentWindow,
                 currentProcess, 999, direct, stopOnSwitch), allowed);
    }

    void phraseSearchSupportsPinyinAliasesAndInitials() {
        const QStringList fields = {
            QStringLiteral("ziran; zr; ziran ziran"),
            QStringLiteral("自然"),
            QStringLiteral("自然语言处理"),
            QStringLiteral("学习"),
            QStringLiteral("")
        };
        const auto full = PhraseSearch::rank(QStringLiteral("ziran"), fields);
        QVERIFY(full.found());
        QCOMPARE(full.matchedTerms, 1);
        const auto initials = PhraseSearch::rank(QStringLiteral("zr"), fields);
        QVERIFY(initials.found());
    }

    void automaticPinyinIndexSupportsFullPinyinAndInitials() {
        const QString aliases = PinyinIndex::searchAliases(QStringLiteral("自然语言处理"));
        QVERIFY(!aliases.isEmpty());
        QVERIFY(aliases.contains(QStringLiteral("ziranyuyanchuli")));
        QVERIFY(aliases.contains(QStringLiteral("zryycl")));
        QVERIFY(aliases.contains(QStringLiteral("zi ran yu yan chu li")));

        const QStringList fields = {
            QString(), QString(), QStringLiteral("自然语言处理"),
            QStringLiteral("默认分组"), QString(), aliases
        };
        QVERIFY(PhraseSearch::rank(QStringLiteral("ziranyuyan"), fields).found());
        QVERIFY(PhraseSearch::rank(QStringLiteral("zryycl"), fields).found());
        const auto mixed = PhraseSearch::rank(QStringLiteral("zr 处理"), fields);
        QVERIFY(mixed.found());
        QCOMPARE(mixed.matchedTerms, 2);
    }

    void phraseSearchRequiresEveryKeyword() {
        const QStringList fields = {
            QStringLiteral("ziran; zr"),
            QStringLiteral("自然语言"),
            QStringLiteral("自然语言处理"),
            QStringLiteral("学习"),
            QStringLiteral("")
        };
        const auto match = PhraseSearch::rank(QStringLiteral("ziran 处理"), fields);
        QVERIFY(match.found());
        QCOMPARE(match.matchedTerms, 2);
        QVERIFY(!PhraseSearch::rank(QStringLiteral("ziran 不存在"), fields).found());
    }

    void phraseSearchToleratesSmallTypos() {
        const QStringList fields = {
            QStringLiteral("ziran"),
            QStringLiteral("自然"),
            QStringLiteral("自然语言处理"),
            QStringLiteral("学习"),
            QStringLiteral("")
        };
        const auto match = PhraseSearch::rank(QStringLiteral("zran"), fields);
        QVERIFY(match.found());
        QCOMPARE(match.fuzzyTerms, 1);
    }

    void phraseSearchRanksLiteralAboveFuzzy() {
        const QStringList exactFields = {
            QStringLiteral("project report"), QString(), QString(), QString(), QString()
        };
        const QStringList fuzzyFields = {
            QStringLiteral("projeckt report"), QString(), QString(), QString(), QString()
        };
        QVERIFY(PhraseSearch::rank(QStringLiteral("project report"), exactFields).score >
                PhraseSearch::rank(QStringLiteral("project report"), fuzzyFields).score);
    }

    void phraseSearchWinningFieldEvidence(){
        const QStringList fields={"manual",QString(),QStringLiteral("退款处理"),"archive","Ctrl+F12","tuikuanchuli tkcl"};
        QCOMPARE(PhraseSearch::rank("manual",fields).fieldMask,1u);
        QCOMPARE(PhraseSearch::rank("tkcl",fields).fieldMask,1u<<5);
        QCOMPARE(PhraseSearch::rank(QStringLiteral("tkcl 退款"),fields).fieldMask,(1u<<5)|(1u<<2));
        QCOMPARE(PhraseSearch::rank("F12",fields).fieldMask,1u<<4);
        const auto fuzzy=PhraseSearch::rank("manul",fields);
        QVERIFY(fuzzy.found());QCOMPARE(fuzzy.fuzzyTerms,1);QCOMPARE(fuzzy.fieldMask,1u);
        QCOMPARE(PhraseSearch::rank("manual absent",fields).fieldMask,0u);
    }

    void phraseSearchLiteralEvidence(){
        const auto group=PhraseSearch::rank("refund",{QString(),QString(),QString(),"refund archive",QString()});
        QVERIFY(group.found());QCOMPARE(group.fuzzyTerms,0);
        const auto hotkey=PhraseSearch::rank("F12",{QString(),QString(),QString(),QString(),"Ctrl+F12"});
        QVERIFY(hotkey.found());QCOMPARE(hotkey.fuzzyTerms,0);
        const auto mixed=PhraseSearch::rank("zran F12",{"ziran",QString(),QString(),QString(),"Ctrl+F12"});
        QVERIFY(mixed.found());QCOMPARE(mixed.fuzzyTerms,1);
        const QString body=QString(100,QLatin1Char('x'))+QStringLiteral("运费退回，已签收。");
        const QString excerpt=PhraseSearch::snippet(body,PhraseSearch::queryTerms(QStringLiteral("运费")),32);
        QVERIFY(excerpt.contains(QStringLiteral("运费退回")));QVERIFY(excerpt.startsWith(QChar(0x2026)));
        const auto spans=PhraseSearch::literalRanges(QStringLiteral("ABC abcd"),{"abc","ab"});
        QCOMPARE(spans.size(),2);QCOMPARE(spans.first().first,0);QCOMPARE(spans.first().second,3);
        QCOMPARE(PhraseSearch::snippet("short",{},64),QString("short"));
        QVERIFY(PhraseSearch::snippet(QStringLiteral("😀a"),{},1).isEmpty()||!PhraseSearch::snippet(QStringLiteral("😀a"),{},1).at(0).isHighSurrogate());
    }

    void searchAliasPersistsInPhraseData() {
        GroupModel groups;
        groups.insert(0, {QStringLiteral("默认"), 40, 1});
        QListWidget list;
        auto *item = PhraseItem::create(QStringLiteral("自然语言处理"), QString(), QStringLiteral("默认"), QString());
        PhraseItem::setSearchAlias(item, QStringLiteral("ziran; zr; ziran yuyan chuli"));
        list.addItem(item);

        const QJsonArray savedGroups = PhraseStore::toJson(list, groups);
        const QJsonObject savedPhrase = savedGroups.first().toObject()
            .value(QStringLiteral("phrases")).toArray().first().toObject();
        QCOMPARE(savedPhrase.value(QStringLiteral("search_alias")).toString(),
                 QStringLiteral("ziran; zr; ziran yuyan chuli"));

        PhraseItem::setSearchAlias(item, QString());
        const QJsonObject withoutAlias = PhraseStore::toJson(list, groups).first().toObject()
            .value(QStringLiteral("phrases")).toArray().first().toObject();
        QVERIFY(!withoutAlias.contains(QStringLiteral("search_alias")));
    }

    void plainTextIsOneAction() {
        const auto actions = parse("你好 world");
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].type, OutputAction::Type::Text);
        QCOMPARE(actions[0].text, QString("你好 world"));
    }

    void shorthandKeyIsCaseInsensitive() {
        const auto actions = parse("a<enter>b<Tab>");
        QCOMPARE(actions.size(), 4);
        QCOMPARE(actions[1].type, OutputAction::Type::Press);
        QCOMPARE(actions[1].key, ushort(VK_RETURN));
        QCOMPARE(actions[3].key, ushort(VK_TAB));
    }

    void escapedTagStaysText() {
        const auto actions = parse("\\<Enter>");
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].text, QString("<Enter>"));
    }

    void invalidTagsStayText_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("combo needs press") << "<Ctrl+C>";
        QTest::newRow("two primary keys") << "<press Ctrl+A+B>";
        QTest::newRow("duplicate modifier") << "<press Ctrl+Ctrl+A>";
        QTest::newRow("empty part") << "<press Ctrl+>";
        QTest::newRow("shifted punctuation") << "<press !>";
        QTest::newRow("punctuation shorthand") << "<=>";
        QTest::newRow("fractional ms") << "<sleep 100.5ms>";
        QTest::newRow("negative sleep") << "<sleep -1>";
        QTest::newRow("missing file") << "<img D:\\definitely\\not\\here.png>";
        QTest::newRow("relative file") << "<img pic.png>";
        QTest::newRow("unknown tag") << "<b>";
        QTest::newRow("unclosed") << "<Enter";
    }
    void invalidTagsStayText() {
        QFETCH(QString, text);
        const auto actions = parse(text);
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].type, OutputAction::Type::Text);
        QCOMPARE(actions[0].text, text);
    }

    void pressCombo() {
        const auto actions = parse("<press Shift+ctrl+c>");
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].type, OutputAction::Type::Press);
        QCOMPARE(actions[0].modifiers, (QVector<ushort>{VK_LCONTROL, VK_LSHIFT})); // 按固定顺序按下，和书写顺序无关
        QCOMPARE(actions[0].key, ushort('C'));
    }

    void pressPunctuation_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("vk");
        // 按当前键盘布局取键，测试机是美式/中文布局
        QTest::newRow("=") << "<press Ctrl+Shift+=>" << int(VK_OEM_PLUS);
        QTest::newRow("-") << "<press Ctrl+->" << int(VK_OEM_MINUS);
        QTest::newRow("[") << "<press [>" << int(VK_OEM_4);
        QTest::newRow("backslash") << "<press Ctrl+\\>" << int(VK_OEM_5);
        QTest::newRow("`") << "<press Alt+`>" << int(VK_OEM_3);
        QTest::newRow("F24") << "<press F24>" << int(VK_F24);
    }
    void pressPunctuation() {
        QFETCH(QString, text);
        QFETCH(int, vk);
        const auto actions = parse(text);
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].type, OutputAction::Type::Press);
        QCOMPARE(int(actions[0].key), vk);
    }

    void sleepDurations_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("ms");
        QTest::newRow("default") << "<sleep>" << 1000;
        QTest::newRow("ms") << "<sleep 500ms>" << 500;
        QTest::newRow("seconds") << "<sleep 1.5s>" << 1500;
        QTest::newRow("bare number is seconds") << "<sleep 2>" << 2000;
        QTest::newRow("rounded") << "<sleep 0.1005s>" << 101;
        QTest::newRow("case") << "<SLEEP 3S>" << 3000;
    }
    void sleepDurations() {
        QFETCH(QString, text);
        QFETCH(int, ms);
        const auto actions = parse(text);
        QCOMPARE(actions.size(), 1);
        QCOMPARE(actions[0].type, OutputAction::Type::Sleep);
        QCOMPARE(actions[0].sleepMs, ms);
    }

    void imageAndFileTags() {
        const auto actions = parse(QString("a<img %1>b<file \"%1\">").arg(imagePath_));
        QCOMPARE(actions.size(), 4);
        QCOMPARE(actions[1].type, OutputAction::Type::File);
        QCOMPARE(QFileInfo(actions[1].filePath), QFileInfo(imagePath_));
        QCOMPARE(actions[3].type, OutputAction::Type::File);
    }

    void findImageTagsMatchesOutputRules() {
        const QString text = QString("x<img %1>y\\<img %1><file %1><IMG  %1 >").arg(imagePath_);
        const QVector<ImageTag> tags = findImageTags(text);
        QCOMPARE(tags.size(), 2); // 转义的、<file> 都不算
        QCOMPARE(text.mid(tags[0].start, tags[0].length), QString("<img %1>").arg(imagePath_));
        QVERIFY(text.mid(tags[1].start, tags[1].length).startsWith("<IMG"));
    }

    void batchSeparatorAvoidsPhraseLines() {
        QCOMPARE(PhraseBatch::chooseSeparator({"abc", "---", " -----"}), QString("-----"));
        QCOMPARE(PhraseBatch::chooseSeparator({"a\n-----\nb", "------"}), QString("-------"));
    }

    void batchJoinSplitRoundTrip() {
        const QStringList texts = {"a", "\n开头空行", "结尾空行\n", "多行\n\n中间空行", "-----x", "------"};
        const QString separator = PhraseBatch::chooseSeparator(texts);
        QCOMPARE(PhraseBatch::split(PhraseBatch::join(texts, separator), separator), texts);
    }

    void batchSplitIsLenient() {
        // 首尾、连续的分隔线和只有空白的段都丢掉；CRLF 照认；不是正好 5 个 - 的行算正文
        const QString text = "-----\r\n-----\r\na\r\n-----\r\n  \r\n-----\r\nb\r\n ----- \r\n------\r\n-----\r\n";
        QCOMPARE(PhraseBatch::split(text, "-----"), QStringList({"a", "b\n ----- \n------"}));
        QCOMPARE(PhraseBatch::split("", "-----"), QStringList());
    }

    void batchSplitLines() {
        // 空行和只有空白的行丢掉，行首行尾的空白保留；CRLF、单独的 CR 都认；分隔线在这里只是普通的一行
        QCOMPARE(PhraseBatch::splitLines("a\r\n\r\n  \r\n b \rc\n-----\n"), QStringList({"a", " b ", "c", "-----"}));
        QCOMPARE(PhraseBatch::splitLines(""), QStringList());
    }

    void batchCsvPairs() {
        QList<QPair<QString,QString>> rows;
        int bad=0;
        QVERIFY(PhraseBatch::parseCsvPairs(QStringLiteral("名称,正文\r\n退款,\"第一行\n第二行,含逗号\"\r\n,\"说\"\"你好\"\"\""),rows,bad));
        QCOMPARE(rows.size(),3);
        QCOMPARE(rows.at(1).second,QStringLiteral("第一行\n第二行,含逗号"));
        QCOMPARE(rows.at(2).second,QStringLiteral("说\"你好\""));
        QVERIFY(!PhraseBatch::parseCsvPairs(QStringLiteral("有效,正文\n坏行"),rows,bad));
        QCOMPARE(bad,2);QVERIFY(rows.isEmpty());
        QVERIFY(!PhraseBatch::parseCsvPairs(QStringLiteral("名称,\"未闭合"),rows,bad));
        QVERIFY(!PhraseBatch::parseCsvPairs(QStringLiteral("名称,正文,多列"),rows,bad));
        QVERIFY(!PhraseBatch::parseCsvPairs(QStringLiteral("名称,\"正文\"多余"),rows,bad));
        QVERIFY(!PhraseBatch::parseCsvPairs(QStringLiteral("名称,"),rows,bad));
        QVERIFY(PhraseBatch::parseCsvPairs(QString(QChar(0xfeff))+QStringLiteral(",正文\n\n"),rows,bad));
        QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().second,QStringLiteral("正文"));
    }

    void batchMetadataTable(){
        QList<PhraseBatch::ImportRecord> rows;QString error;
        QVERIFY(PhraseBatch::parseMetadataTable(QStringLiteral("收藏,搜索别名,正文,名称\n是,tk,\"第一行\n第二行\",退款"),QLatin1Char(','),rows,error));
        QCOMPARE(rows.size(),1);QCOMPARE(rows[0].name,QStringLiteral("退款"));
        QCOMPARE(rows[0].alias,QString("tk"));QVERIFY(rows[0].favorite);
        QCOMPARE(rows[0].body,QStringLiteral("第一行\n第二行"));
        QVERIFY(PhraseBatch::parseMetadataTable("body\talias\nhello\tworld",QLatin1Char('\t'),rows,error));
        QCOMPARE(rows[0].body,QString("hello"));QVERIFY(!rows[0].favorite);
        QVERIFY(!PhraseBatch::parseMetadataTable("body,favorite\nhello,maybe",QLatin1Char(','),rows,error));QVERIFY(rows.isEmpty());
        QVERIFY(!PhraseBatch::parseMetadataTable("body,text\na,b",QLatin1Char(','),rows,error));
        QVERIFY(!PhraseBatch::parseMetadataTable("name,alias\na,b",QLatin1Char(','),rows,error));
        QVERIFY(!PhraseBatch::parseMetadataTable("body,alias\na,b\nc",QLatin1Char(','),rows,error));QVERIFY(rows.isEmpty());
    }
    void batchNamedMerge(){
        using Rows=QList<QPair<QString,QString>>;
        const Rows existing={{"a","old"},{"dup","x"},{"dup","y"},{"","anonymous"}};
        const Rows incoming={{"a","new"},{"a","new"},{"dup","x"},{"dup","z"},{"","anonymous"},{"","another"},{"b","new"}};
        QCOMPARE(PhraseBatch::planNamedMerge(existing,incoming),QVector<int>({0,-2,-2,-3,-2,-1,-1}));
        QCOMPARE(PhraseBatch::planNamedMerge(existing,Rows{{"a","new"},{"a","other"}}),QVector<int>({-3,-3}));
        QCOMPARE(PhraseBatch::planNamedMerge(existing,Rows{{"new","one"},{"new","two"}}),QVector<int>({-3,-3}));
        QCOMPARE(PhraseBatch::planNamedMerge(existing,Rows{{"a","old"},{"a","new"}}),QVector<int>({-2,-3}));
        QCOMPARE(PhraseBatch::planNamedMerge(existing,Rows{{"A","new"},{" a","new"}}),QVector<int>({-1,-1}));
    }

    void batchMatchByText() {
        // 正文相同的按出现顺序一对一认领，多出来的算新增，没被认领的旧短语（这里的 b 被改成了 c）算删掉
        const QVector<int> match = PhraseBatch::matchByText({"a", "b", "a"}, {"a", "c", "a", "a"});
        QCOMPARE(match, QVector<int>({0, -1, 2, -1}));
        QCOMPARE(PhraseBatch::matchByText({"x", "y"}, {"y", "x"}), QVector<int>({1, 0}));
    }

    void compareVersions_data() {
        QTest::addColumn<QString>("left");
        QTest::addColumn<QString>("right");
        QTest::addColumn<int>("result");
        QTest::addColumn<bool>("known");
        QTest::newRow("numeric not lexical") << "2.0.10" << "2.0.9" << 1 << true;
        QTest::newRow("missing parts are zero") << "2.0" << "2.0.0" << 0 << true;
        QTest::newRow("older") << "1.8.1" << "2.0.2" << -1 << true;
        QTest::newRow("not a version") << "v2" << "2.0" << 0 << false;
    }
    void compareVersions() {
        QFETCH(QString, left);
        QFETCH(QString, right);
        QFETCH(int, result);
        QFETCH(bool, known);
        bool actualKnown = !known;
        QCOMPARE(::compareVersions(left, right, actualKnown), result);
        QCOMPARE(actualKnown, known);
    }

    void backupRoundTrip() {
        Settings::load(); // 第一次跑会在测试程序旁边写一份默认 data/settings.json
        GroupModel groups;
        groups.insert(0, {"A", 40, 1});
        groups.insert(1, {"B&C", 55, 3});
        QListWidget list;
        list.addItem(PhraseItem::create("第一条<Enter>", "备注", "A", "Ctrl+Num+4"));
        list.addItem(PhraseItem::create("second", "", "B&C", ""));
        list.addItem(PhraseItem::create("third", "", "A", ""));

        const QByteArray file = Backup::create(list, groups);
        Backup::Data data;
        QString error;
        QVERIFY2(Backup::parse(file, data, error), qPrintable(error));
        QCOMPARE(data.groups, PhraseStore::toJson(list, groups));
        QCOMPARE(data.groups.size(), 2);
        const QJsonObject groupA = data.groups[0].toObject();
        QCOMPARE(groupA["group"].toString(), QString("A"));
        const QJsonArray phrasesA = groupA["phrases"].toArray(); // 摊平的列表里隔开的两条收拢到同一个分组下
        QCOMPARE(phrasesA.size(), 2);
        QCOMPARE(phrasesA[0].toObject()["text"].toString(), QString("第一条<Enter>"));
        QCOMPARE(phrasesA[0].toObject()["hotkey"].toString(), QString("Ctrl+Num+4"));
        QCOMPARE(phrasesA[1].toObject()["text"].toString(), QString("third"));
        QCOMPARE(data.groups[1].toObject()["columns"].toInt(), 3);
        QCOMPARE(data.appVersion, kAppVersion);

        // Base64 正文里改一个字符（文件头固定 6 行，正文从第 7 行开始）：必须是校验和拦下来，而不是别的检查
        QByteArray tampered = file;
        int body = 0;
        for (int line = 0; line < 6; ++line)
            body = tampered.indexOf('\n', body) + 1;
        body += 10;
        tampered[body] = tampered[body] == 'A' ? 'B' : 'A';
        QVERIFY(!Backup::parse(tampered, data, error));
        QVERIFY2(error.contains("完整性校验失败"), qPrintable(error));

        // Windows 换行和末尾多余空行要能接受
        QByteArray crlf = file;
        crlf.replace("\n", "\r\n");
        QVERIFY2(Backup::parse(crlf + "\r\n", data, error), qPrintable(error));
    }

    void backupImportTransactionRecoversPreparedState() {
        const QString profile = tempDir_.filePath(QStringLiteral("r41-transaction-profile"));
        QVERIFY(QDir().mkpath(profile));
        QVERIFY(Paths::selectDataDir(profile));
        struct ResetProfile { ~ResetProfile() { Paths::selectDataDir(QString()); } } resetProfile;

        const QString settingsPath = Paths::settingsFile();
        const QString phrasesPath = Paths::phrasesFile();
        const QString journalPath = Paths::dataDir() + QStringLiteral("/.import-transaction.json");
        const QString token = QStringLiteral("R41-test-001");
        auto hash = [](const QByteArray &bytes) {
            return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        };
        auto record = [&](const QString &path, bool existed, const QByteArray &newData, const QByteArray &oldData) {
            return QJsonObject{
                {QStringLiteral("path"), path},
                {QStringLiteral("staged"), path + QStringLiteral(".import-new.") + token},
                {QStringLiteral("old"), path + QStringLiteral(".import-old.") + token},
                {QStringLiteral("existed"), existed},
                {QStringLiteral("new_sha256"), hash(newData)},
                {QStringLiteral("old_sha256"), existed ? hash(oldData) : QString()}
            };
        };
        auto writeJournal = [&](const QString &state, const QJsonArray &files) {
            const QJsonObject root{
                {QStringLiteral("schema"), 1},
                {QStringLiteral("token"), token},
                {QStringLiteral("state"), state},
                {QStringLiteral("files"), files}
            };
            writeFile(journalPath, QJsonDocument(root).toJson(QJsonDocument::Compact));
        };

        const QByteArray settingsOld = R"({"before":"settings"})";
        const QByteArray settingsNew = R"({"after":"settings"})";
        const QByteArray phrasesOld = R"({"before":"phrases"})";
        const QByteArray phrasesNew = R"({"after":"phrases"})";
        const QString settingsOldPath = settingsPath + QStringLiteral(".import-old.") + token;
        const QString phrasesStagePath = phrasesPath + QStringLiteral(".import-new.") + token;

        // 模拟崩溃发生在 settings 已安装、phrases 尚未替换的中间状态。
        writeFile(settingsPath, settingsNew);
        writeFile(settingsOldPath, settingsOld);
        writeFile(phrasesPath, phrasesOld);
        writeFile(phrasesStagePath, phrasesNew);
        writeJournal(QStringLiteral("prepared"), QJsonArray{
            record(settingsPath, true, settingsNew, settingsOld),
            record(phrasesPath, true, phrasesNew, phrasesOld)
        });

        QString error;
        QVERIFY2(Backup::recoverImportTransaction(error), qPrintable(error));
        QFile settings(settingsPath), phrases(phrasesPath);
        QVERIFY(settings.open(QIODevice::ReadOnly));
        QCOMPARE(settings.readAll(), settingsOld);
        settings.close();
        QVERIFY(phrases.open(QIODevice::ReadOnly));
        QCOMPARE(phrases.readAll(), phrasesOld);
        phrases.close();
        QVERIFY(!QFileInfo::exists(settingsOldPath));
        QVERIFY(!QFileInfo::exists(phrasesStagePath));
        QVERIFY(!QFileInfo::exists(journalPath));
        QVERIFY(Backup::recoverImportTransaction(error)); // 重复启动恢复必须幂等

        // 提交标记已经落盘时，只清理旧快照，不能把新数据回滚。
        const QString committedToken = QStringLiteral("R41-test-002");
        const QString settingsBackup = settingsPath + QStringLiteral(".import-old.") + committedToken;
        const QString phrasesBackup = phrasesPath + QStringLiteral(".import-old.") + committedToken;
        const QByteArray committedSettings = R"({"committed":"settings"})";
        const QByteArray committedPhrases = R"({"committed":"phrases"})";
        auto committedRecord = [&](const QString &path, const QByteArray &newData, const QByteArray &oldData) {
            return QJsonObject{
                {QStringLiteral("path"), path},
                {QStringLiteral("staged"), path + QStringLiteral(".import-new.") + committedToken},
                {QStringLiteral("old"), path + QStringLiteral(".import-old.") + committedToken},
                {QStringLiteral("existed"), true},
                {QStringLiteral("new_sha256"), hash(newData)},
                {QStringLiteral("old_sha256"), hash(oldData)}
            };
        };
        writeFile(settingsPath, committedSettings);
        writeFile(phrasesPath, committedPhrases);
        writeFile(settingsBackup, settingsOld);
        writeFile(phrasesBackup, phrasesOld);
        const QJsonObject committedJournal{
            {QStringLiteral("schema"), 1},
            {QStringLiteral("token"), committedToken},
            {QStringLiteral("state"), QStringLiteral("committed")},
            {QStringLiteral("files"), QJsonArray{
                committedRecord(settingsPath, committedSettings, settingsOld),
                committedRecord(phrasesPath, committedPhrases, phrasesOld)
            }}
        };
        writeFile(journalPath, QJsonDocument(committedJournal).toJson(QJsonDocument::Compact));
        QVERIFY2(Backup::recoverImportTransaction(error), qPrintable(error));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        QCOMPARE(settings.readAll(), committedSettings);
        settings.close();
        QVERIFY(phrases.open(QIODevice::ReadOnly));
        QCOMPARE(phrases.readAll(), committedPhrases);
        phrases.close();
        QVERIFY(!QFileInfo::exists(settingsBackup));
        QVERIFY(!QFileInfo::exists(phrasesBackup));
        QVERIFY(!QFileInfo::exists(journalPath));

        // 未被事务创建的外部文件不得因日志冲突而被删除。
        const QString conflictToken = QStringLiteral("R41-test-003");
        const QByteArray external = R"({"external":"keep"})";
        const QByteArray proposed = R"({"proposed":"new"})";
        const QString conflictStage = settingsPath + QStringLiteral(".import-new.") + conflictToken;
        const QString conflictOld = settingsPath + QStringLiteral(".import-old.") + conflictToken;
        const QString missingPhrasesStage = phrasesPath + QStringLiteral(".import-new.") + conflictToken;
        const QString missingPhrasesOld = phrasesPath + QStringLiteral(".import-old.") + conflictToken;
        writeFile(settingsPath, external);
        const QJsonObject conflictJournal{
            {QStringLiteral("schema"), 1},
            {QStringLiteral("token"), conflictToken},
            {QStringLiteral("state"), QStringLiteral("prepared")},
            {QStringLiteral("files"), QJsonArray{
                QJsonObject{{QStringLiteral("path"), settingsPath},
                            {QStringLiteral("staged"), conflictStage},
                            {QStringLiteral("old"), conflictOld},
                            {QStringLiteral("existed"), false},
                            {QStringLiteral("new_sha256"), hash(proposed)},
                            {QStringLiteral("old_sha256"), QString()}},
                QJsonObject{{QStringLiteral("path"), phrasesPath},
                            {QStringLiteral("staged"), missingPhrasesStage},
                            {QStringLiteral("old"), missingPhrasesOld},
                            {QStringLiteral("existed"), false},
                            {QStringLiteral("new_sha256"), hash(proposed)},
                            {QStringLiteral("old_sha256"), QString()}}
            }}
        };
        writeFile(journalPath, QJsonDocument(conflictJournal).toJson(QJsonDocument::Compact));
        QVERIFY(!Backup::recoverImportTransaction(error));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        QCOMPARE(settings.readAll(), external);
        settings.close();
        QVERIFY(QFileInfo::exists(journalPath)); // 歧义状态保留日志，等待检查
        QFile::remove(journalPath);
    }

    // 2.1.0 以前导出的 1.0.0 格式备份：设置是老键名，分组和短语分成两个数组
    void backupImportsLegacyFormat() {
        GroupModel groups;
        groups.insert(0, {"A", 40, 1});
        QListWidget list;
        QJsonObject settings = Settings::json();
        settings.remove("summon_hotkey");
        settings.remove("always_on_top");
        settings.remove("main_window_x");
        settings.remove("run_as_admin");
        settings["hotkey"] = "Ctrl+Q";
        settings["zhiding"] = false;
        settings["chuangkou_x"] = 123;
        settings["ziqidong_guanliyuan"] = true;
        QJsonObject root;
        root["settings"] = settings;
        root["groups"] = QJsonDocument::fromJson(R"([{"tab":"A","item_height":40,"columns":1},{"tab":"B","item_height":55,"columns":3}])").array();
        root["phrases"] = QJsonDocument::fromJson(R"([{"text":"b1","remark":"","tab":"B","hotkey":""},{"text":"a1","remark":"r","tab":"A","hotkey":"Ctrl+1"}])").array();
        const QByteArray file = rewrapBackup(Backup::create(list, groups), root, "1.0.0");

        Backup::Data data;
        QString error;
        QVERIFY2(Backup::parse(file, data, error), qPrintable(error));
        QCOMPARE(data.settings["summon_hotkey"].toString(), QString("Ctrl+Q"));
        QCOMPARE(data.settings["always_on_top"].toBool(true), false);
        QCOMPARE(data.settings["main_window_x"].toInt(), 123);
        QCOMPARE(data.settings["run_as_admin"].toBool(false), true);
        QVERIFY(!data.settings.contains("hotkey"));
        QVERIFY(!data.settings.contains("chuangkou_x"));
        QVERIFY(!data.settings.contains("ziqidong_guanliyuan"));
        QCOMPARE(data.groups.size(), 2);
        QCOMPARE(data.groups[0].toObject()["group"].toString(), QString("A"));
        QCOMPARE(data.groups[0].toObject()["phrases"].toArray()[0].toObject()["hotkey"].toString(), QString("Ctrl+1"));
        QCOMPARE(data.groups[1].toObject()["columns"].toInt(), 3);
        QCOMPARE(data.groups[1].toObject()["phrases"].toArray()[0].toObject()["text"].toString(), QString("b1"));

        QVERIFY(!Backup::parse(rewrapBackup(Backup::create(list, groups), root, "9.9.9"), data, error)); // 不认识的格式版本
    }

    void backupRejectsDuplicateGroup() {
        GroupModel groups;
        groups.insert(0, {"A", 40, 1});
        groups.insert(1, {"A", 40, 1});
        QListWidget list;
        Backup::Data data;
        QString error;
        QVERIFY(!Backup::parse(Backup::create(list, groups), data, error));
    }

    // 2.1.0 以前的 config.json 搬进 data/settings.json，老键名全部换掉，老文件删掉
    void settingsMigrateLegacyKeys() {
        removeDataFiles();
        writeFile(legacyFile("config.json"), R"({"hotkey":"Ctrl+Q","zhiding":false,"chuangkou_x":77,"ziqidong_guanliyuan":true,"anquanqu_hangshu":2,
                        "default_item_height":30,"badge_key_input_phrase_when_pinned":true,"enter_key_input_phrase_when_pinned":false,"my_unknown_key":123})");
        DataFile::migrateLegacyFiles();
        QVERIFY(!QFile::exists(legacyFile("config.json")));
        QVERIFY(Settings::readRunAsAdminFromFile()); // 还没有 QApplication 时直接读文件
        Settings::load();
        QCOMPARE(Settings::hotkey(), QString("Ctrl+Q"));
        QVERIFY(!Settings::alwaysOnTop());
        QCOMPARE(Settings::windowPos(WindowSlot::Main).x(), 77);
        QVERIFY(Settings::runAsAdmin()); // ziqidong_guanliyuan → run_as_admin
        QCOMPARE(Settings::scrollSafePixels(), 60); // 2 行 × 默认行高 30
        QVERIFY(!Settings::badgeKeyPassthroughWhenPinned()); // 旧开关含义相反
        QVERIFY(Settings::enterKeyPassthroughWhenPinned());
        QCOMPARE(Settings::captureHotkey(), QString()); // 新设置项补默认值
        QCOMPARE(Settings::toolTipDelayMs(), 0);
        QVERIFY(!Settings::searchOnSummon());
        QVERIFY(Settings::stopOutputOnWindowSwitch());
        const QJsonObject json = readObject(Paths::settingsFile());
        for (const char *key : {"hotkey", "zhiding", "chuangkou_x", "ziqidong_guanliyuan", "anquanqu_hangshu", "badge_key_input_phrase_when_pinned"})
            QVERIFY2(!json.contains(key), key);
        QCOMPARE(json.value("summon_hotkey").toString(), QString("Ctrl+Q"));
        QCOMPARE(json.value("my_unknown_key").toInt(), 123); // 不认识的键原样保留
        QCOMPARE(json.value("version").toString(), kAppVersion);
    }

    void settingsOldDefaultSafeRowsBecomesNewDefault() {
        writeFile(Paths::settingsFile(), R"({"anquanqu_hangshu":1,"default_item_height":30})");
        Settings::load();
        QCOMPARE(Settings::scrollSafePixels(), 60); // 老默认 1 行不按行高折算，直接换成新默认
    }

    // tab.json 和 data.json 合并成 data/phrases.json：短语按分组收拢，分组表里没有的分组补出来
    void phrasesMigrateLegacyFiles() {
        removeDataFiles();
        writeFile(legacyFile("config.json"), R"({"default_item_height":30})");
        writeFile(legacyFile("tab.json"), R"([{"tab":"A","item_height":0,"columns":2},{"tab":"B","item_height":55}])");
        writeFile(legacyFile("data.json"), R"([{"text":"b1","remark":"","tab":"B","hotkey":""},{"text":"a1","remark":"r","tab":"A","hotkey":"Ctrl+1"},
                                              {"text":"x1","remark":"","tab":"X","hotkey":""},{"text":"b2","remark":"","tab":"B","hotkey":""},
                                              {"text":"old","remark":"","tab":"","hotkey":""}])");
        DataFile::migrateLegacyFiles();
        for (const char *name : {"config.json", "tab.json", "data.json"})
            QVERIFY2(!QFile::exists(legacyFile(name)), name);

        const QJsonObject root = readObject(Paths::phrasesFile());
        QCOMPARE(root.value("version").toString(), kAppVersion);
        const QJsonArray groups = root.value("groups").toArray();
        QCOMPARE(groups.size(), 4);
        QCOMPARE(groups[0].toObject()["item_height"].toInt(), 30); // 没设行高的取默认行高
        QCOMPARE(groups[0].toObject()["columns"].toInt(), 2);
        QCOMPARE(groups[1].toObject()["columns"].toInt(), 1); // 很老的版本没有 columns
        QCOMPARE(groups[2].toObject()["group"].toString(), QString("X"));
        QCOMPARE(groups[3].toObject()["group"].toString(), QString("短语1")); // 很老的版本没有分组

        Settings::load();
        GroupModel model;
        QListWidget list;
        PhraseStore::load(list, model);
        QCOMPARE(model.count(), 4);
        QCOMPARE(model.currentIndex(), 0);
        QCOMPARE(model.itemHeight(1), 55);
        QCOMPARE(texts(list), QStringList({"a1@A", "b1@B", "b2@B", "x1@X", "old@短语1"}));
        QCOMPARE(PhraseItem::remark(list.item(0)), QString("r"));
        QCOMPARE(PhraseItem::hotkey(list.item(0)), QString("Ctrl+1"));
    }

    // data/ 里已经有新文件（上次搬到一半被打断）：以新文件为准，老文件只删不搬
    void migrationKeepsExistingNewFiles() {
        writeFile(Paths::settingsFile(), R"({"summon_hotkey":"Ctrl+N"})");
        writeFile(legacyFile("config.json"), R"({"hotkey":"Ctrl+O"})");
        writeFile(legacyFile("tab.json"), R"([{"tab":"Old","item_height":40,"columns":1}])");
        DataFile::migrateLegacyFiles();
        QVERIFY(!QFile::exists(legacyFile("config.json")));
        QVERIFY(!QFile::exists(legacyFile("tab.json")));
        QCOMPARE(readObject(Paths::settingsFile()).value("summon_hotkey").toString(), QString("Ctrl+N"));
        QCOMPARE(readObject(Paths::phrasesFile()).value("groups").toArray()[0].toObject()["group"].toString(), QString("A"));
    }

    void phrasesWithoutGroupsArrayIsKeptAside() {
        writeFile(Paths::phrasesFile(), R"({"something":"else"})");
        Settings::load();
        GroupModel model;
        QListWidget list;
        PhraseStore::load(list, model);
        QCOMPARE(model.count(), 2); // 换成了默认的两个分组和一条示例短语
        QCOMPARE(list.count(), 1);
        const QStringList broken = QDir(Paths::dataDir()).entryList({"phrases.json.broken.*"});
        QCOMPARE(broken.size(), 1);
        QFile::remove(QDir(Paths::dataDir()).filePath(broken.first()));
    }

    // 放在最后：留下一份默认设置给 tst_ui
    void settingsBrokenFileIsKeptAside() {
        // 前一次测试若在断言处提前失败，先清掉它遗留的隔离副本，避免污染本次计数。
        const QStringList previousBroken = QDir(Paths::dataDir()).entryList({"settings.json.broken.*"});
        for (const QString &name : previousBroken) QFile::remove(QDir(Paths::dataDir()).filePath(name));
        writeFile(Paths::settingsFile(), "{ this is not json");
        Settings::load();
        QCOMPARE(Settings::hotkey(), QString("Ctrl+Alt+Space")); // 新版快速搜索快捷键默认值
        QVERIFY(Settings::closeToTray());
        QVERIFY(!Settings::askBeforeClose());
        QVERIFY(!Settings::autoStart());
        QVERIFY(!Settings::runAsAdmin());
        QCOMPARE(Settings::uiFontSize(),13);
        const QSize available=QGuiApplication::primaryScreen()->availableGeometry().size();
        QVERIFY(Settings::settingsWindowSize().width()<=qMax(620,available.width()));
        QVERIFY(Settings::settingsWindowSize().height()<=qMax(576,available.height()));
        const QStringList broken = QDir(Paths::dataDir()).entryList({"settings.json.broken.*"});
        QCOMPARE(broken.size(), 1); // 原文件改名留底，没被覆盖
        QFile file(QDir(Paths::dataDir()).filePath(broken.first()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("{ this is not json"));
        file.close();
        file.remove();
    }
};

QObject *createUiTest(); // tst_ui.cpp
QObject *createHotkeyTest(); // tst_hotkey.cpp

// 几组测试跑在同一个程序里。窗口子系统的 exe 在命令行里看不到输出，所以默认各写一个结果文件到 build/
int main(int argc, char **argv) {
    QApplication app(argc, argv); // 会吃掉 -platform offscreen 之类的 Qt 参数
    const QStringList args = QCoreApplication::arguments();
    auto run = [&args](QObject *test, const QString &name) {
        QStringList testArgs = args;
        if (!testArgs.contains("-o")) testArgs << "-o" << QString("%1/build/%2.txt,txt").arg(QCoreApplication::applicationDirPath(), name);
        return QTest::qExec(test, testArgs);
    };
    CoreTest core;
    int failures = run(&core, "result_core");
    std::unique_ptr<QObject> ui(createUiTest());
    failures += run(ui.get(), "result_ui");
    std::unique_ptr<QObject> hotkey(createHotkeyTest());
    failures += run(hotkey.get(), "result_hotkey");
    return failures;
}

#include "tst_core.moc"
