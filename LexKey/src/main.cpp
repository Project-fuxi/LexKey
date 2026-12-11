// 版本：2.2.0
// 更新内容：
// 1. 新增“增强快捷键”设置选项，默认不启用。开启后支持单击/双击修饰键（如单击右 Ctrl）、区分左右修饰键、两段组合键（如 Ctrl+K, Ctrl+D）作为快捷键。
// 2. 新增“鼠标悬停即选中分组”设置选项，默认不启用。
// 3. 添加/修改短语窗口支持直接粘贴或拖入文件，自动转成 <img> 或 <file>。
// 4. 修复拖动短语排序时，拖到列表上下边缘不会自动滚动的问题。
// 5. 修复用方向键切换分组后按上下方向键，分组面板有时不收起的问题。

#include "app/lexkeyapp.h"
#include "core/files.h"
#include "core/backup.h"
#include "core/assettransfer.h"
#include "xlsxdocument.h"
#include "xlsxworksheet.h"
#include <private/qzipreader_p.h>
#include <private/qzipwriter_p.h>
#include "xlsxcell.h"
#include "core/startuptiming.h"
#include "core/vault.h"
#include "ui/vaultdialog.h"
#include "ui/settingswindow.h"
#include "ui/phraseeditor.h"
#include "core/settings.h"
#include "platform/startup.h"

#include <QApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTabWidget>
#include <QLabel>
#include <QLineEdit>
#include <QDir>
#include <QTemporaryDir>
#include <QStyleOptionSpinBox>
#include <QMouseEvent>
#include <QEnterEvent>
#include <QEventLoop>
#include <QContextMenuEvent>
#include <QStyle>
#include <QMessageBox>
#include <QCheckBox>
#include <QSystemTrayIcon>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QFontInfo>
#include <QFontDatabase>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QFontComboBox>
#include <QFont>
#include <QSpinBox>
#include <QDialog>
#include <QListView>
#include <QLabel>
#include <QTimer>
#include <QMenu>
#include <QKeyEvent>
#include <windows.h>
#include <QAbstractProxyModel>
#include <QElapsedTimer>
#include <QProcess>
#include <QThread>
#include <QJsonDocument>
#include "ui/mainwindow.h"
#include "ui/phraselist.h"
#include "ui/grouppanel.h"
#include "core/groupmodel.h"
#include "core/phrase.h"
#include "core/phrasesearch.h"
#include "core/pinyinindex.h"
#include <algorithm>
#include "hotkey/globalhotkey.h"
#include "output/keyinjector.h"
#include "output/outputrunner.h"

#include <QClipboard>
#include <QDialogButtonBox>
#include "ui/batchedit.h"
#include <QInputDialog>
#include <QMimeData>

#ifdef LEXKEY_ENABLE_FIXTURES
static void configureUiFont(){
    Settings::applyUiFont();
}

static bool writeFixtureFile(const QString &path,const QByteArray &data){
    QFile file(path);
    return file.open(QIODevice::WriteOnly|QIODevice::Truncate)&&file.write(data)==data.size();
}

static int runInputTargetFixture(const QString &directory){
    QPlainTextEdit target;
    target.setWindowTitle(QStringLiteral("语钥 LexKey 跨窗口输入验收：请点击输入框"));
    target.setPlaceholderText(QStringLiteral("请点击这里，完成后将自动输入测试文本"));
    target.setWindowFlag(Qt::WindowStaysOnTopHint,true);
    target.resize(520,110);
    target.show();
    target.raise();
    target.activateWindow();
    target.setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    const HWND hwnd=reinterpret_cast<HWND>(target.winId());
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
    SetFocus(hwnd);
    QCoreApplication::processEvents();
    const QString hwndFile=QDir(directory).filePath("target.hwnd");
    const QString readyFile=QDir(directory).filePath("target.ready");
    const QString textFile=QDir(directory).filePath("target.txt");
    if(!writeFixtureFile(hwndFile,QByteArray::number(reinterpret_cast<quintptr>(hwnd),16)))return 171;
    if(!writeFixtureFile(readyFile,"ready"))return 176;
    auto *writer=new QTimer(qApp);
    QObject::connect(writer,&QTimer::timeout,qApp,[&]{
        writeFixtureFile(textFile,target.toPlainText().toUtf8());
    });
    writer->start(20);
    return qApp->exec();
}

static int runClipboardSetterFixture(const QString &directory) {
    const QString readyPath = QDir(directory).filePath("clipboard-setter.ready");
    const QString triggerPath = QDir(directory).filePath("clipboard-setter.trigger");
    const QString resultPath = QDir(directory).filePath("clipboard-setter.result");
    const QString finishPath = QDir(directory).filePath("clipboard-setter.finish");
    if (!writeFixtureFile(readyPath, "ready")) return 274;

    bool clipboardSet = false;
    QTimer poll;
    poll.setInterval(1);
    QObject::connect(&poll, &QTimer::timeout, qApp, [&] {
        if (!clipboardSet) {
            QFile trigger(triggerPath);
            if (!trigger.open(QIODevice::ReadOnly)) return;
            const QString replacement = QString::fromUtf8(trigger.readAll());
            trigger.close();
            QFile::remove(triggerPath);
            if (replacement.isEmpty()) {
                writeFixtureFile(resultPath, "empty");
                qApp->exit(275);
                return;
            }

            const DWORD beforeSequence = GetClipboardSequenceNumber();
            QApplication::clipboard()->setText(replacement);
            const DWORD afterSequence = GetClipboardSequenceNumber();
            const QString observed = QApplication::clipboard()->text();
            // Qt's ownsClipboard() is not a reliable Windows ownership oracle. The native
            // sequence plus an exact readback proves that this process changed the clipboard.
            if (!beforeSequence || afterSequence == beforeSequence || observed != replacement) {
                writeFixtureFile(resultPath, "set-failed");
                qApp->exit(276);
                return;
            }
            writeFixtureFile(resultPath, QByteArray("ok"));
            clipboardSet = true;
            return;
        }

        if (QFileInfo::exists(finishPath)) qApp->quit();
    });
    poll.start();
    return qApp->exec();
}

static int runQuickSearchFixture() {
    QTemporaryDir profile;
    if (!profile.isValid() || !Paths::selectDataDir(profile.path())) return 220;
    Settings::load();
    Settings::applyUiFont();

    GroupModel groups;
    HotkeyRegistry hotkeys;
    MainWindow window(groups, hotkeys);
    if (groups.count() < 2) return 221;

    const QString targetGroup = groups.name(1);
    const QString probe = QStringLiteral("自然语言处理");
    const QString secondProbe = QStringLiteral("自然语言学习");
    const QString automaticProbe = QStringLiteral("机器学习");
    const QString longBody = QStringLiteral("预览测试第一行\n  缩进第二行\n") + QString(320, QChar('x')) + QStringLiteral("\n运费退回R78");
    window.appendPhrasesToGroup(targetGroup, QStringList{probe, secondProbe, automaticProbe, longBody});
    for (int i = 0; i < window.phraseList()->count(); ++i) {
        auto *item = window.phraseList()->item(i);
        if (PhraseItem::text(item) == probe || PhraseItem::text(item) == secondProbe)
            PhraseItem::setSearchAlias(item, QStringLiteral("ziran; zr; ziran yuyan"));
    }
    if (!PhraseStore::save(*window.phraseList(), groups)) return 237;
    groups.setCurrentIndex(0);
    const QString previousQuery = QStringLiteral("R43-PRESERVE-MAIN-SEARCH");
    window.searchBox()->setText(previousQuery);
    window.refreshFilter();

    bool initiallyHidden = false;
    for (int i = 0; i < window.phraseList()->count(); ++i) {
        auto *item = window.phraseList()->item(i);
        if (PhraseItem::text(item) == probe) initiallyHidden = item->isHidden();
    }
    if (!initiallyHidden) return 222;

    window.quickSearchFromHotkey();
    QCoreApplication::processEvents();
    if (window.isSearchMode() || !window.isQuickSearchPaletteVisible()) return 223;
    if (window.isVisible()) return 228; // 快捷搜索不得唤起复杂主窗口
    auto *paletteSearch = window.quickSearchPaletteSearchBox();
    auto *results = window.quickSearchPaletteResults();
    auto *palette = window.quickSearchPaletteDialog();
    if (!paletteSearch || !results || !palette) return 229;
    auto *preview = palette->findChild<QPlainTextEdit*>(QStringLiteral("quickSearchPreview"));
    if (!preview) return 232;
    auto *dragBar = palette->findChild<QLabel*>(QStringLiteral("quickSearchDragBar"));
    if (!dragBar || dragBar->focusPolicy() != Qt::NoFocus) return 333;
    const QPoint start = dragBar->mapToGlobal(dragBar->rect().center());
    const QRect screenArea = palette->screen()->availableGeometry();
    const QRect frameRect = palette->frameGeometry();
    const QPoint shift(screenArea.right() - frameRect.right() >= 6 ? 6 : -6,
                       screenArea.bottom() - frameRect.bottom() >= 12 ? 12 : -12);
    const QPoint oldTopLeft = palette->pos();
    const QPoint startLocal = dragBar->mapFromGlobal(start);
    QMouseEvent dragPress(QEvent::MouseButtonPress, startLocal, start,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(dragBar, &dragPress);
    QMouseEvent dragMove(QEvent::MouseMove, startLocal + shift, start + shift,
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(dragBar, &dragMove);
    QMouseEvent dragRelease(QEvent::MouseButtonRelease, startLocal, start + shift,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(dragBar, &dragRelease);
    if (palette->pos() != oldTopLeft + shift || !palette->isVisible()) return 334;
    if (dragBar->focusPolicy() != Qt::NoFocus || window.isVisible()) return 335;

    // 自动拼音不依赖手工别名：全拼与首字母都应直接找到“机器学习”。
    paletteSearch->setText(QStringLiteral("jiqixuexi"));
    QCoreApplication::processEvents();
    if (results->count() != 1 || !results->currentItem()) return 239;
    if (!preview->toPlainText().contains(automaticProbe)||!preview->toPlainText().contains(QStringLiteral("命中：拼音/首字母"))) return 240;

    paletteSearch->setText(QStringLiteral("jqxx"));
    QCoreApplication::processEvents();
    if (results->count() != 1 || !preview->toPlainText().contains(automaticProbe)) return 241;

    paletteSearch->setText(QStringLiteral("zran 处理"));
    QCoreApplication::processEvents();

    if (results->count() != 1 || !results->currentItem()) return 230;
    if (!results->currentItem()->text().contains(targetGroup)) return 231;
    const int oneResultHeight = palette->height();
    if (!results->viewport()->rect().contains(results->visualItemRect(results->item(0)))) return 236;
    if (!preview->toPlainText().contains(probe)||!preview->toPlainText().contains(QStringLiteral("别名"))||!preview->toPlainText().contains(QStringLiteral("近似匹配"))) return 232;

    // 原有拼音错字容忍 + 多关键词 AND：zran 命中手工别名 ziran，同时“处理”命中正文。
    paletteSearch->setText(QStringLiteral("zr"));
    QCoreApplication::processEvents();
    if (results->count() != 2 || palette->height() <= oneResultHeight) return 238;
    const int twoResultHeight = palette->height();
    if (!results->viewport()->rect().contains(results->visualItemRect(results->item(1)))) return 243;

    paletteSearch->setText(QStringLiteral("预览测试第一行"));
    QCoreApplication::processEvents();
    if (preview->toPlainText() != QStringLiteral("分组：%1 · 命中：正文\n%2").arg(targetGroup, longBody)) return 246;
    paletteSearch->setText(QStringLiteral("运费退回R78"));
    QCoreApplication::processEvents();
    if(results->count()!=1||!results->currentItem()->text().contains(QStringLiteral("运费退回R78")))return 385;
    if(preview->extraSelections().isEmpty()||preview->extraSelections().first().cursor.selectedText()!=QStringLiteral("运费退回R78"))return 386;
    if(preview->textCursor().position()<300)return 387;
    if(!palette->grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("R78-search-preview.png")))return 388;

    paletteSearch->clear();
    QCoreApplication::processEvents();
    const int visibleRows = qMin(6, results->count());
    if (visibleRows < 4) return 244;
    if (!results->viewport()->rect().contains(results->visualItemRect(results->item(visibleRows - 1)))) return 245;
    paletteSearch->setText(QStringLiteral("zr"));
    QCoreApplication::processEvents();

    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(paletteSearch, &down);
    QCoreApplication::processEvents();
    if (results->currentRow() != 1 || !preview->toPlainText().contains(secondProbe)) return 234;
    QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
    QApplication::sendEvent(paletteSearch, &up);
    QCoreApplication::processEvents();
    if (results->currentRow() != 0 || !preview->toPlainText().contains(probe)) return 235;

    paletteSearch->setText(QStringLiteral("zran 处理"));
    QCoreApplication::processEvents();
    if (results->count() != 1 || palette->height() >= twoResultHeight) return 242;

    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(paletteSearch, &escape);
    QCoreApplication::processEvents();
    if (window.isQuickSearchPaletteVisible() || window.isSearchMode()) return 225;
    if (window.searchBox()->text() != previousQuery||!window.searchBox()->placeholderText().contains(groups.name(0))) return 233;
    for (int i = 0; i < window.phraseList()->count(); ++i) {
        auto *item = window.phraseList()->item(i);
        if (PhraseItem::text(item) == probe && !item->isHidden()) return 226;
    }
    if (window.isVisible()) return 227;
    return 0;
}

static int runQuickSearchOutputFixture() {
    QTemporaryDir profile;
    QTemporaryDir targetDirectory;
    if (!profile.isValid() || !targetDirectory.isValid() ||
        !Paths::selectDataDir(profile.path())) return 240;
    Settings::load();
    Settings::applyUiFont();
    Settings::setDirectTextInput(true);
    Settings::setStopOutputOnWindowSwitch(true);
    Settings::setOutputDelayMs(0);

    GroupModel groups;
    HotkeyRegistry hotkeys;
    MainWindow window(groups, hotkeys);
    if (groups.count() < 2) return 241;
    const QString targetGroup = groups.name(1);
    const QString sample = QStringLiteral("R43-QUICK-PALETTE-ENTER-OUTPUT");
    window.appendPhrasesToGroup(targetGroup, QStringList{sample});
    groups.setCurrentIndex(0);
    window.refreshFilter();

    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                QStringList{QStringLiteral("--input-target-fixture"), targetDirectory.path()});
    if (!child.waitForStarted(5000)) return 242;

    HWND target = nullptr;
    auto stopChild = [&] {
        if (target) PostMessageW(target, WM_CLOSE, 0, 0);
        if (child.state() != QProcess::NotRunning && !child.waitForFinished(1500)) {
            child.terminate();
            if (!child.waitForFinished(1500)) child.kill();
        }
    };
    auto waitForFile = [&](const QString &path, int timeout) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeout) {
            if (QFileInfo::exists(path)) return true;
            if (child.state() == QProcess::NotRunning) return false;
            QCoreApplication::processEvents();
            QThread::msleep(20);
        }
        return QFileInfo::exists(path);
    };

    const QString hwndFile = targetDirectory.filePath("target.hwnd");
    const QString readyFile = targetDirectory.filePath("target.ready");
    const QString textFile = targetDirectory.filePath("target.txt");
    if (!waitForFile(hwndFile, 5000)) { stopChild(); return 243; }
    QFile handleFile(hwndFile);
    if (!handleFile.open(QIODevice::ReadOnly)) { stopChild(); return 244; }
    bool handleOk = false;
    const quintptr raw = handleFile.readAll().trimmed().toULongLong(&handleOk, 16);
    handleFile.close();
    if (!handleOk || !raw) { stopChild(); return 245; }
    target = reinterpret_cast<HWND>(raw);

    DWORD targetPid = 0;
    const DWORD targetThread = GetWindowThreadProcessId(target, &targetPid);
    if (!targetThread || targetPid != static_cast<DWORD>(child.processId()) ||
        targetPid == GetCurrentProcessId()) { stopChild(); return 246; }
    if (!waitForFile(readyFile, 5000)) { stopChild(); return 247; }

    QElapsedTimer focusWait;
    focusWait.start();
    while (focusWait.elapsed() < 15000 && GetForegroundWindow() != target) {
        QCoreApplication::processEvents();
        QThread::msleep(30);
    }
    if (GetForegroundWindow() != target) { stopChild(); return 248; }

    window.quickSearchFromHotkey();
    QCoreApplication::processEvents();
    if (!window.isQuickSearchPaletteVisible() || window.isVisible()) {
        stopChild();
        return 249;
    }
    auto *search = window.quickSearchPaletteSearchBox();
    auto *results = window.quickSearchPaletteResults();
    if (!search || !results) { stopChild(); return 250; }
    search->setText(sample);
    QCoreApplication::processEvents();
    if (results->count() != 1 || !results->currentItem()) { stopChild(); return 251; }

    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(search, &enter);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(search, &release);
    QCoreApplication::processEvents();

    QElapsedTimer outputWait;
    outputWait.start();
    QString received;
    while (outputWait.elapsed() < 4000) {
        QFile output(textFile);
        if (output.open(QIODevice::ReadOnly))
            received = QString::fromUtf8(output.readAll());
        if (received == sample) break;
        QCoreApplication::processEvents();
        QThread::msleep(20);
    }
    const bool targetRestored = GetForegroundWindow() == target;
    QString hint;
    for(auto *w:QApplication::topLevelWidgets())
        if(w->objectName()=="lexkeyCursorHint")if(auto *label=qobject_cast<QLabel*>(w))hint=label->text();
    GUITHREADINFO info={};info.cbSize=sizeof(info);
    const bool targetHasFocus=GetGUIThreadInfo(targetThread,&info)&&info.hwndFocus;
    const QJsonObject result{{"sample_received",received==sample},{"received_length",int(received.size())},
        {"target_restored",targetRestored},{"target_has_native_focus",targetHasFocus},
        {"palette_visible",window.isQuickSearchPaletteVisible()},{"hint",hint}};
    writeFixtureFile(QDir(QCoreApplication::applicationDirPath()).filePath("R76B-quick-output.json"),QJsonDocument(result).toJson());
    stopChild();
    if (received != sample) return 252;
    if (!targetRestored) return 253;
    if (window.isQuickSearchPaletteVisible() || window.isSearchMode()) return 254;
    return 0;
}

static int runDesktopFillFixture(){
    QTemporaryDir directory;
    if(!directory.isValid())return 160;
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),QStringList{QStringLiteral("--input-target-fixture"),directory.path()});
    if(!child.waitForStarted(5000))return 161;
    HWND target=nullptr;
    auto stopChild=[&]{
        if(target)PostMessageW(target,WM_CLOSE,0,0);
        if(child.state()!=QProcess::NotRunning&&!child.waitForFinished(1500)){
            child.terminate();
            if(!child.waitForFinished(1500))child.kill();
        }
    };
    auto waitForFile=[&](const QString &path,int timeout){
        QElapsedTimer timer;timer.start();
        while(timer.elapsed()<timeout){
            if(QFileInfo::exists(path))return true;
            if(child.state()==QProcess::NotRunning)return false;
            QCoreApplication::processEvents();QThread::msleep(20);
        }
        return QFileInfo::exists(path);
    };
    const QString hwndFile=directory.filePath("target.hwnd");
    const QString readyFile=directory.filePath("target.ready");
    const QString textFile=directory.filePath("target.txt");
    if(!waitForFile(hwndFile,5000)){stopChild();return 162;}
    QFile handleFile(hwndFile);
    if(!handleFile.open(QIODevice::ReadOnly)){stopChild();return 163;}
    bool handleOk=false;
    const quintptr raw=handleFile.readAll().trimmed().toULongLong(&handleOk,16);
    handleFile.close();
    if(!handleOk||!raw){stopChild();return 164;}
    target=reinterpret_cast<HWND>(raw);
    DWORD targetPid=0;
    const DWORD targetThread=GetWindowThreadProcessId(target,&targetPid);
    if(!targetThread||targetPid!=static_cast<DWORD>(child.processId())||targetPid==GetCurrentProcessId()){stopChild();return 165;}
    if(!waitForFile(readyFile,5000)){stopChild();return 167;}
    QFile ready(readyFile);
    if(!ready.open(QIODevice::ReadOnly)||ready.readAll().trimmed()!="ready"){stopChild();return 168;}
    QElapsedTimer focusWait;focusWait.start();
    while(focusWait.elapsed()<60000&&GetForegroundWindow()!=target){
        QCoreApplication::processEvents();QThread::msleep(50);
    }
    if(GetForegroundWindow()!=target){stopChild();return 169;}
    GUITHREADINFO before={};before.cbSize=sizeof(before);
    if(!GetGUIThreadInfo(targetThread,&before)||!before.hwndFocus){stopChild();return 170;}
    const HWND originalFocus=before.hwndFocus;
    const QString sample=QStringLiteral("语钥跨窗口输入验收-2026");
    if(!KeyInjector::releasePressedModifiers()||
       !KeyInjector::sendUnicodeText(sample,reinterpret_cast<quintptr>(target))){stopChild();return 172;}
    if(GetForegroundWindow()!=target){stopChild();return 173;}
    GUITHREADINFO after={};after.cbSize=sizeof(after);
    if(!GetGUIThreadInfo(targetThread,&after)||after.hwndFocus!=originalFocus){stopChild();return 174;}
    QElapsedTimer wait;wait.start();
    QString received;
    while(wait.elapsed()<3000){
        QFile output(textFile);
        if(output.open(QIODevice::ReadOnly))received=QString::fromUtf8(output.readAll());
        if(received==sample)break;
        QCoreApplication::processEvents();QThread::msleep(20);
    }
    stopChild();
    if(received!=sample)return 175;
    return 0;
}

static int runClipboardOutputFixture(bool replaceClipboardFromAnotherProcess = false) {
    if (CountClipboardFormats() != 0) return 326;
    QTemporaryDir profile;
    QTemporaryDir targetDirectory;
    if (!profile.isValid() || !targetDirectory.isValid() ||
        !Paths::selectDataDir(profile.path())) return 260;

    Settings::load();
    Settings::setDirectTextInput(false);
    Settings::setStopOutputOnWindowSwitch(true);
    Settings::setOutputDelayMs(0);

    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                QStringList{QStringLiteral("--input-target-fixture"), targetDirectory.path()});
    if (!child.waitForStarted(5000)) return 261;

    QProcess clipboardSetter;
    const QString setterFinishPath = targetDirectory.filePath("clipboard-setter.finish");
    HWND target = nullptr;
    auto stopChild = [&] {
        if (clipboardSetter.state() != QProcess::NotRunning) {
            writeFixtureFile(setterFinishPath, "finish");
            if (!clipboardSetter.waitForFinished(1500)) {
                clipboardSetter.terminate();
                if (!clipboardSetter.waitForFinished(1500)) clipboardSetter.kill();
            }
        }
        if (target) PostMessageW(target, WM_CLOSE, 0, 0);
        if (child.state() != QProcess::NotRunning && !child.waitForFinished(1500)) {
            child.terminate();
            if (!child.waitForFinished(1500)) child.kill();
        }
    };
    auto waitForFile = [&](const QString &path, int timeout) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeout) {
            if (QFileInfo::exists(path)) return true;
            if (child.state() == QProcess::NotRunning) return false;
            QCoreApplication::processEvents();
            QThread::msleep(20);
        }
        return QFileInfo::exists(path);
    };

    const QString hwndFile = targetDirectory.filePath("target.hwnd");
    const QString readyFile = targetDirectory.filePath("target.ready");
    const QString textFile = targetDirectory.filePath("target.txt");
    if (!waitForFile(hwndFile, 5000)) { stopChild(); return 262; }

    QFile handleFile(hwndFile);
    if (!handleFile.open(QIODevice::ReadOnly)) { stopChild(); return 263; }
    bool handleOk = false;
    const quintptr raw = handleFile.readAll().trimmed().toULongLong(&handleOk, 16);
    handleFile.close();
    if (!handleOk || !raw) { stopChild(); return 264; }
    target = reinterpret_cast<HWND>(raw);

    DWORD targetPid = 0;
    const DWORD targetThread = GetWindowThreadProcessId(target, &targetPid);
    if (!targetThread || targetPid != static_cast<DWORD>(child.processId()) ||
        targetPid == GetCurrentProcessId()) { stopChild(); return 265; }
    if (!waitForFile(readyFile, 5000)) { stopChild(); return 266; }

    QElapsedTimer focusWait;
    focusWait.start();
    while (focusWait.elapsed() < 15000 && GetForegroundWindow() != target) {
        QCoreApplication::processEvents();
        QThread::msleep(30);
    }
    if (GetForegroundWindow() != target) { stopChild(); return 267; }

    const QString sample = QStringLiteral("语钥默认粘贴\n  保留第二行缩进\n第三行 English 123");
    const QString external = QStringLiteral("R47-EXTERNAL-CLIPBOARD-OWNER");
    if (replaceClipboardFromAnotherProcess) {
        clipboardSetter.start(QCoreApplication::applicationFilePath(),
            QStringList{QStringLiteral("--clipboard-set-fixture"), targetDirectory.path()});
        if (!clipboardSetter.waitForStarted(5000)) { stopChild(); return 272; }
        const QString setterReadyPath = targetDirectory.filePath("clipboard-setter.ready");
        QElapsedTimer readyWait;
        readyWait.start();
        while (!QFileInfo::exists(setterReadyPath) && readyWait.elapsed() < 5000)
            QThread::msleep(2);
        if (!QFileInfo::exists(setterReadyPath)) { stopChild(); return 273; }
    }

    const QString originalText = QStringLiteral("LexKey fixture clipboard");
    const QString originalHtml = QStringLiteral("<b>LexKey fixture clipboard</b>");
    if (CountClipboardFormats() != 0) { stopChild(); return 326; }
    if (!replaceClipboardFromAnotherProcess) {
        auto *data = new QMimeData;
        data->setText(originalText);
        data->setHtml(originalHtml);
        QApplication::clipboard()->setMimeData(data);
    }
    OutputRunner::start(sample);
    if (replaceClipboardFromAnotherProcess) {
        const QString triggerPath = targetDirectory.filePath("clipboard-setter.trigger");
        const QString resultPath = targetDirectory.filePath("clipboard-setter.result");
        if (!writeFixtureFile(triggerPath, external.toUtf8())) { stopChild(); return 274; }

        // Hold this process's event loop so the 50 ms paste timer cannot run until
        // the separate clipboard-owner process confirms it has replaced the clipboard.
        QElapsedTimer takeoverWait;
        takeoverWait.start();
        while (!QFileInfo::exists(resultPath) && takeoverWait.elapsed() < 3000)
            QThread::msleep(2);
        if (!QFileInfo::exists(resultPath)) { stopChild(); return 275; }
        QFile takeoverResult(resultPath);
        if (!takeoverResult.open(QIODevice::ReadOnly) ||
            takeoverResult.readAll().trimmed() != QByteArray("ok")) { stopChild(); return 276; }

        QThread::msleep(80); // Ensure OutputRunner's 50 ms delay has elapsed before dispatching its timer.
        QElapsedTimer settle;
        settle.start();
        while (settle.elapsed() < 220) {
            QCoreApplication::processEvents();
            QThread::msleep(20);
        }

        QFile output(textFile);
        QString received;
        if (output.open(QIODevice::ReadOnly)) received = QString::fromUtf8(output.readAll());
        const QString clipboardText = QApplication::clipboard()->text();
        const bool clipboardStillOwnedByParent = QApplication::clipboard()->ownsClipboard();
        const bool targetStillForeground = GetForegroundWindow() == target;
        stopChild();
        if (!received.isEmpty()) return 277;
        if (clipboardText != external) return 278;
        if (clipboardStillOwnedByParent) return 279;
        if (!targetStillForeground) return 280;
        return 0;
    }
    QElapsedTimer outputWait;
    outputWait.start();
    QString received;
    while (outputWait.elapsed() < 4000) {
        QFile output(textFile);
        if (output.open(QIODevice::ReadOnly))
            received = QString::fromUtf8(output.readAll());
        const QMimeData *clipboard = QApplication::clipboard()->mimeData();
        if (received == sample && clipboard && clipboard->html() == originalHtml
            && clipboard->text() == originalText) break;
        QCoreApplication::processEvents();
        QThread::msleep(20);
    }

    const bool targetStillForeground = GetForegroundWindow() == target;
    stopChild();
    const QMimeData *clipboard = QApplication::clipboard()->mimeData();
    const bool restored = QApplication::clipboard()->ownsClipboard() && clipboard
        && clipboard->html() == originalHtml && clipboard->text() == originalText;
    if (restored) QApplication::clipboard()->clear();
    if (received != sample) return 270;
    if (!targetStillForeground) return 271;
    if (!restored) return 327;
    return 0;
}

// Two independent OS processes share only an explicitly supplied temporary test profile.
// Never invoke this fixture against the production data directory.
static int runDraftCrossProcessFixture(const QString &directory,const QString &phase){
    const QFileInfo location(directory);
    if(!location.isDir()||!location.isAbsolute()
       ||!QFileInfo::exists(QDir(directory).filePath(".lexkey-fixture-only"))
       ||!Paths::selectDataDir(directory))return 290;
    Settings::load();Settings::applyUiFont();
    GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
    auto *manage=window.findChild<QPushButton*>("phraseManage");
    if(!manage||groups.count()<1)return 291;
    manage->click();
    auto *dialog=window.findChild<QDialog*>("phraseManagerWindow");
    if(!dialog||!window.isManagingPhrases())return 292;
    auto *editor=dialog->findChild<QPlainTextEdit*>("managerPreview");
    auto *remark=dialog->findChild<QPlainTextEdit*>("managerRemark");
    auto *revert=dialog->findChild<QPushButton*>("managerRevert");
    if(!editor||!remark||!revert)return 293;
    const QString path=QDir(Paths::dataDir()).filePath("phrase-drafts.json");
    if(phase=="produce"){
        auto *add=dialog->findChild<QPushButton*>("managerAdd");
        if(!add||!add->isEnabled())return 294;
        add->click();
        editor->setPlainText("cross-process-new-draft");
        remark->setPlainText("persisted-before-exit");
        QJsonArray drafts;
        if(!DataFile::readArray(path,drafts)||drafts.size()!=1
           ||drafts.first().toObject().value("text").toString()!="cross-process-new-draft")return 295;
        // Deliberately leave without closing the manager, simulating an abnormal exit.
        return 0;
    }
    if(phase=="verify"){
        if(editor->toPlainText()!="cross-process-new-draft"
           ||remark->toPlainText()!="persisted-before-exit"||!revert->isEnabled())return 296;
        revert->click();
        QJsonArray drafts;
        if(!DataFile::readArray(path,drafts)||!drafts.isEmpty())return 297;
        return 0;
    }
    if(phase=="write-failure"){
        // Make the draft destination an existing directory: QSaveFile must fail without
        // touching the canonical phrase store or leaving a partial JSON replacement.
        QFile::remove(path);if(!QDir().mkdir(path))return 299;
        const QString phrasePath=Paths::phrasesFile();
        QFile before(phrasePath);if(!before.open(QIODevice::ReadOnly))return 300;
        const QByteArray canonical=before.readAll();before.close();
        auto *add=dialog->findChild<QPushButton*>("managerAdd");
        if(!add||!add->isEnabled())return 301;
        add->click();editor->setPlainText("must-survive-draft-write-failure");
        QFile after(phrasePath);if(!after.open(QIODevice::ReadOnly)||after.readAll()!=canonical)return 302;
        if(!QFileInfo(path).isDir())return 303;
        auto *status = dialog->findChild<QLabel *>("managerDraftStatus");
        auto *retry = dialog->findChild<QPushButton *>("managerRetryDraft");
        if (!status || !retry || status->isHidden() || retry->isHidden()
            || editor->toPlainText() != "must-survive-draft-write-failure") return 304;
        if (!QDir().rmdir(path)) return 305;
        retry->click();
        QJsonArray drafts;
        if (!status->isHidden() || !retry->isHidden() || !DataFile::readArray(path, drafts)
            || drafts.size() != 1
            || drafts.first().toObject().value("text").toString() != editor->toPlainText()) return 306;
        return 0;
    }
    return 298;
}
#endif // LEXKEY_ENABLE_FIXTURES

int main(int argc, char *argv[]) {
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--request-exit"){
        bool ok=false;const auto pid=QString::fromLocal8Bit(argv[2]).toULong(&ok);
        return ok&&SingleInstance::requestExitOfProcess(pid)?0:87;
    }
#ifdef LEXKEY_ENABLE_FIXTURES
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--exit-event-fixture"){
        QApplication app(argc,argv);
        HANDLE event=SingleInstance::createExitRequestEvent();
        if(!event)return 420;
        QProcess child;child.start(QCoreApplication::applicationFilePath(),{"--request-exit",QString::number(GetCurrentProcessId())});
        const bool delivered=child.waitForFinished(5000)&&child.exitCode()==0&&WaitForSingleObject(event,1000)==WAIT_OBJECT_0;
        CloseHandle(event);return delivered?0:421;
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--feedback-ui-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 10;
        Settings::load();Settings::applyUiFont();
        const QDir out(QString::fromLocal8Bit(argv[2]));
        QMessageBox message(QMessageBox::Question,QStringLiteral("确认"),QStringLiteral("确认测试"),QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel);
        if(message.button(QMessageBox::Yes)->text()!=QStringLiteral("是")||message.button(QMessageBox::No)->text()!=QStringLiteral("否")||message.button(QMessageBox::Cancel)->text()!=QStringLiteral("取消"))return 11;
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        groups.reset({{QStringLiteral("测试甲"),32,1},{QStringLiteral("测试乙"),40,1},{QStringLiteral("测试丙"),48,1}});
        auto *list=window.phraseList();list->clear();
        auto *a=PhraseItem::create("synthetic-a","A",groups.name(0),"");
        auto *b=PhraseItem::create("synthetic-b","B",groups.name(1),"");
        auto *c=PhraseItem::create("synthetic-c","C",groups.name(1),"");
        b->setData(PhraseRole::Favorite,true);list->addItem(a);list->addItem(b);list->addItem(c);
        window.commitPhraseChanges();
        window.show();app.processEvents();
        auto *tabs=window.findChild<QTabBar*>("phraseGroupTabs");
        // Resetting a synthetic GroupModel directly bypasses normal add-group signals.
        groups.move(0,2);groups.move(2,0);
        if(!tabs||tabs->count()!=5||!tabs->isVisible())return 12;
        window.groupPanel()->show();app.processEvents();
        GroupPanelWindow *sidebar=nullptr;
        for(auto *top:QApplication::topLevelWidgets())if(auto *v=qobject_cast<GroupPanelWindow*>(top))sidebar=v;
        if(!sidebar||!sidebar->isVisible()||sidebar->count()!=5||tabs->isVisible()||sidebar->width()<190)return 13;
        if(qAbs(sidebar->frameGeometry().height()-window.frameGeometry().height())>2)return 36;
        if(qAbs(sidebar->frameGeometry().top()-window.frameGeometry().top())>2)return 37;
        const auto initial=PhraseStore::toJson(*list,groups);
        if(GroupDragPreview::sourceRow(2,2,4)!=3||GroupDragPreview::sourceRow(3,2,4)!=4||
           GroupDragPreview::sourceRow(4,2,4)!=2||GroupDragPreview::sourceRow(2,4,2)!=4||
           GroupDragPreview::sourceRow(3,4,2)!=2||GroupDragPreview::sourceRow(4,4,2)!=3||
           GroupDragPreview::sourceRow(0,2,4)!=0||GroupDragPreview::sourceRow(1,4,2)!=1)return 38;
        GroupDragPreview::set(sidebar,2,4);app.processEvents();
        if(!sidebar->grab().save(out.filePath("feedback-drag-preview.png"))||PhraseStore::toJson(*list,groups)!=initial)return 39;
        GroupDragPreview::clear(sidebar);
        if(sidebar->item(0)->text()!=QStringLiteral("全部")||sidebar->item(1)->text()!=QStringLiteral("收藏")||
           (sidebar->item(0)->flags()&Qt::ItemIsDragEnabled)||(sidebar->item(1)->flags()&Qt::ItemIsDragEnabled))return 14;
        auto choose=[&](int row){
            sidebar->setCurrentRow(row);
            return QMetaObject::invokeMethod(sidebar,"itemClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,sidebar->item(row)));
        };
        if(!choose(0)||a->isHidden()||b->isHidden()||c->isHidden()||window.phraseScope()!=1)return 15;
        if(!choose(1)||!a->isHidden()||b->isHidden()||!c->isHidden()||window.phraseScope()!=2)return 16;
        if(!choose(3)||groups.currentIndex()!=1||a->isHidden()==false||b->isHidden()||c->isHidden()||window.phraseScope()!=0)return 17;
        const QString picked=groups.currentName();
        if(!QMetaObject::invokeMethod(sidebar,"groupDragged",Qt::DirectConnection,Q_ARG(int,3),Q_ARG(int,4)))return 18;
        if(groups.name(2)!=picked||groups.currentName()!=picked||sidebar->item(4)->text()!=picked)return 19;
        QMetaObject::invokeMethod(sidebar,"groupDragged",Qt::DirectConnection,Q_ARG(int,4),Q_ARG(int,1));
        if(groups.name(2)!=picked)return 20;
        if(!sidebar->grab().save(out.filePath("feedback-sidebar.png"))||!window.grab().save(out.filePath("feedback-quick.png")))return 21;
        window.groupPanel()->hide();app.processEvents();if(!tabs->isVisible())return 22;
        auto *manage=window.findChild<QPushButton*>("phraseManage");if(!manage)return 23;
        manage->click();app.processEvents();
        auto *dlg=window.findChild<QDialog*>("phraseManagerWindow");
        if(!dlg)return 24;
        auto *nav=dlg->findChild<QListView*>("managerGroups");auto *items=dlg->findChild<QListView*>("managerItems");
        if(!nav||!items||nav->minimumWidth()<180||!nav->dragEnabled()||items->selectionMode()!=QAbstractItemView::ExtendedSelection||items->dragEnabled())return 25;
        auto *model=nav->model();
        if(model->moveRow({},0,{},4)||model->moveRow({},4,{},1))return 26;
        if(!model->moveRow({},4,{},2)||groups.name(0)!=picked||nav->currentIndex().data().toString()!=picked)return 27;
        if(items->model()->rowCount()!=2)return 28;
        items->selectionModel()->select(items->model()->index(0,0),QItemSelectionModel::ClearAndSelect);
        items->selectionModel()->select(items->model()->index(1,0),QItemSelectionModel::Select);
        if(items->selectionModel()->selectedRows().size()!=2)return 29;
        if(!dlg->grab().save(out.filePath("feedback-manager.png")))return 30;
        QListWidget loaded;GroupModel readBack;PhraseStore::load(loaded,readBack);
        if(readBack.name(0)!=picked||readBack.count()!=3||loaded.count()!=3)return 31;
        if(PhraseStore::toJson(loaded,readBack)!=PhraseStore::toJson(*list,groups))return 32;
        const auto originalOrder=PhraseStore::toJson(*list,groups);
        const auto path=Paths::phrasesFile(),saved=path+".feedback-test";
        if(!QFile::rename(path,saved)||!QDir().mkdir(path))return 34;
        bool warned=false;
        QTimer::singleShot(0,&window,[&]{
            if(auto *m=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
                warned=m->windowTitle()==QStringLiteral("分组排序失败");m->accept();
            }
        });
        const bool rejected=!model->moveRow({},2,{},5);
        const bool restored=QDir().rmdir(path)&&QFile::rename(saved,path);
        if(!rejected||!warned||!restored||PhraseStore::toJson(*list,groups)!=originalOrder)return 35;
        dlg->reject();window.hide();
        const auto proof=QJsonObject{{"group_reorder_failure_preserves_order",true},{"standard_buttons_zh",true},{"sidebar_scope_and_no_duplicate_tabs",true},{"special_rows_fixed",true},{"sidebar_reorder_persistence",true},{"manager_reorder_persistence",true},{"phrase_multiselect_unchanged",true},{"saved_library_unchanged_except_order",true}};
        return writeFixtureFile(out.filePath("feedback-ui-proof.json"),QJsonDocument(proof).toJson())?0:33;
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--maint-import-ui-fixture"){
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication app(argc,argv);
        QTemporaryDir profile,external;
        if(!profile.isValid()||!external.isValid()||!Paths::selectDataDir(profile.path()))return 70;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        const QString group=groups.currentName();
        auto *list=window.phraseList();
        auto *target=PhraseItem::create("old body\nold tail","same",group,"Ctrl+Shift+F8");
        PhraseItem::setSearchAlias(target,"old alias");target->setData(PhraseRole::Favorite,true);
        target->setData(PhraseRole::InvocationCount,12);list->addItem(target);
        if(!PhraseStore::save(*list,groups))return 71;
        GroupModel incomingGroups;incomingGroups.reset({{group,40,1},{"fixture-new",48,3},{"fixture-empty",56,4}});
        QListWidget incoming;
        auto *replacement=PhraseItem::create("new body\nnew tail","same",group,"Ctrl+Alt+F9");
        PhraseItem::setSearchAlias(replacement,"new alias");replacement->setData(PhraseRole::Favorite,false);
        incoming.addItem(replacement);
        for(int i=0;i<61;++i)incoming.addItem(PhraseItem::create(QString("body-%1\nfull tail-%1").arg(i),QString("name-%1").arg(i),"fixture-new",""));
        QString error;
        const auto json=external.filePath("incoming.json"),xlsx=external.filePath("incoming.xlsx");
        if(!AssetTransfer::write(json,incoming,incomingGroups,error)||!AssetTransfer::write(xlsx,incoming,incomingGroups,error))return 72;
        QList<AssetTransfer::Row> probeRows;QList<AssetTransfer::GroupLayout> probeLayouts;
        if(!AssetTransfer::read(xlsx,probeRows,error,&probeLayouts)||probeRows.size()!=62||probeLayouts.size()!=3){qWarning("XLSX precheck: %s",qPrintable(error));return 91;}
        const auto before=PhraseStore::toJson(*list,groups);
        const int countBefore=list->count(),groupsBefore=groups.count();
        const QDir out(QString::fromLocal8Bit(argv[2]));
        auto trace=[&](const QString &line){
            QFile f(out.filePath("import-driver-trace.txt"));
            if(f.open(QIODevice::WriteOnly|QIODevice::Append))f.write((line+"\n").toUtf8());
        };
        auto exercise=[&](const QString &path,bool commit){
            trace(QString("start commit=%1 path=%2").arg(commit).arg(path));
            int phase=0;bool verified=false,completion=false;QElapsedTimer elapsed;elapsed.start();
            QTimer driver;driver.setInterval(30);
            QObject::connect(&driver,&QTimer::timeout,&app,[&]{
                auto *active=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!active)return;
                if(elapsed.elapsed()>8000){trace(QString("timeout phase=%1 dialog=%2 title=%3").arg(phase).arg(active->objectName(),active->windowTitle()));active->reject();return;}
                if(phase==1){
                    if(auto *m=qobject_cast<QMessageBox*>(active)){trace("error: "+m->text());m->reject();return;}
                }
                if(phase==0){
                    auto *file=qobject_cast<QFileDialog*>(active);if(!file)return;
                    auto *name=file->findChild<QLineEdit*>("fileNameEdit");
                    if(!name){trace("missing filename editor");active->reject();return;}
                    name->setText(QDir::toNativeSeparators(path));
                    if(file->selectedFiles().isEmpty()||QDir::cleanPath(file->selectedFiles().first())!=QDir::cleanPath(path)){
                        trace("selection mismatch: "+file->selectedFiles().join("|"));return;
                    }
                    phase=1;trace("selected "+file->selectedFiles().join("|"));QMetaObject::invokeMethod(file,"accept",Qt::DirectConnection);return;
                }
                if(phase==1&&active->objectName()=="assetImportPreview"){
                    phase=2;trace("preview opened");
                    auto *merge=active->findChild<QCheckBox*>("assetImportMerge");
                    auto *entries=active->findChild<QListWidget*>("assetChangeList");
                    auto *detail=active->findChild<QPlainTextEdit*>("assetChangeDetail");
                    auto *buttons=active->findChild<QDialogButtonBox*>();
                    if(!merge||!entries||!detail||!buttons||merge->isChecked()||entries->count()!=64){trace(QString("default preview count=%1").arg(entries?entries->count():-1));active->reject();return;}
                    if(!entries->item(0)->text().contains(QStringLiteral("新增"))){active->reject();return;}
                    merge->setChecked(true);
                    if(entries->count()!=64||!entries->item(0)->text().contains(QStringLiteral("更新"))||
                       !detail->toPlainText().contains("old tail")||!detail->toPlainText().contains("new tail")||
                       !detail->toPlainText().contains("old alias")||!detail->toPlainText().contains("new alias")||
                       !detail->toPlainText().contains(QStringLiteral("是 → 否"))){active->reject();return;}
                    entries->setCurrentRow(61);
                    if(!detail->toPlainText().contains("full tail-60")){active->reject();return;}
                    entries->setCurrentRow(63);
                    if(!detail->toPlainText().contains("fixture-empty")||!detail->toPlainText().contains(QStringLiteral("列数：4"))){active->reject();return;}
                    entries->setCurrentRow(0);
                    verified=PhraseStore::toJson(*list,groups)==before&&active->grab().save(out.filePath(commit?"maint-full-import-xlsx.png":"maint-full-import-json.png"));
                    if(commit&&verified)buttons->button(QDialogButtonBox::Save)->click();else active->reject();
                    return;
                }
                if(phase==2&&commit){
                    auto *message=qobject_cast<QMessageBox*>(active);if(!message)return;
                    completion=message->windowTitle()==QStringLiteral("导入完成")&&message->text().contains(QStringLiteral("调用历史未导入"));
                    phase=3;trace("commit message: "+message->windowTitle());message->accept();
                }
            });
            driver.start();window.importPhraseAssets();driver.stop();
            trace(QString("end commit=%1 phase=%2 verified=%3 completion=%4").arg(commit).arg(phase).arg(verified).arg(completion));
            return verified&&(!commit||completion);
        };
        if(!exercise(json,false)||PhraseStore::toJson(*list,groups)!=before)return 73;
        if(!exercise(xlsx,true))return 74;
        if(list->count()!=countBefore+61||groups.count()!=groupsBefore+2||PhraseItem::text(target)!="new body\nnew tail"||
           PhraseItem::searchAlias(target)!="new alias"||target->data(PhraseRole::Favorite).toBool()||
           PhraseItem::hotkey(target)!="Ctrl+Shift+F8"||PhraseItem::invocationCount(target)!=12)return 75;
        QListWidget loaded;GroupModel loadedGroups;PhraseStore::load(loaded,loadedGroups);
        if(PhraseStore::toJson(loaded,loadedGroups)!=PhraseStore::toJson(*list,groups))return 76;
        // Ordinary backup warning is reachable and cancellation never opens a save picker.
        SettingsWindow settings(nullptr,&window,hotkeys);
        QPushButton *exportButton=nullptr;
        for(auto *b:settings.findChildren<QPushButton*>())if(b->text()==QStringLiteral("导出备份")){exportButton=b;break;}
        if(!exportButton)return 77;
        bool warned=false;QTimer::singleShot(0,&app,[&]{
            auto *m=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if(!m)return;
            warned=m->text().contains(QStringLiteral("明文"))&&m->text().contains(QStringLiteral("不含加密密码箱"));
            m->button(QMessageBox::Cancel)->click();
        });
        exportButton->click();
        if(!warned)return 78;
        const auto proof=QJsonObject{{"json_cancel_unchanged",true},{"xlsx_confirm_and_reload",true},{"all_62_records_selectable",true},{"metadata_diff",true},{"empty_group_detail",true},{"shortcuts_and_usage_preserved",true},{"plaintext_warning_cancel",true}};
        return writeFixtureFile(out.filePath("maint-import-ui-proof.json"),QJsonDocument(proof).toJson())?0:79;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--asset-transfer-fixture"){
        QApplication app(argc,argv);QTemporaryDir profile,output;
        if(!profile.isValid()||!output.isValid()||!Paths::selectDataDir(profile.path()))return 422;
        Settings::load();GroupModel groups;groups.reset({{"A",32,1},{"B",40,2},{"Empty",56,4}});
        QListWidget list;
        auto *item=PhraseItem::create("old","same","A","Ctrl+Shift+F8");
        PhraseItem::setSearchAlias(item,"keep");item->setData(PhraseRole::Favorite,true);item->setData(PhraseRole::InvocationCount,12);list.addItem(item);
        auto *other=PhraseItem::create("=1+1","literal","B","");list.addItem(other);
        if(!PhraseStore::save(list,groups))return 423;
        using namespace AssetTransfer;
        QString error;const auto xlsx=output.filePath("assets.xlsx"),json=output.filePath("assets.json");
        if(!write(xlsx,list,groups,error)||!write(json,list,groups,error)){
            writeFixtureFile(QDir(QCoreApplication::applicationDirPath()).filePath("asset-error.txt"),error.toUtf8());return 424;
        }
        QXlsx::Document doc(xlsx);
        if(!doc.load()||!doc.selectSheet(QStringLiteral("短语")))return 425;
        auto cell=doc.cellAt(3,3);if(!cell||cell->hasFormula()||cell->value().toString()!="=1+1")return 426;
        if(!doc.selectSheet(QStringLiteral("分组"))||doc.read(3,1).toString()!="B")return 427;
        QList<Row> rows;
        if(!read(xlsx,rows,error)||rows.size()!=2||rows[0].alias!="keep"||!rows[0].favorite||rows[1].body!="=1+1"){
            writeFixtureFile(QDir(QCoreApplication::applicationDirPath()).filePath("asset-error.txt"),error.toUtf8());return 428;
        }
        if(!read(json,rows,error)||rows.size()!=2)return 429;
        // Construct controlled malformed copies of our synthetic XLSX, never open user files.
        auto hostile=[&](const QString &name,const QByteArray &columns,const QByteArray &extra,const QString &expected){
            const auto file=output.filePath(name+".xlsx");
            QZipReader input(xlsx);QZipWriter writer(file);
            bool changed=false;
            for(const auto &entry:input.fileInfoList()){
                if(!entry.isFile)continue;
                auto bytes=input.fileData(entry.filePath);
                if(entry.filePath=="xl/worksheets/sheet1.xml"){
                    const auto start=bytes.indexOf("<cols>");
                    const auto end=bytes.indexOf("</cols>",start);
                    if(start<0||end<0)return false;
                    if(!columns.isEmpty())bytes.replace(start,end+7-start,columns);
                    if(!extra.isEmpty()){
                        const auto pos=bytes.indexOf("</worksheet>");
                        if(pos<0)return false;
                        bytes.insert(pos,extra);
                    }
                    changed=true;
                }
                writer.addFile(entry.filePath,bytes);
            }
            writer.close();if(!changed||writer.status()!=QZipWriter::NoError)return false;
            QList<Row> rejected;QList<GroupLayout> rejectedLayouts;QString why;
            return !read(file,rejected,why,&rejectedLayouts)&&rejected.isEmpty()&&rejectedLayouts.isEmpty()&&why.contains(expected);
        };
        const auto rangeError=QStringLiteral("列范围");
        if(!hostile("huge-columns","<cols><col min=\"1\" max=\"2147483647\"/></cols>",{},rangeError))return 447;
        if(!hostile("negative-columns","<cols><col min=\"-1\" max=\"7\"/></cols>",{},rangeError))return 448;
        if(!hostile("inverted-columns","<cols><col min=\"7\" max=\"1\"/></cols>",{},rangeError))return 449;
        QByteArray over="<cols>";for(int i=0;i<5;++i)over+="<col min=\"1\" max=\"16384\"/>";over+="</cols>";
        if(!hostile("repeated-columns",over,{},rangeError))return 450;
        QByteArray nested;for(int i=0;i<65;++i)nested+="<extension>";for(int i=0;i<65;++i)nested+="</extension>";
        if(!hostile("deep-xml",{},nested,QStringLiteral("结构过深")))return 451;
        QList<GroupLayout> layouts;
        if(!read(xlsx,rows,error,&layouts)||layouts.size()!=3||layouts[2].name!="Empty"||layouts[2].height!=56||layouts[2].columns!=4)return 438;
        if(!read(json,rows,error,&layouts)||layouts.size()!=3||!rows[1].hasAlias||!rows[1].hasFavorite)return 439;
        const QString legacy=output.filePath("legacy.json");
        if(!writeFixtureFile(legacy,R"({"groups":[{"group":"A","phrases":[{"remark":"same","text":"new"}]},{"group":"Extra","item_height":48,"columns":3,"phrases":[]}]})"))return 440;
        if(!read(legacy,rows,error,&layouts)||rows.size()!=1||rows[0].hasAlias||rows[0].hasFavorite)return 441;
        const auto existing=snapshot(list);
        auto emptyPlan=plan(existing,{"A","B","Empty"},{},true,{{"Extra",48,3},{"A",90,10}});
        if(!emptyPlan.error.isEmpty()||emptyPlan.groups!=QStringList{"Extra"}||!emptyPlan.changes.isEmpty())return 442;
        if(!apply(list,groups,emptyPlan,error)||groups.count()!=4||groups.itemHeight(3)!=48||groups.columns(3)!=3||groups.itemHeight(0)!=32)return 443;
        auto legacyPlan=plan(existing,{"A","B","Empty","Extra"},rows,true,layouts);
        if(legacyPlan.updated!=1||legacyPlan.changes.first().row.alias!="keep"||!legacyPlan.changes.first().row.favorite)return 444;
        if(!read(json,rows,error))return 445;
        if(write(profile.filePath("forbidden.json"),list,groups,error))return 446;
        auto p=plan(existing,{"A","B"},{{"A","same","new",{},false,false,false},{"C","added","new entry","newalias",true,true,true}},true);
        if(!p.error.isEmpty()||p.updated!=1||p.added!=1||p.groups!=QStringList{"C"})return 430;
        const auto conflict=plan(existing,{"A","B"},{{"A","same","one"},{"A","same","two"}},true);
        if(conflict.error.isEmpty()||!conflict.changes.isEmpty())return 431;
        const auto duplicate=plan(existing,{"A","B"},rows,false);
        if(!duplicate.error.isEmpty()||!duplicate.changes.isEmpty()||duplicate.skipped!=2)return 432;
        const auto path=Paths::phrasesFile(),backup=path+".fixture";
        if(!QFile::rename(path,backup)||!QDir().mkdir(path))return 433;
        const bool refused=!apply(list,groups,p,error);
        if(!QDir().rmdir(path)||!QFile::rename(backup,path)||!refused||list.count()!=2||groups.count()!=4||PhraseItem::text(item)!="old"||PhraseItem::searchAlias(item)!="keep")return 434;
        if(!apply(list,groups,p,error)||groups.count()!=5||list.count()!=3||PhraseItem::text(item)!="new"||PhraseItem::searchAlias(item)!="keep"||!item->data(PhraseRole::Favorite).toBool()||PhraseItem::hotkey(item)!="Ctrl+Shift+F8"||PhraseItem::invocationCount(item)!=12)return 435;
        QListWidget loaded;GroupModel loadedGroups;PhraseStore::load(loaded,loadedGroups);
        if(loadedGroups.count()!=5||loaded.count()!=3||loadedGroups.itemHeight(3)!=48||loadedGroups.columns(3)!=3)return 436;
        const auto proof=QJsonObject{{"xlsx_roundtrip",true},{"json_roundtrip",true},{"literal_formula_text",true},{"group_layout_export",true},{"cross_group_merge",true},{"conflict_refusal",true},{"duplicate_skip",true},{"rollback",true},{"shortcut_history_preserved",true},{"empty_group_layout_roundtrip",true},{"legacy_missing_metadata_preserved",true},{"profile_export_refused",true},{"malformed_column_ranges_refused",true},{"column_expansion_budget",true},{"xml_depth_budget",true}};
        return writeFixtureFile(QDir(QCoreApplication::applicationDirPath()).filePath("asset-transfer-result.json"),QJsonDocument(proof).toJson())?0:437;
    }
    if(argc==4&&QString::fromLocal8Bit(argv[1])=="--draft-cross-process-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runDraftCrossProcessFixture(QString::fromLocal8Bit(argv[2]),QString::fromLocal8Bit(argv[3]));
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--input-target-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runInputTargetFixture(QString::fromLocal8Bit(argv[2]));
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--quick-search-hotkey-fixture"){
        QApplication app(argc,argv);
        GlobalHotkey hotkey(QStringLiteral("Ctrl+Alt+Space"),false);
        return hotkey.setRegistered(true) ? 0 : 230;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--quick-search-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runQuickSearchFixture();
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--quick-search-output-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runQuickSearchOutputFixture();
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--desktop-fill-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runDesktopFillFixture();
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--clipboard-set-fixture"){
        QApplication app(argc,argv);
        return runClipboardSetterFixture(QString::fromLocal8Bit(argv[2]));
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--clipboard-output-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runClipboardOutputFixture();
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--clipboard-output-race-fixture"){
        QApplication app(argc,argv);configureUiFont();
        return runClipboardOutputFixture(true);
    }
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--vault-self-test") return Vault::selfTest();
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--fixture-test") { QApplication app(argc, argv); configureUiFont(); return VaultDialog::fixtureTest(); }
    if (argc==3 && QString::fromLocal8Bit(argv[1])=="--visual-review-fixture") {
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 310;
        Settings::load();Settings::applyUiFont();
        const QDir out(QString::fromLocal8Bit(argv[2]));
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        window.appendPhrasesToGroup(groups.currentName(),QStringList{
            QStringLiteral("您好，感谢您的来信。"),QStringLiteral("请确认以下信息后回复。"),QStringLiteral("项目进展：已完成第一轮检查。")});
        window.show();app.processEvents();
        auto save=[&](QWidget *w,const QString &name){app.processEvents();return w&&w->grab().save(out.filePath(name+".png"));};
        if(!save(&window,"main-populated"))return 311;
        auto *manage=window.findChild<QPushButton*>("phraseManage");
        if(!manage)return 312;
        manage->click();app.processEvents();
        auto *manager=window.findChild<QDialog*>("phraseManagerWindow");
        if(!manager||!manager->isVisible()||!save(manager,"manager"))return 313;
        showAdvancedInputHelp(manager);app.processEvents();
        auto *help=manager->findChild<QWidget*>("advancedInputHelp");
        if(!help||!save(help,"advanced-help"))return 314;
        help->close();app.processEvents();manager->close();app.processEvents();
        window.quickSearchFromHotkey();app.processEvents();
        if(!save(window.quickSearchPaletteDialog(),"quick-search"))return 315;
        window.dismissQuickSearchPalette(false);
        window.summonVault();app.processEvents();
        if(!save(&window,"vault-locked"))return 316;
        VaultDialog::lock();app.processEvents();BrowseHook::stop();
        return 0;
    }
    if (argc==3 && QString::fromLocal8Bit(argv[1])=="--typography-fixture") {
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 210;
        QJsonObject oldStyle{{"ui_font_family",""},{"ui_font_size",10}};
        Settings::upgrade(oldStyle);
        if(oldStyle.value("ui_font_size").toInt()!=11)return 211;
        oldStyle["ui_font_size"]=10; Settings::upgrade(oldStyle);
        if(oldStyle.value("ui_font_size").toInt()!=10)return 212;
        Settings::load();Settings::applyUiFont();
        if(Settings::uiFontSize()!=13||QApplication::font().pointSize()!=13)return 213;
        GroupModel groups; HotkeyRegistry hotkeys; MainWindow window(groups,hotkeys);
        window.show(); app.processEvents();
        auto *add=window.findChild<QPushButton*>("phraseAction");
        auto *freq=window.findChild<QPushButton*>("phraseFrequent");
        auto *tab=window.findChild<QPushButton*>("phrasePageTab");
        auto *search=window.searchBox();
        if(!add||!freq||!tab||!search||add->parentWidget()!=search->parentWidget()||!add->isVisible()||!freq->isVisible())return 214;
        if(add->geometry().intersects(search->geometry())||add->geometry().intersects(freq->geometry())||tab->parentWidget()==search->parentWidget())return 215;
        if(add->width()<add->fontMetrics().horizontalAdvance(add->text())||freq->width()<freq->fontMetrics().horizontalAdvance(freq->text()))return 219;
        const QDir dst(QString::fromLocal8Bit(argv[2]));
        if(!window.grab().save(dst.filePath("main.png")))return 216;
        SettingsWindow settings(nullptr,&window,hotkeys);
        settings.show(); app.processEvents();
        auto *pages=settings.findChild<QTabWidget*>("settingsTabs");
        if(!pages||pages->count()!=5)return 217;
        const QRect area=settings.screen()->availableGeometry();
        const QRect frame=settings.frameGeometry();
        auto *apply=settings.findChild<QPushButton*>("settingsApplyButton");
        if(!area.contains(frame)||!apply||!apply->isVisible()||
           !settings.rect().contains(QRect(apply->mapTo(&settings,QPoint(0,0)),apply->size())))return 228;
        for(int page=0;page<pages->count();++page){
            pages->setCurrentIndex(page);app.processEvents();
            auto *scroll=qobject_cast<QScrollArea*>(pages->currentWidget());
            if(!scroll||scroll->viewport()->height()<1||!scroll->widget())return 229;
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            if(scroll->verticalScrollBar()->value()!=scroll->verticalScrollBar()->maximum())return 230;
            scroll->verticalScrollBar()->setValue(0);
        }
        const QJsonObject screenProof{{"available_width",area.width()},{"available_height",area.height()},
          {"frame_width",frame.width()},{"frame_height",frame.height()},{"dpr",settings.devicePixelRatioF()},
          {"frame_inside_screen",true},{"footer_visible",true},{"scroll_pages",5}};
        if(!writeFixtureFile(dst.filePath("screen-proof.json"),QJsonDocument(screenProof).toJson()))return 231;
        pages->setCurrentIndex(1); app.processEvents();
        if(!settings.grab().save(dst.filePath("appearance.png")))return 218;
        BrowseHook::stop();
        return 0;
    }

    if (argc==3 && QString::fromLocal8Bit(argv[1])=="--close-policy-fixture") {
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 260;
        Settings::load(); Settings::applyUiFont();
        if(Settings::askBeforeClose() || QApplication::font().weight()!=QFont::Medium)return 261;
        Settings::setAskBeforeClose(true);
        GroupModel groups; HotkeyRegistry hotkeys; MainWindow window(groups,hotkeys);
        window.show(); app.processEvents();
        int exits=0;
        QObject::connect(&window,&MainWindow::exitRequested,&app,[&]{++exits;});
        const QDir out(QString::fromLocal8Bit(argv[2]));
        auto choose=[&](const char *name, bool remember, bool saveImage){
            QTimer::singleShot(0,&window,[&,name,remember,saveImage]{
                auto *box=window.findChild<QMessageBox*>("closeChoiceDialog");
                if(!box){app.exit(262);return;}
                auto *rememberBox=box->findChild<QCheckBox*>("closeChoiceRemember");
                auto *button=box->findChild<QPushButton*>(name);
                if(!rememberBox||!button){box->reject();return;}
                if(saveImage)box->grab().save(out.filePath("close-choice.png"));
                rememberBox->setChecked(remember);
                button->click();
            });
            window.close();
            app.processEvents();
        };
        choose("closeChoiceCancel",true,true);
        if(!Settings::askBeforeClose()||exits||!window.isVisible())return 263;
        if(QSystemTrayIcon::isSystemTrayAvailable()){
            choose("closeChoiceTray",true,false);
            if(Settings::askBeforeClose()||!Settings::closeToTray()||exits||window.isVisible())return 264;
            window.show(); window.close();
            if(exits||window.isVisible())return 265;
            window.show();
        }
        Settings::setAskBeforeClose(true);
        choose("closeChoiceQuit",true,false);
        if(Settings::askBeforeClose()||Settings::closeToTray()||exits!=1)return 266;
        Settings::load();
        if(Settings::askBeforeClose()||Settings::closeToTray())return 267;
        SettingsWindow settings(nullptr,&window,hotkeys);
        auto *ask=settings.findChild<QCheckBox*>("askBeforeCloseCheck");
        auto *apply=settings.findChild<QPushButton*>("settingsApplyButton");
        if(!ask||!apply||ask->isChecked())return 268;
        auto *saveStatus = settings.findChild<QLabel *>("settingsSaveStatus");
        const QString settingsPath = Paths::settingsFile();
        const QString savedSettings = settingsPath + QStringLiteral(".fixture-original");
        if (!saveStatus || !QFile::rename(settingsPath, savedSettings) || !QDir().mkdir(settingsPath)) return 307;
        ask->setChecked(true);
        apply->click();
        if (saveStatus->isHidden() || !apply->isEnabled() || !ask->isChecked()) return 308;
        if (!QDir().rmdir(settingsPath)) return 309;
        apply->click();
        if (!saveStatus->isHidden() || apply->isEnabled()) return 320;
        Settings::load();
        if(!Settings::askBeforeClose())return 269;
        choose("closeChoiceCancel",false,false);
        if(!Settings::askBeforeClose()||exits!=1)return 270;
        BrowseHook::stop();
        return 0;
    }

    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--named-merge-fixture") {
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 380;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        const auto group=groups.currentName();
        auto *list=window.phraseList();
        window.appendPhrasesToGroup(group,{"merge-old","merge-duplicate-one","merge-duplicate-two"});
        QListWidgetItem *target=nullptr;
        for(int i=0;i<list->count();++i){
            auto *item=list->item(i);
            if(PhraseItem::text(item)=="merge-old"){target=item;PhraseItem::setRemark(item,"unique");PhraseItem::setSearchAlias(item,"keep-alias");item->setData(PhraseRole::Favorite,true);}
            if(PhraseItem::text(item).startsWith("merge-duplicate-"))PhraseItem::setRemark(item,"ambiguous");
        }
        if(!target)return 381;
        const auto originalHotkey=target->data(PhraseRole::Hotkey);
        const int before=list->count();
        bool staged=false;
        QTimer::singleShot(0,&app,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            auto *paste=dialog->findChild<QPushButton*>("batchPasteMany");
            auto *csv=dialog->findChild<QCheckBox*>("batchImportCsv");
            auto *merge=dialog->findChild<QCheckBox*>("batchImportMergeNamed");
            auto *input=dialog->findChild<QPlainTextEdit*>("batchImportText");
            auto *confirm=dialog->findChild<QPushButton*>("batchImportConfirm");
            auto *rows=dialog->findChild<QListWidget*>("batchPhraseRows");
            auto *body=dialog->findChild<QPlainTextEdit*>("batchPhraseBody");
            auto *save=dialog->findChild<QPushButton*>("batchPhraseSave");
            if(!paste||!csv||!merge||!input||!confirm||!rows||!body||!save){dialog->reject();return;}
            const int originalRows=rows->count();
            paste->click();csv->setChecked(true);merge->setChecked(true);
            input->setPlainText("unique,merge-new\nambiguous,unsafe");
            if(confirm->isEnabled()){dialog->reject();return;}
            input->setPlainText("unique,merge-new\nunique,merge-new\nnew,merge-added");
            if(!confirm->isEnabled()||PhraseItem::text(target)!="merge-old"){dialog->reject();return;}
            if(!dialog->grab().save(QDir(QString::fromLocal8Bit(argv[2])).filePath("named-merge-preview.png"))){dialog->reject();return;}
            auto *diff=dialog->findChild<QPushButton*>("batchImportDiff");
            if(!diff||!diff->isEnabled()){dialog->reject();return;}
            bool reviewed=false;
            QTimer::singleShot(0,&app,[&]{
                auto *review=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!review||review==dialog)return;
                auto *entries=review->findChild<QListWidget*>();
                auto *detail=review->findChild<QPlainTextEdit*>();
                if(entries&&detail&&entries->count()==2&&detail->toPlainText().contains("merge-old")&&detail->toPlainText().contains("merge-new")){
                    entries->setCurrentRow(1);
                    reviewed=detail->toPlainText().contains("merge-added")&&PhraseItem::text(target)=="merge-old";
                    review->grab().save(QDir(QString::fromLocal8Bit(argv[2])).filePath("maint-batch-diff.png"));
                }
                review->accept();
            });
            diff->click();
            if(!reviewed){dialog->reject();return;}
            confirm->click();
            if(rows->count()!=originalRows+1||body->toPlainText()!="merge-new"||PhraseItem::text(target)!="merge-old"){dialog->reject();return;}
            auto *pending=dialog->findChild<QPushButton*>("batchPendingReview");
            if(!pending||!pending->isEnabled()){dialog->reject();return;}
            bool pendingReviewed=false;
            QTimer::singleShot(0,&app,[&]{
                auto *review=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!review||review==dialog)return;
                auto *entries=review->findChild<QListWidget*>("batchPendingEntries");
                auto *detail=review->findChild<QPlainTextEdit*>("batchPendingDetail");
                if(entries&&detail&&entries->count()==2&&detail->toPlainText().contains("merge-old")&&detail->toPlainText().contains("merge-new")&&detail->toPlainText().contains("keep-alias")){
                    entries->setCurrentRow(1);
                    pendingReviewed=detail->toPlainText().contains("merge-added")&&PhraseItem::text(target)=="merge-old";
                    review->grab().save(QDir(QString::fromLocal8Bit(argv[2])).filePath("maint-pending-review.png"));
                }
                review->accept();
            });
            pending->click();
            if(!pendingReviewed){dialog->reject();return;}
            staged=true;save->click();
        });
        QTimer::singleShot(5000,&app,[&]{if(auto *d=qobject_cast<QDialog*>(QApplication::activeModalWidget()))if(d->objectName()=="batchEditDialog")d->reject();});
        BatchEdit::start(&window,groups.currentIndex());
        if(!staged||list->count()!=before+1||PhraseItem::text(target)!="merge-new"||PhraseItem::searchAlias(target)!="keep-alias"||!target->data(PhraseRole::Favorite).toBool()||target->data(PhraseRole::Hotkey)!=originalHotkey)return 382;
        QListWidget loaded; GroupModel loadedGroups; PhraseStore::load(loaded,loadedGroups);
        bool found=false,added=false;
        for(int i=0;i<loaded.count();++i){
            const auto *item=loaded.item(i);
            if(PhraseItem::text(item)=="merge-new"&&PhraseItem::searchAlias(item)=="keep-alias"&&item->data(PhraseRole::Favorite).toBool())found=true;
            if(PhraseItem::text(item)=="merge-added"&&PhraseItem::remark(item)=="new")added=true;
        }
        return found&&added?0:383;
    }
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--table-import-fixture") {
        QApplication app(argc, argv);
        QTemporaryDir profile;
        if (!profile.isValid() || !Paths::selectDataDir(profile.path())) return 370;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        const auto group=groups.currentName();
        const QString existing=QStringLiteral("R77-existing-body");
        const QString newName=QStringLiteral("退款说明");
        const QString newBody=QStringLiteral("第一行\n第二行,含逗号");
        window.appendPhrasesToGroup(group,{existing});
        const int before=window.phraseList()->count();
        bool staged=false;
        QTimer::singleShot(0,&app,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            auto *paste=dialog->findChild<QPushButton*>("batchPasteMany");
            auto *csv=dialog->findChild<QCheckBox*>("batchImportCsv");
            auto *header=dialog->findChild<QCheckBox*>("batchImportHeader");
            auto *skip=dialog->findChild<QCheckBox*>("batchImportSkipDuplicates");
            auto *file=dialog->findChild<QPushButton*>("batchImportFile");
            auto *input=dialog->findChild<QPlainTextEdit*>("batchImportText");
            auto *confirm=dialog->findChild<QPushButton*>("batchImportConfirm");
            auto *rows=dialog->findChild<QListWidget*>("batchPhraseRows");
            auto *name=dialog->findChild<QPlainTextEdit*>("batchPhraseName");
            auto *body=dialog->findChild<QPlainTextEdit*>("batchPhraseBody");
            auto *save=dialog->findChild<QPushButton*>("batchPhraseSave");
            if(!paste||!csv||!header||!skip||!file||!input||!confirm||!rows||!name||!body||!save){dialog->reject();return;}
            paste->click();csv->setChecked(true);header->setChecked(true);skip->setChecked(true);
            if(!file->isVisible()||!csv->isVisible()||!header->isVisible()){dialog->reject();return;}
            input->setPlainText(QStringLiteral("名称,正文\n非法记录"));
            if(confirm->isEnabled()){dialog->reject();return;}
            input->setPlainText(QStringLiteral("名称,正文\n,R77-existing-body\n退款说明,\"第一行\n第二行,含逗号\"\n退款说明,\"第一行\n第二行,含逗号\""));
            if(!confirm->isEnabled()||window.phraseList()->count()!=before){dialog->reject();return;}
            const QDir out(QString::fromLocal8Bit(argv[2]));
            if(!dialog->grab().save(out.filePath("table-import-preview.png"))){dialog->reject();return;}
            confirm->click();
            if(rows->count()!=1||name->toPlainText()!=newName||body->toPlainText()!=newBody||
                window.phraseList()->count()!=before){dialog->reject();return;}
            if(!dialog->grab().save(out.filePath("table-import-staged.png"))){dialog->reject();return;}
            auto *metadata=dialog->findChild<QCheckBox*>("batchImportMetadata");
            auto *alias=dialog->findChild<QLineEdit*>("batchPhraseAlias");
            auto *favorite=dialog->findChild<QCheckBox*>("batchPhraseFavorite");
            if(!metadata||!alias||!favorite){dialog->reject();return;}
            paste->click();metadata->setChecked(true);
            input->setPlainText("body,favorite\nunsafe,maybe");
            if(confirm->isEnabled()){dialog->reject();return;}
            input->setPlainText(QStringLiteral("收藏,搜索别名,正文,名称\n是,tk77,元数据正文,元数据名称"));
            if(!confirm->isEnabled()){dialog->reject();return;}
            confirm->click();
            if(rows->count()!=2||alias->text()!="tk77"||!favorite->isChecked()||window.phraseList()->count()!=before){dialog->reject();return;}
            staged=true;save->click();
        });
        // Do not allow a failed fixture to leave an unattended modal dialog open.
        QTimer::singleShot(5000,&app,[&]{
            if(auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                if(dialog->objectName()=="batchAddDialog")dialog->reject();
        });
        BatchEdit::startAdd(&window,groups.currentIndex());
        if(!staged||window.phraseList()->count()!=before+2)return 371;
        int count=0;
        for(int i=0;i<window.phraseList()->count();++i){
            auto *item=window.phraseList()->item(i);
            if(PhraseItem::text(item)==newBody&&PhraseItem::remark(item)==newName&&PhraseItem::group(item)==group)++count;
        }
        QListWidget loaded;GroupModel loadedGroups;PhraseStore::load(loaded,loadedGroups);
        bool metadataSaved=false;
        for(int i=0;i<loaded.count();++i){
            auto *item=loaded.item(i);
            if(PhraseItem::text(item)==QStringLiteral("元数据正文")&&PhraseItem::remark(item)==QStringLiteral("元数据名称")&&PhraseItem::searchAlias(item)=="tk77"&&item->data(PhraseRole::Favorite).toBool())metadataSaved=true;
        }
        return count==1&&metadataSaved?0:372;
    }
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--phrase-details-fixture") {
        QApplication app(argc, argv);
        QTemporaryDir profile;
        if (!profile.isValid() || !Paths::selectDataDir(profile.path())) return 1101;
        Settings::load();
        Settings::applyUiFont();
        GroupModel groups;
        HotkeyRegistry hotkeys;
        MainWindow window(groups, hotkeys);
        const QDir out(QString::fromLocal8Bit(argv[2]));
        window.show();
        app.processEvents();

        const QString initial = groups.currentName();
        const auto initialCount = window.phraseList()->count();
        QTimer::singleShot(0, &app, [&] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            auto *body = dialog->findChild<QPlainTextEdit *>("batchPhraseBody");
            auto *name = dialog->findChild<QPlainTextEdit *>("batchPhraseName");
            auto *paste = dialog->findChild<QPushButton *>("batchPasteMany");
            auto *rows=dialog->findChild<QListWidget*>("batchPhraseRows");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!body || !buttons || !name || !paste || !rows) { qobject_cast<QDialog*>(dialog)->reject();return; }
            auto *fill=dialog->findChild<QPushButton*>("batchFillNames");
            if(!fill){qobject_cast<QDialog*>(dialog)->reject();return;}
            paste->click();
            auto *input=dialog->findChild<QPlainTextEdit*>("batchImportText");
            auto *named=dialog->findChild<QCheckBox*>("batchImportNamed");
            auto *insert=dialog->findChild<QPushButton*>("batchImportConfirm");
            if(!input||!input->isVisible()||!named||!insert){qobject_cast<QDialog*>(dialog)->reject();return;}
            named->setChecked(true);
            input->setPlainText(QStringLiteral("少了正文"));
            if(insert->isEnabled()){qobject_cast<QDialog*>(dialog)->reject();return;}
            input->setPlainText(QStringLiteral("示例名称\t批量第一条\n\n\t批量第二条"));
            insert->click();
            fill->click();
            if(!input->isVisible()){qobject_cast<QDialog*>(dialog)->reject();return;}
            input->setPlainText(QStringLiteral("第二条名称\n多余的一行"));
            if(insert->isEnabled()){qobject_cast<QDialog*>(dialog)->reject();return;}
            input->setPlainText(QStringLiteral("第二条名称"));
            if(!insert->isEnabled()){qobject_cast<QDialog*>(dialog)->reject();return;}
            insert->click();
            if(rows->count()!=2||!rows->item(1)->text().startsWith(QStringLiteral("第二条名称"))){
                qobject_cast<QDialog*>(dialog)->reject();return;
            }
            if(!dialog->grab().save(out.filePath("batch-fill-result.png"))){qobject_cast<QDialog*>(dialog)->reject();return;}
            auto *down=dialog->findChild<QPushButton*>("batchRowDown");
            if(rows->count()!=2||!down||!down->isEnabled()){qobject_cast<QDialog*>(dialog)->reject();return;}
            down->click();
            if(rows->currentRow()!=1||!rows->item(1)->text().contains(QStringLiteral("示例名称"))){
                qobject_cast<QDialog*>(dialog)->reject();return;
            }
            app.processEvents();
            dialog->grab().save(out.filePath("batch-add.png"));
            buttons->button(QDialogButtonBox::Save)->click();
        });
        BatchEdit::startAdd(&window, groups.currentIndex());
        if (window.phraseList()->count() != initialCount + 2) return 1102;
        QListWidgetItem *sample = nullptr;
        int batchRow = 0;
        for (int i = 0; i < window.phraseList()->count(); ++i) {
            auto *item = window.phraseList()->item(i);
            if (PhraseItem::group(item) != initial) continue;
            if (PhraseItem::text(item) == QStringLiteral("批量第一条")) { sample = item; break; }
            ++batchRow;
        }
        if (!sample || PhraseItem::remark(sample)!=QStringLiteral("示例名称")) return 1103;
        PhraseItem::setRemark(sample, QStringLiteral("保留备注"));
        PhraseItem::setSearchAlias(sample, QStringLiteral("fixture-alias"));
        sample->setData(PhraseRole::Favorite, true);
        QTimer::singleShot(0, &app, [&] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            auto *rows = dialog->findChild<QListWidget *>("batchPhraseRows");
            auto *body = dialog->findChild<QPlainTextEdit *>("batchPhraseBody");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!rows || !body || !buttons) return;
            auto *name=dialog->findChild<QPlainTextEdit*>("batchPhraseName");
            auto *replace=dialog->findChild<QPushButton*>("batchReplaceMany");
            if(!name||!replace){qobject_cast<QDialog*>(dialog)->reject();return;}
            rows->setCurrentRow(batchRow);
            body->setPlainText(QStringLiteral("第一行\n  第二行"));
            name->setPlainText(QStringLiteral("新名称"));
            QTimer::singleShot(0,&app,[&]{
                auto *sub=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!sub||sub->objectName()!="batchReplaceDialog")return;
                auto *find=sub->findChild<QLineEdit*>("batchFindText");
                auto *value=sub->findChild<QLineEdit*>("batchReplaceText");
                auto *submit=sub->findChild<QPushButton*>("batchReplaceConfirm");
                if(!find||!value||!submit){sub->reject();return;}
                find->setText(QStringLiteral("批量"));
                value->setText(QStringLiteral("已整理"));
                if(submit->isEnabled())submit->click();else sub->reject();
            });
            replace->click();
            app.processEvents();
            dialog->grab().save(out.filePath("batch-edit.png"));
            buttons->button(QDialogButtonBox::Save)->click();
        });
        BatchEdit::start(&window, groups.currentIndex());
        if (PhraseItem::text(sample) != QStringLiteral("第一行\n  第二行")
            || PhraseItem::remark(sample) != QStringLiteral("新名称")
            || PhraseItem::searchAlias(sample) != QStringLiteral("fixture-alias")
            || !sample->data(PhraseRole::Favorite).toBool()) return 1104;
        bool replaced=false;
        for(int i=0;i<window.phraseList()->count();++i)
            if(PhraseItem::text(window.phraseList()->item(i))==QStringLiteral("已整理第二条"))replaced=true;
        if(!replaced)return 1111;
        const auto path=Paths::phrasesFile();
        const auto backup=path+QStringLiteral(".fixture-backup");
        if(!QFile::rename(path,backup)||!QDir().mkdir(path))return 1112;
        bool draftStillPresent=false;
        QTimer::singleShot(0,&app,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            auto *name=dialog->findChild<QPlainTextEdit*>("batchPhraseName");
            auto *rows=dialog->findChild<QListWidget*>("batchPhraseRows");
            auto *save=dialog->findChild<QPushButton*>("batchPhraseSave");
            if(!name||!rows||!save){dialog->reject();return;}
            rows->setCurrentRow(batchRow);
            name->setPlainText(QStringLiteral("写入失败时仍可重试"));
            QTimer::singleShot(0,&app,[&]{
                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))box->accept();
            });
            save->click();
            draftStillPresent=dialog->isVisible()&&name->toPlainText()==QStringLiteral("写入失败时仍可重试");
            dialog->reject();
        });
        BatchEdit::start(&window,groups.currentIndex());
        if(!QDir().rmdir(path)||!QFile::rename(backup,path))return 1113;
        if(!draftStillPresent||PhraseItem::remark(sample)!=QStringLiteral("新名称")||
           PhraseItem::text(sample)!=QStringLiteral("第一行\n  第二行")||!sample->data(PhraseRole::Favorite).toBool())return 1114;
        bool pendingDeletion=false, confirmed=false;
        QTimer::singleShot(0,&app,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            auto *rows=dialog->findChild<QListWidget*>("batchPhraseRows");
            auto *remove=dialog->findChild<QPushButton*>("batchRemoveOne");
            auto *save=dialog->findChild<QPushButton*>("batchPhraseSave");
            if(!rows||rows->count()<2||!remove||!save){dialog->reject();return;}
            const int before=rows->count(),libraryCount=window.phraseList()->count();
            rows->clearSelection();
            rows->item(before-1)->setSelected(true);
            rows->item(before-2)->setSelected(true);
            remove->click();
            pendingDeletion=rows->count()==before-2&&window.phraseList()->count()==libraryCount;
            if(!pendingDeletion){dialog->reject();return;}
            QTimer::singleShot(0,&app,[&]{
                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    box->button(QMessageBox::Cancel)->click();
            });
            save->click();
            if(window.phraseList()->count()!=libraryCount){dialog->reject();return;}
            QTimer::singleShot(0,&app,[&]{
                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
                    confirmed=true;
                    box->button(QMessageBox::Yes)->click();
                }
            });
            save->click();
        });
        BatchEdit::start(&window,groups.currentIndex());
        if(!pendingDeletion||!confirmed||window.phraseList()->count()!=initialCount)return 1115;


        auto *manage = window.findChild<QPushButton *>("phraseManage");
        if (!manage) return 1105;
        manage->click();
        auto *manager = window.findChild<QDialog *>("phraseManagerWindow");
        if (!manager) return 1106;
        auto *add = manager->findChild<QPushButton *>("managerAdd");
        auto *group = manager->findChild<QPushButton *>("managerNewGroup");
        auto *editor = manager->findChild<QPlainTextEdit *>("managerPreview");
        auto *remark = manager->findChild<QPlainTextEdit *>("managerRemark");
        auto *save = manager->findChild<QPushButton *>("managerEdit");
        if (!add || !group || !editor || !remark || !save) return 1107;
        add->click();
        editor->setPlainText(QStringLiteral("待建分组的内容"));
        remark->setPlainText(QStringLiteral("备注在正文前"));
        if (!group->isEnabled() || remark->mapTo(manager, QPoint()).y() <= editor->mapTo(manager, QPoint()).y())
            return 1108;
        QTimer::singleShot(0, &app, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *name = dialog->findChild<QLineEdit *>("groupNameEdit")) {
                    name->setText(QStringLiteral("新建中的分组"));
                    app.processEvents();
                    dialog->grab().save(out.filePath("group-dialog.png"));
                    dialog->accept();
                }
            }
        });
        group->click();
        if (editor->toPlainText() != QStringLiteral("待建分组的内容") ||
            remark->toPlainText() != QStringLiteral("备注在正文前") || !save->isEnabled()) return 1109;
        manager->grab().save(out.filePath("manager-draft.png"));
        save->click();
        for (int i = 0; i < window.phraseList()->count(); ++i) {
            auto *item = window.phraseList()->item(i);
            if (PhraseItem::text(item) == QStringLiteral("待建分组的内容")
                && PhraseItem::group(item) == QStringLiteral("新建中的分组")) {
                BrowseHook::stop();
                return 0;
            }
        }
        return 1110;
    }
    if(argc==3 && QString::fromLocal8Bit(argv[1])=="--spin-control-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 272;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        SettingsWindow dialog(nullptr,&window,hotkeys);
        auto *tabs=dialog.findChild<QTabWidget*>("settingsTabs");
        auto *spin=dialog.findChild<QSpinBox*>("outputDelaySpin");
        if(!tabs||!spin||spin->accessibleName().isEmpty())return 273;
        tabs->setCurrentIndex(2);dialog.show();app.processEvents();
        QStyleOptionSpinBox opt;opt.initFrom(spin);opt.rect=spin->rect();
        opt.buttonSymbols=spin->buttonSymbols();
        opt.stepEnabled=QAbstractSpinBox::StepUpEnabled|QAbstractSpinBox::StepDownEnabled;
        auto *style=spin->style();
        auto plus=style->subControlRect(QStyle::CC_SpinBox,&opt,QStyle::SC_SpinBoxUp,spin);
        auto minus=style->subControlRect(QStyle::CC_SpinBox,&opt,QStyle::SC_SpinBoxDown,spin);
        auto edit=style->subControlRect(QStyle::CC_SpinBox,&opt,QStyle::SC_SpinBoxEditField,spin);
        if(minus.right()>=edit.left()||edit.right()>=plus.left()||plus.width()<25||minus.width()<25)return 274;
        if (edit.width() < spin->fontMetrics().horizontalAdvance(QString::number(spin->maximum())) + 10) return 1120;
        auto click=[&](const QPoint &where){
            QPointF local(where), global(spin->mapToGlobal(where));
            QMouseEvent press(QEvent::MouseButtonPress,local,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease,local,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(spin,&press); QApplication::sendEvent(spin,&release);
        };
        spin->setValue(200);
        const int step=spin->singleStep();
        click(plus.center());if(spin->value()!=200+step)return 275;
        click(minus.center());if(spin->value()!=200)return 276;
        spin->setValue(spin->minimum());click(minus.center());if(spin->value()!=spin->minimum())return 277;
        spin->setValue(spin->maximum());click(plus.center());if(spin->value()!=spin->maximum())return 278;
        spin->setValue(200);app.processEvents();
        QDir out(QString::fromLocal8Bit(argv[2]));
        if(!dialog.grab().save(out.filePath("input.png"))||!spin->grab().save(out.filePath("stepper.png")))return 279;
        return 0;
    }
    // Isolated UI startup baseline. No production profile, autostart changes or global input dispatch.
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--first-use-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 390;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        window.show();app.processEvents();
        auto *guide=window.findChild<QLabel*>("phraseGuide");
        auto *action=window.findChild<QPushButton*>("phraseGuideAction");
        auto *tabs=window.findChild<QTabBar*>("phraseGroupTabs");
        if(!guide||!action||!tabs||!guide->isVisible()||!guide->text().contains(Settings::hotkey())||groups.name(1)!=QStringLiteral("其他短语")||!window.searchBox()->placeholderText().contains(groups.currentName()))return 391;
        const auto out=QDir(QCoreApplication::applicationDirPath());
        if(!window.grab().save(out.filePath("first-use.png")))return 392;
        window.searchBox()->setText("r79-no-match-39e81");app.processEvents();
        if(!guide->isVisible()||action->property("guideAction").toString()!="clear")return 393;
        action->click();app.processEvents();
        if(!window.searchBox()->text().isEmpty())return 394;
        tabs->setCurrentIndex(1);app.processEvents();
        if(!guide->isVisible()||action->property("guideAction").toString()!="all"||window.searchBox()->placeholderText()!=QStringLiteral("搜索收藏"))return 395;
        action->click();app.processEvents();
        if(tabs->currentIndex()!=0||window.searchBox()->placeholderText()!=QStringLiteral("搜索全部短语"))return 396;
        window.phraseList()->clear();window.refreshFilter();app.processEvents();
        if(!guide->isVisible()||action->property("guideAction").toString()!="add")return 397;
        if(!window.grab().save(out.filePath("empty-library.png")))return 398;
        window.appendPhrasesToGroup(groups.currentName(),{"R79 personal phrase"});app.processEvents();
        if(guide->isVisible())return 399;
        window.hide();
        window.quickSearchFromHotkey();app.processEvents();
        auto *search=window.quickSearchPaletteSearchBox();
        auto *palette=window.quickSearchPaletteDialog();
        if(!search||!palette||!palette->isVisible())return 400;
        search->setText("r79-no-match-39e81");app.processEvents();
        QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
        QApplication::sendEvent(search,&enter);app.processEvents();
        if(!palette->isVisible()||search->text()!="r79-no-match-39e81")return 401;
        window.dismissQuickSearchPalette(false);
        return 0;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--ui-startup-fixture"){
        QElapsedTimer elapsed;elapsed.start();
        QApplication app(argc,argv);
        const double qtMs=elapsed.nsecsElapsed()/1e6;
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 207;
        Settings::load();Settings::applyUiFont();
        const double settingsMs=elapsed.nsecsElapsed()/1e6;
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        const double createdMs=elapsed.nsecsElapsed()/1e6;
        window.show();app.processEvents();
        const double visibleMs=elapsed.nsecsElapsed()/1e6;
        window.closeToTray();app.processEvents();
        FILETIME c,e,k0,u0,k1,u1;
        if(!GetProcessTimes(GetCurrentProcess(),&c,&e,&k0,&u0))return 208;
        QElapsedTimer idle;idle.start();
        QTimer::singleShot(3000,&app,&QCoreApplication::quit);
        app.setQuitOnLastWindowClosed(false);app.exec();
        if(!GetProcessTimes(GetCurrentProcess(),&c,&e,&k1,&u1))return 209;
        auto ticks=[](FILETIME ft){return (quint64(ft.dwHighDateTime)<<32)|ft.dwLowDateTime;};
        const double cpuMs=double(ticks(k1)-ticks(k0)+ticks(u1)-ticks(u0))/10000.0;
        QFile report(QDir(QCoreApplication::applicationDirPath()).filePath("ui-startup-fixture.json"));
        if(!report.open(QIODevice::WriteOnly|QIODevice::Truncate))return 210;
        report.write(QJsonDocument(QJsonObject{{"qt_ms",qtMs},{"settings_and_font_cumulative_ms",settingsMs},{"main_created_cumulative_ms",createdMs},{"first_show_cumulative_ms",visibleMs},{"idle_wall_ms",double(idle.elapsed())},{"idle_cpu_ms",cpuMs}}).toJson());
        return 0;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--search-benchmark-fixture"){
        QApplication app(argc,argv);
        QJsonArray report;
        const QStringList queries={QStringLiteral("运费 已签收"),QStringLiteral("tuihuochuli"),QStringLiteral("thlc"),QStringLiteral("zran 报告"),QStringLiteral("不存在的标记")};
        for(int n:{100,500,1000,5000}){
            QList<QStringList> rows;rows.reserve(n);
            for(int i=0;i<n;++i){
                const QString body=QStringLiteral("您好，关于您反馈的问题，订单编号 %1。请核实售后状态并保存记录。").arg(i);
                rows.append({QString(),QStringLiteral("售后回复 %1").arg(i),body,QStringLiteral("售后"),QString(),PinyinIndex::searchAliases(body)});
            }
            const QStringList specialBodies={QStringLiteral("已签收订单可退回运费"),QStringLiteral("退货处理流程"),QStringLiteral("退货流程"),QStringLiteral("自然报告")};
            for(int i=0;i<specialBodies.size();++i){
                const auto b=specialBodies.at(i);
                rows[n-1-i]={i==3?QStringLiteral("ziran"):QString(),b,b,QStringLiteral("售后"),QString(),PinyinIndex::searchAliases(b)};
            }
            QList<qint64> times;
            int top1=0,top3=0,none=0;
            for(int round=0;round<10;++round)for(int qi=0;qi<queries.size();++qi){
                QElapsedTimer t;t.start();
                const auto terms=PhraseSearch::queryTerms(queries[qi]);
                struct Hit{int index,score,fuzzy;};
                QList<Hit> hits;
                for(int i=0;i<n;++i){
                    const auto m=PhraseSearch::rankTerms(terms,rows[i]);
                    if(m.found())hits.append({i,m.score,m.fuzzyTerms});
                }
                std::stable_sort(hits.begin(),hits.end(),[](const Hit&a,const Hit&b){if(a.fuzzy!=b.fuzzy)return a.fuzzy<b.fuzzy;return a.score>b.score;});
                times.append(t.nsecsElapsed()/1000);
                if(round==0){
                    if(qi==4){none=hits.isEmpty();continue;}
                    const int expected=n-1-qi;
                    if(!hits.isEmpty()&&hits[0].index==expected)++top1;
                    for(int j=0;j<qMin(3,int(hits.size()));++j)if(hits[j].index==expected){++top3;break;}
                }
            }
            std::sort(times.begin(),times.end());
            report.append(QJsonObject{{"items",n},{"queries",5},{"samples",int(times.size())},{"p50_us",double(times[times.size()/2])},{"p95_us",double(times[(times.size()*95+99)/100-1])},{"top1_of_4",top1},{"top3_of_4",top3},{"no_match",none!=0}});
        }
        return writeFixtureFile(QDir(QCoreApplication::applicationDirPath()).filePath("R78-search-benchmark.json"),QJsonDocument(report).toJson())?0:389;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--performance-fixture"){
        QApplication app(argc,argv);configureUiFont();
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 95;
        Settings::load();
        Settings::applyUiFont();
        GroupModel groups;QVector<Group> groupData;
        for(int i=0;i<200;++i)groupData.append({QString("group-%1").arg(i),32,1});
        groups.reset(groupData);
        PhraseList list(nullptr);list.resize(360,500);
        for(int i=0;i<10000;++i){
            auto *item=PhraseItem::create(QString("synthetic phrase %1 with token %2").arg(i).arg(i%20),"",groups.name(i%200),"");
            list.addItem(item);
        }
        list.applyFilter(groups.currentName(),"",true,false);
        QElapsedTimer timer;timer.start();
        for(int i=0;i<40;++i){
            list.applyFilter(groups.currentName(),QString("token %1").arg(i%20),true,false);
        }
        const qint64 filterUs=timer.nsecsElapsed()/1000;
        timer.restart();int total=0;
        for(int i=0;i<20;++i)total+=PhraseStore::toJson(list,groups).size();
        const qint64 serializeUs=timer.nsecsElapsed()/1000;
        if(total!=4000)return 96;
        QFile report(QDir(QCoreApplication::applicationDirPath()).filePath("performance-fixture.json"));
        if(!report.open(QIODevice::WriteOnly|QIODevice::Truncate))return 97;
        report.write(QJsonDocument(QJsonObject{{"items",10000},{"groups",200},{"filter_40_us",filterUs},{"serialize_20_us",serializeUs}}).toJson());
        return 0;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--inline-vault-options-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 350;
        Settings::load();Settings::applyUiFont();
        const QString settingsPath=profile.filePath("vault-preferences.json");
        const QString remembered=profile.filePath("vault-login.dpapi");
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        SettingsWindow settings(nullptr,&window,hotkeys);settings.show();app.processEvents();
        auto *switched=settings.findChild<QCheckBox*>("vaultSettingsSwitch");
        auto *idle=settings.findChild<QCheckBox*>("vaultSettingsIdle");
        auto *login=settings.findChild<QCheckBox*>("vaultSettingsAutoLogin");
        auto *forget=settings.findChild<QCheckBox*>("vaultSettingsForget");
        auto *apply=settings.findChild<QPushButton*>("settingsApplyButton");
        auto *cancel=settings.findChild<QPushButton*>("settingsCancelButton");
        auto *tabs=settings.findChild<QTabWidget*>("settingsTabs");
        if(!switched||!idle||!login||!forget||!apply||!cancel||!tabs)return 351;
        tabs->setCurrentIndex(0);app.processEvents();
        if(!switched->isVisible()||!idle->isVisible()||!login->isVisible()||!forget->isVisible()||
           login->isEnabled()||forget->isEnabled()||QApplication::activeModalWidget())return 352;
        switched->click();
        if(!apply->isEnabled()||QFile::exists(settingsPath))return 353;
        cancel->click();
        if(QFile::exists(settingsPath))return 354;
        QString error;
        if(!DataFile::writeAtomically(remembered,QByteArray("fixture-only"),error)||
           !DataFile::writeJson(settingsPath,QJsonDocument(QJsonObject{{"auto_login",true},{"unknown",91}})))return 355;
        settings.open();app.processEvents();
        if(switched->isChecked()||!login->isChecked()||!login->isEnabled()||!forget->isEnabled())return 356;
        switched->click();idle->click();apply->click();
        QJsonObject values;
        if(!DataFile::readObject(settingsPath,values)||!values.value("lock_on_switch").toBool()||
           !values.value("lock_on_idle").toBool()||!values.value("auto_login").toBool()||
           values.value("unknown").toInt()!=91)return 357;
        forget->click();
        if(login->isEnabled()||!QFile::exists(remembered))return 358;
        cancel->click();
        if(!QFile::exists(remembered))return 359;
        settings.open();forget->click();apply->click();
        if(QFile::exists(remembered)||login->isEnabled()||forget->isEnabled()||
           !DataFile::readObject(settingsPath,values)||values.value("auto_login").toBool())return 360;
        return 0;
    }
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--vault-settings-fixture") {
        QApplication app(argc, argv);
        QTemporaryDir profile;
        if (!profile.isValid() || !Paths::selectDataDir(profile.path())) return 1001;
        Settings::load();
        Settings::applyUiFont();
        GroupModel groups;
        HotkeyRegistry hotkeys;
        MainWindow window(groups, hotkeys);
        SettingsWindow settings(nullptr, &window, hotkeys);
#ifdef LEXKEY_BASELINE_VAULT_FIXTURE
        window.addAuxiliaryWindow(&settings);
#else
        window.registerSettingsWindow(&settings);
#endif
        window.show();
        settings.show();
        app.processEvents();
        auto *vault = window.findChild<QPushButton *>("vaultPageTab");
        auto *phrases = window.findChild<QPushButton *>("phrasePageTab");
        auto *ask = settings.findChild<QCheckBox *>("askBeforeCloseCheck");
        auto *apply = settings.findChild<QPushButton *>("settingsApplyButton");
        if (!vault || !phrases || !ask || !apply || !window.hasBlockingWindow()) return 1002;
        const QSize sharedSize = window.size();
        const bool savedAsk = Settings::askBeforeClose();
        ask->setChecked(!savedAsk);
        if (!apply->isEnabled()) return 1003;
        QDialog modal(&settings);
        modal.setModal(true);
        modal.show();
        app.processEvents();
        vault->click();
        if (VaultDialog::active() || vault->isChecked()) return 1004;
        modal.hide();
        app.processEvents();
        vault->click();
        app.processEvents();
        if (window.size()!=sharedSize) return 1009;
        if (!VaultDialog::active() || !vault->isChecked() || window.phraseList()->isVisible()) return 1005;
        if (!settings.isVisible() || ask->isChecked() == savedAsk || !apply->isEnabled()
            || Settings::askBeforeClose() != savedAsk) return 1006;
        phrases->click();
        app.processEvents();
        if (VaultDialog::active() || !phrases->isChecked() || !window.phraseList()->isVisible()
            || !settings.isVisible() || !apply->isEnabled() || window.size()!=sharedSize) return 1007;
        app.sendPostedEvents(nullptr,QEvent::DeferredDelete);
        vault->click(); app.processEvents();
        auto *page=window.findChild<QWidget*>("vaultPage");
        if(!page)return 1010;
        auto *submit=page->findChild<QPushButton*>("vaultPrimary");
        int fields=0;
        for(auto *edit:page->findChildren<QLineEdit*>()){
            if(edit->isVisible()&&edit->echoMode()==QLineEdit::Password){
                edit->setText(QStringLiteral("IsolatedR70_1"));++fields;
            }
        }
        if(fields!=2||!submit)return 1011;
        submit->click(); app.processEvents();
        auto *quick=page->findChild<QWidget*>("vaultAddEntry");
        if(!quick||!quick->isVisible()||window.size()!=sharedSize)return 1012;
        phrases->click(); app.sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QElapsedTimer switchTimer;switchTimer.start();
        vault->click();
        const auto clickMs=switchTimer.elapsed();
        page=window.findChild<QWidget*>("vaultPage");
        auto *label=page?page->findChild<QLabel*>("vaultStatus"):nullptr;
        if(!label||label->text()!=QStringLiteral("已解锁")||window.size()!=sharedSize||
            !page->findChild<QWidget*>("vaultAddEntry")->isVisible())return 1013;
        // Repeated navigation must preserve the authenticated session and size.
        phrases->click(); app.sendPostedEvents(nullptr,QEvent::DeferredDelete);app.processEvents();
        if(VaultDialog::active()||window.size()!=sharedSize)return 1014;
        vault->click();page=window.findChild<QWidget*>("vaultPage");
        quick=page?page->findChild<QWidget*>("vaultAddEntry"):nullptr;
        QElapsedTimer resumeTimer;resumeTimer.start();
        while(quick&&!quick->isVisible()&&resumeTimer.elapsed()<5000){app.processEvents();QThread::msleep(5);}
        if(!quick||!quick->isVisible()||window.size()!=sharedSize)return 1015;
        VaultDialog::lock();app.processEvents();
        if(VaultDialog::active()||window.size()!=sharedSize)return 1016;
        qInfo("R70 tab dispatch=%lld ms, asynchronous resume=%lld ms, stable size=%dx%d",
              static_cast<long long>(clickMs),static_cast<long long>(resumeTimer.elapsed()),sharedSize.width(),sharedSize.height());
        BrowseHook::stop();
        return 0;
    }
    if (argc==2 && (QString::fromLocal8Bit(argv[1])=="--group-sidebar-fixture" ||
                    QString::fromLocal8Bit(argv[1])=="--group-display-fixture")) {
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 214;
        Settings::load(); Settings::applyUiFont();
        GroupModel groups; HotkeyRegistry hotkeys; MainWindow window(groups,hotkeys);
        window.show(); app.processEvents();
        if(QString::fromLocal8Bit(argv[1])=="--group-display-fixture"){
            QString name=QStringLiteral("测试分组");int h=40,c=2;
            int checked=0;
            QTimer::singleShot(0,&window,[&]{
                auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!dialog)return;
                for(auto *spin:dialog->findChildren<QSpinBox*>()){
                    auto *line=spin->findChild<QLineEdit*>();
                    QStyleOptionSpinBox opt; opt.initFrom(spin); opt.rect=spin->rect();
                    opt.subControls=QStyle::SC_All;
                    const auto up=spin->style()->subControlRect(QStyle::CC_SpinBox,&opt,QStyle::SC_SpinBoxUp,spin);
                    const auto down=spin->style()->subControlRect(QStyle::CC_SpinBox,&opt,QStyle::SC_SpinBoxDown,spin);
                    if(line&&!line->hasFrame()&&up.width()>=20&&down.width()>=20&&
                        !up.intersects(down)&&!up.intersects(line->geometry())&&!down.intersects(line->geometry()))++checked;
                }
                const QString screenshot=qEnvironmentVariable("LEXKEY_QA_GROUP_SCREENSHOT");
                if(!screenshot.isEmpty()&&!dialog->grab().save(screenshot))checked=-1;
                dialog->reject();
            });
            GroupDialog::exec(&window,QStringLiteral("修改分组"),name,h,c);
            return checked==2?0:218;
        }
        auto *button=window.findChild<QPushButton*>("groupButton");
        if(!button)return 215;
        auto pick=[&](const QString &label){
            bool found=false;
            QTimer::singleShot(0,&window,[&]{
                auto *menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if(!menu)return;
                for(auto *action:menu->actions()){
                    if(action->text()!=label)continue;
                    found=true;
                    const QPoint pos=menu->actionGeometry(action).center();
                    const QPoint global=menu->mapToGlobal(pos);
                    QMouseEvent press(QEvent::MouseButtonPress,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                    QApplication::sendEvent(menu,&press);
                    QApplication::sendEvent(menu,&release);return;
                }
                menu->close();
            });
            button->click();return found;
        };
        if(!pick(QStringLiteral("打开分组侧栏")))return 216;
        window.groupPanel()->hideIfIdle();window.groupPanel()->hideForKeyboard();
        if(!window.groupPanel()->isVisible()||!Settings::groupPanelAlwaysVisible())return 217;
        window.hide();app.processEvents();
        if(window.groupPanel()->isVisible())return 219;
        Settings::load();
        if(!Settings::groupPanelAlwaysVisible())return 220;
        window.show(); app.processEvents();
        if(!window.groupPanel()->isVisible())return 221;
        if(!pick(QStringLiteral("收起分组侧栏")))return 222;
        if(Settings::groupPanelAlwaysVisible())return 224;
        if(window.groupPanel()->isVisible())return 225;
        Settings::load();
        return Settings::groupPanelAlwaysVisible()?223:0;
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--rc6-ball-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 10;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        Settings::setFloatingBall(true);window.applyFloatingBall();app.processEvents();
        QPushButton *ball=nullptr;for(auto *t:QApplication::topLevelWidgets())if(t->objectName()=="lexkeyFloatingBall")ball=qobject_cast<QPushButton*>(t);
        auto *screen=QGuiApplication::primaryScreen();if(!ball||!screen||!ball->isVisible())return 11;
        const auto area=screen->availableGeometry();
        if(area.width()<240||area.height()<160||ball->width()!=46)return 12;
        auto send=[&](QEvent::Type type,const QPoint &global,Qt::MouseButton button,Qt::MouseButtons buttons){
            QMouseEvent event(type,QPointF(ball->mapFromGlobal(global)),QPointF(global),button,buttons,Qt::NoModifier);
            QApplication::sendEvent(ball,&event);
        };
        auto drag=[&](const QPoint &target){
            const QPoint start=ball->geometry().center();
            send(QEvent::MouseButtonPress,start,Qt::LeftButton,Qt::LeftButton);
            send(QEvent::MouseMove,target,Qt::NoButton,Qt::LeftButton);
            send(QEvent::MouseButtonRelease,target,Qt::LeftButton,Qt::NoButton);
        };
        window.hide();drag(area.center());
        if(ball->width()!=46||(ball->geometry().center()-area.center()).manhattanLength()>4||window.isVisible())return 13;
        const QPoint freePos=ball->pos();Settings::flushPendingSave();Settings::load();
        Settings::setFloatingBall(false);window.applyFloatingBall();Settings::setFloatingBall(true);window.applyFloatingBall();
        if(ball->pos()!=freePos||ball->width()!=46)return 14;
        drag(QPoint(area.left()+3,area.center().y()));
        if(ball->width()!=16||ball->geometry().left()!=area.left()||window.isVisible()||Settings::floatingBallPlacement().value("edge").toInt()!=-1)return 15;
        const QDir out(QString::fromLocal8Bit(argv[2]));
        if(!ball->grab().save(out.filePath("ball-left-docked.png")))return 16;
        // Leave the just-docked tab, then enter it to expand without a click.
        QEvent leave(QEvent::Leave);QApplication::sendEvent(ball,&leave);
        QPoint g=ball->geometry().center();QEnterEvent enter(QPointF(ball->mapFromGlobal(g)),QPointF(ball->mapFromGlobal(g)),QPointF(g));
        QApplication::sendEvent(ball,&enter);
        if(ball->width()!=46||ball->geometry().left()!=area.left()||window.isVisible())return 17;
        if(!ball->grab().save(out.filePath("ball-left-expanded.png")))return 18;
        ball->setAttribute(Qt::WA_UnderMouse,false);QApplication::sendEvent(ball,&leave);
        QEventLoop loop;QTimer::singleShot(400,&loop,&QEventLoop::quit);loop.exec();
        if(ball->width()!=16)return 19;
        drag(QPoint(area.right()-2,area.center().y()));
        if(ball->width()!=16||ball->geometry().right()!=area.right()||Settings::floatingBallPlacement().value("edge").toInt()!=1||window.isVisible())return 20;
        const int dockY=ball->y();Settings::flushPendingSave();Settings::load();
        Settings::setFloatingBall(false);window.applyFloatingBall();Settings::setFloatingBall(true);window.applyFloatingBall();
        if(ball->width()!=16||ball->geometry().right()!=area.right()||ball->y()!=dockY)return 21;
        if(!ball->grab().save(out.filePath("ball-right-docked.png")))return 22;
        g=ball->geometry().center();
        send(QEvent::MouseButtonPress,g,Qt::LeftButton,Qt::LeftButton);
        send(QEvent::MouseButtonRelease,g,Qt::LeftButton,Qt::NoButton);
        if(!window.isVisible())return 23;
        window.hide();Settings::setFloatingBallPlacement(QPoint(1000000,-1000000),1);
        Settings::setFloatingBall(false);window.applyFloatingBall();Settings::setFloatingBall(true);window.applyFloatingBall();
        if(!area.contains(ball->geometry()))return 24;
        Settings::setFloatingBall(false);window.applyFloatingBall();if(ball->isVisible())return 25;
        return writeFixtureFile(out.filePath("rc6-ball-proof.json"),QJsonDocument(QJsonObject{
            {"free_drag_without_summon",true},{"free_position_reload",true},{"left_dock",true},{"hover_expand",true},
            {"leave_collapse",true},{"right_dock",true},{"docked_position_reload",true},{"click_summon",true},
            {"offscreen_placement_recovery",true},{"settings_hide",true}}).toJson())?0:26;
    }
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--rc5-feedback-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 10;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        auto *list=window.phraseList();list->clear();
        list->addItem(PhraseItem::create(QStringLiteral("sample-body"),QStringLiteral("sample-remark"),groups.currentName(),QString()));
        list->addItem(PhraseItem::create(QStringLiteral("no-remark-body"),QString(),groups.currentName(),QString()));
        window.commitPhraseChanges();
        auto *manage=window.findChild<QPushButton*>("phraseManage");if(!manage)return 11;
        manage->click();app.processEvents();
        auto *d=window.findChild<QDialog*>("phraseManagerWindow");if(!d)return 12;
        auto *items=d->findChild<QListView*>("managerItems");auto *count=d->findChild<QLabel*>("managerCount");
        auto *body=d->findChild<QPlainTextEdit*>("managerPreview");auto *remark=d->findChild<QPlainTextEdit*>("managerRemark");
        auto *title=d->findChild<QLabel*>("managerEditorTitle");auto *add=d->findChild<QPushButton*>("managerAdd");
        auto *showBody=d->findChild<QCheckBox*>("managerShowBody");auto *search=d->findChild<QLineEdit*>("managerSearch");
        if(!items||!count||!body||!remark||!title||!add||!showBody||!search)return 13;
        auto click=[&](int row){
            auto ix=items->model()->index(row,0);items->scrollTo(ix);
            QPoint pos=items->visualRect(ix).center(),global=items->viewport()->mapToGlobal(pos);
            QMouseEvent press(QEvent::MouseButtonPress,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(items->viewport(),&press);QApplication::sendEvent(items->viewport(),&release);app.processEvents();
        };
        if(count->contentsMargins().top()<3||count->contentsRect().height()<count->fontMetrics().height())return 14;
        if(showBody->isChecked()||items->model()->index(0,0).data().toString()!="sample-remark"||
            items->model()->index(1,0).data().toString()!="no-remark-body"||
            items->model()->index(0,0).data(Qt::ToolTipRole).toString().contains("sample-body"))return 15;
        click(0);showBody->click();app.processEvents();
        if(!Settings::managerShowBody()||!items->model()->index(0,0).data().toString().contains("sample-body")||body->toPlainText()!="sample-body"||
           items->model()->index(1,0).data().toString()!="no-remark-body")return 16;
        Settings::load();if(!Settings::managerShowBody())return 17;
        showBody->click();search->setText("sample-body");app.processEvents();
        if(items->model()->rowCount()!=1)return 18;
        search->clear();click(0);add->click();app.processEvents();
        if(title->text()!=QStringLiteral("新建短语")||!body->toPlainText().isEmpty())return 19;
        click(0);
        if(title->text()!=QStringLiteral("编辑短语")||body->toPlainText()!="sample-body"||list->count()!=2)return 20;
        auto answer=[&](QMessageBox::StandardButton b){
            QTimer::singleShot(0,d,[b]{if(auto *m=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))m->button(b)->click();});
        };
        add->click();body->setPlainText("draft-body");answer(QMessageBox::Cancel);click(0);
        if(title->text()!=QStringLiteral("新建短语")||body->toPlainText()!="draft-body"||list->count()!=2)return 21;
        answer(QMessageBox::Discard);click(0);
        if(title->text()!=QStringLiteral("编辑短语")||body->toPlainText()!="sample-body"||list->count()!=2)return 22;
        add->click();body->setPlainText("new-saved");answer(QMessageBox::Save);click(0);
        if(title->text()!=QStringLiteral("编辑短语")||body->toPlainText()!="sample-body"||list->count()!=3)return 23;
        // A note-only draft cannot be saved, but cancel/discard must work.
        add->click();remark->setPlainText("note-only");bool disabled=false;
        QTimer::singleShot(0,d,[&]{if(auto *m=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
            disabled=!m->button(QMessageBox::Save)->isEnabled();m->button(QMessageBox::Cancel)->click();}});
        click(0);if(!disabled||remark->toPlainText()!="note-only")return 24;
        answer(QMessageBox::Discard);click(0);
        const QDir out(QString::fromLocal8Bit(argv[2]));
        if(!d->grab().save(out.filePath("rc5-manager.png")))return 25;
        d->reject();app.processEvents();window.hide();
        SettingsWindow settings(nullptr,&window,hotkeys);
        auto *check=settings.findChild<QCheckBox*>("floatingBallCheck");auto *apply=settings.findChild<QPushButton*>("settingsApplyButton");
        if(!check||!apply||check->isChecked())return 26;
        settings.open();check->click();app.processEvents();if(!apply->isEnabled())return 27;
        apply->click();app.processEvents();
        QPushButton *ball=nullptr;for(auto *t:QApplication::topLevelWidgets())if(t->objectName()=="lexkeyFloatingBall")ball=qobject_cast<QPushButton*>(t);
        if(!ball||!ball->isVisible()||!Settings::floatingBall())return 28;
        Settings::load();if(!Settings::floatingBall())return 29;
        if(!ball->grab().save(out.filePath("rc5-floating-ball.png")))return 30;
        settings.hide();window.hide();ball->click();app.processEvents();
        if(!window.isVisible())return 31;
        settings.open();check->click();apply->click();app.processEvents();
        if(ball->isVisible()||Settings::floatingBall())return 32;
        Settings::load();if(Settings::floatingBall()||Settings::managerShowBody())return 33;
        settings.hide();window.hide();
        return writeFixtureFile(out.filePath("rc5-feedback-proof.json"),QJsonDocument(QJsonObject{{"header_bounds",true},{"display_rules_and_tooltip",true},{"display_setting_reload",true},{"search_unchanged",true},{"empty_draft_switch",true},{"dirty_draft_cancel_discard_save",true},{"incomplete_draft_save_disabled",true},{"floating_ball_settings_apply_reload",true},{"floating_ball_summon_and_hide",true}}).toJson())?0:34;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--phrase-editor-states-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 300;
        Settings::load();Settings::applyUiFont();
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        window.phraseList()->clear();
        window.phraseList()->addItem(PhraseItem::create(QStringLiteral("您好，资料已经收到。"),QStringLiteral("收件确认"),groups.currentName(),QString()));
        window.phraseList()->addItem(PhraseItem::create(QStringLiteral("感谢耐心等待。"),QString(),groups.currentName(),QString()));
        window.commitPhraseChanges();
        auto *manage=window.findChild<QPushButton*>("phraseManage");
        if(!manage)return 301;
        manage->click();app.processEvents();
        auto *dialog=window.findChild<QDialog*>("phraseManagerWindow");
        if(!dialog)return 302;
        auto *groupsView=dialog->findChild<QListView*>("managerGroups");
        auto *items=dialog->findChild<QListView*>("managerItems");
        auto *search=dialog->findChild<QLineEdit*>("managerSearch");
        auto *body=dialog->findChild<QPlainTextEdit*>("managerPreview");
        auto *remark=dialog->findChild<QPlainTextEdit*>("managerRemark");
        auto *help=dialog->findChild<QPushButton*>("managerHelp");
        auto *save=dialog->findChild<QPushButton*>("managerEdit");
        auto *add=dialog->findChild<QPushButton*>("managerAdd");
        if(!groupsView||!items||!search||!body||!remark||!save||!add||!help)return 303;
        auto *empty=dialog->findChild<QWidget*>("managerEditorEmpty");
        auto *emptyTitle=dialog->findChild<QLabel*>("managerEmptyTitle");
        auto *title=dialog->findChild<QLabel*>("managerEditorTitle");
        auto capture=[&](const QString &label){
            const QString dir=qEnvironmentVariable("LEXKEY_EDITOR_SCREENSHOT_DIR");
            return dir.isEmpty()||dialog->grab().save(QDir(dir).filePath(label+".png"));
        };
        const auto normalSize=dialog->size();
        groupsView->setCurrentIndex(groupsView->model()->index(1,0));
        app.processEvents();
        if(!empty||!emptyTitle||!title||!empty->isVisible()||body->isVisible()||remark->isVisible()||help->isVisible()||
           save->isEnabled()||!emptyTitle->text().contains(QStringLiteral("收藏"))||!capture("favorites"))return 304;
        groupsView->setCurrentIndex(groupsView->model()->index(0,0));
        search->setText(QStringLiteral("no matching text in fixture"));app.processEvents();
        if(!empty->isVisible()||!emptyTitle->text().contains(QStringLiteral("匹配")))return 305;
        search->clear();
        items->setCurrentIndex(items->model()->index(0,0));app.processEvents();
        if(empty->isVisible()||!body->isVisible()||!remark->isVisible()||body->mapTo(dialog,QPoint()).y()>=remark->mapTo(dialog,QPoint()).y()||
           dialog->size()!=normalSize||title->text()!=QStringLiteral("编辑短语")||!capture("editing"))return 306;
        items->selectAll();app.processEvents();
        if(!empty->isVisible()||body->isVisible()||!emptyTitle->text().contains(QStringLiteral("2")))return 307;
        add->click();app.processEvents();
        if(empty->isVisible()||!body->isVisible()||title->text()!=QStringLiteral("新建短语")||dialog->size()!=normalSize||!capture("new"))return 308;
        body->setPlainText(QStringLiteral("隔离测试：已保存。"));
        remark->setPlainText(QStringLiteral("第一行备注\\n第二行备注").replace(QStringLiteral("\\n"),QStringLiteral("\n")));
        if(!save->isEnabled())return 309;
        save->click();app.processEvents();
        if(window.phraseList()->count()!=3)return 310;
        return 0;
    }
    if(argc==2&&QString::fromLocal8Bit(argv[1])=="--phrase-context-fixture"){
        QApplication app(argc,argv);
        QTemporaryDir profile;
        if(!profile.isValid()||!Paths::selectDataDir(profile.path()))return 227;
        Settings::load();Settings::applyUiFont();Settings::setPinned(true);
        GroupModel groups;HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        const QString longName=QStringLiteral("特别长的目标分组名称").repeated(80);
        groups.insert(groups.count(),Group{longName,40,1});
        auto *item=PhraseItem::create(QString(),QStringLiteral("右键测试"),groups.currentName(),QString());
        auto *list=window.phraseList();
        list->insertItem(0,item); window.refreshFilter();window.summon();
        app.processEvents();
        const auto before=window.frameGeometry();
        const auto invocations=PhraseItem::invocationCount(item);
        auto *viewport=list->viewport();
        const QPoint local=list->visualItemRect(item).center();
        if(!viewport->rect().contains(local))return 228;
        const QPoint global=viewport->mapToGlobal(local);
        QMouseEvent rightPress(QEvent::MouseButtonPress,QPointF(local),QPointF(global),Qt::RightButton,Qt::RightButton,Qt::NoModifier);
        QMouseEvent rightRelease(QEvent::MouseButtonRelease,QPointF(local),QPointF(global),Qt::RightButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(viewport,&rightPress); QApplication::sendEvent(viewport,&rightRelease);
        if(window.frameGeometry()!=before||PhraseItem::invocationCount(item)!=invocations)return 235;
        int outcome=229;
        QTimer::singleShot(0,&window,[&]{
            auto *menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if(!menu)return;
            if(window.frameGeometry()!=before||window.isMaximized())outcome=230;
            else {
                for(auto *action:menu->actions()){
                    auto *sub=action->menu();
                    if(!sub)continue;
                    outcome=231;
                    for(auto *target:sub->actions()){
                        if(target->data().toString()!=longName)continue;
                        outcome=target->text().size()<longName.size()&&sub->sizeHint().width()<=420?0:232;
                    }
                }
            }
            menu->close();
        });
        QContextMenuEvent context(QContextMenuEvent::Mouse,local,global);
        QApplication::sendEvent(viewport,&context);
        app.processEvents();
        if(outcome)return outcome;
        if(window.frameGeometry()!=before||PhraseItem::invocationCount(item)!=invocations)return 233;
        QMouseEvent press(QEvent::MouseButtonPress,QPointF(local),QPointF(global),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease,QPointF(local),QPointF(global),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(viewport,&press);QApplication::sendEvent(viewport,&release);
        return PhraseItem::invocationCount(item)==invocations+1?0:234;
    }
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--navigation-fixture") {
        QApplication app(argc,argv);configureUiFont();
        QTemporaryDir isolatedProfile;
        if(!isolatedProfile.isValid()||!Paths::selectDataDir(isolatedProfile.path()))return 83;
        if(Paths::selectDataDir("relative-invalid")||Paths::selectDataDir(isolatedProfile.filePath("missing")))return 85;
        if(Paths::dataDir()!=QFileInfo(isolatedProfile.path()).canonicalFilePath())return 86;
        Settings::load();
        Settings::applyUiFont();
        QFileInfo settingsInfo(Paths::settingsFile());
        const auto modified=settingsInfo.lastModified();
        Settings::load();settingsInfo.refresh();
        if(settingsInfo.lastModified()!=modified)return 102;
        GroupModel groups; HotkeyRegistry hotkeys;MainWindow window(groups,hotkeys);
        SettingsWindow fontSettings(nullptr,&window,hotkeys);
        auto *fontFamily=fontSettings.findChild<QFontComboBox*>("uiFontFamily");
        auto *fontSize=fontSettings.findChild<QSpinBox*>("uiFontSize");
        auto *fontApply=fontSettings.findChild<QPushButton*>("settingsApplyButton");
        if(!fontFamily||!fontSize||!fontApply)return 148;
        auto *settingsTabs=fontSettings.findChild<QTabWidget*>("settingsTabs");
        auto *fontPreview=fontSettings.findChild<QLabel*>("settingsFontPreview");
        auto *resetFont=fontSettings.findChild<QPushButton*>("settingsResetFont");
        if(!settingsTabs||settingsTabs->count()!=5||!fontPreview||!resetFont)return 201;
        const QStringList titles{QStringLiteral("常规"),QStringLiteral("外观"),QStringLiteral("输入"),QStringLiteral("高级"),QStringLiteral("关于")};
        for(int i=0;i<titles.size();++i)if(settingsTabs->tabText(i)!=titles.at(i))return 202;
        const QString savedFamily=Settings::uiFontFamily();
        const int savedSize=Settings::uiFontSize();
        fontFamily->setCurrentFont(QFont(QStringLiteral("Arial")));
        fontSize->setValue(14);
        if(!fontApply->isEnabled()||fontPreview->font().family()!=QStringLiteral("Arial")||fontPreview->font().pointSize()!=14)return 149;
        fontApply->click();
        if(QApplication::font().family()!=QStringLiteral("Arial")||QApplication::font().pointSize()!=14)return 150;
        Settings::load();
        if(Settings::uiFontFamily()!=QStringLiteral("Arial")||Settings::uiFontSize()!=14)return 151;
        fontFamily->setCurrentFont(QFont(savedFamily));fontSize->setValue(savedSize);
        fontApply->click();
        if(Settings::uiFontFamily()!=savedFamily||Settings::uiFontSize()!=savedSize)return 152;
        fontSize->setValue(16);resetFont->click();
        if(fontSize->value()!=11||fontPreview->font().pointSize()!=11)return 203;
        fontFamily->setCurrentFont(QFont(savedFamily));fontSize->setValue(savedSize);
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            fontSettings.resize(760,640);fontSettings.show();app.processEvents();
            for(int i=0;i<settingsTabs->count();++i){settingsTabs->setCurrentIndex(i);app.processEvents();
                if(!fontSettings.grab().save(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("r35-settings-%1.png").arg(i))))return 153;
            }
            settingsTabs->setCurrentIndex(0);
            fontSettings.hide();
        }
        fontSettings.close();
        fontSettings.show();app.processEvents();
        fontSize->setValue(savedSize==18?17:18);
        QTimer::singleShot(0,&app,[]{if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))if(auto *button=box->button(QMessageBox::Cancel))button->click();});
        if(fontSettings.close()||!fontSettings.isVisible()||!fontApply->isEnabled())return 211;
        QTimer::singleShot(0,&app,[]{if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))if(auto *button=box->button(QMessageBox::Discard))button->click();});
        if(!fontSettings.close()||fontSettings.isVisible()||Settings::uiFontSize()!=savedSize)return 212;
        fontSettings.show();fontSize->setValue(savedSize==18?17:18);
        auto *cancelSettings=fontSettings.findChild<QPushButton*>("settingsCancelButton");if(!cancelSettings)return 213;
        cancelSettings->click();if(fontSettings.isVisible()||Settings::uiFontSize()!=savedSize)return 214;
        if(window.groupPanel()->rowCount()!=0||window.groupPanel()->existingWinId()!=0)return 103;
        auto *phrases=window.findChild<QPushButton*>("phrasePageTab");
        auto *vault=window.findChild<QPushButton*>("vaultPageTab");
        if(!phrases||!vault)return 51;
        window.show();app.processEvents();
        if(!phrases->isChecked()||!window.phraseList()->isVisible())return 52;
        auto *quickList=window.phraseList();
        const bool oldBadgeSide=Settings::badgeTopLeft();
        const int oldPadding=Settings::itemPaddingHorizontal();
        Settings::setItemPaddingHorizontal(4);
        for(bool left:{false,true}){
            Settings::setBadgeTopLeft(left);quickList->applyLayout(10,1);app.processEvents();
            const QString expectedPadding=QString("padding: %1px %2px %1px %3px").arg(Settings::itemPaddingVertical()).arg(left?4:26).arg(left?26:4);
            if(!quickList->styleSheet().contains(expectedPadding))return 146;
            if(auto *item=quickList->currentItem()){
                if(quickList->visualItemRect(item).height()<quickList->fontMetrics().height()+2)return 147;
            }
        }
        Settings::setBadgeTopLeft(oldBadgeSide);Settings::setItemPaddingHorizontal(oldPadding);window.reapplyPhraseLayout();
        const QFontInfo actualFont(window.searchBox()->font());
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            QFile f(QDir(QCoreApplication::applicationDirPath()).filePath("r22-font-info.json"));
            if(!f.open(QIODevice::WriteOnly|QIODevice::Truncate))return 120;
            f.write(QJsonDocument(QJsonObject{{"family",actualFont.family()},{"pointSize",actualFont.pointSizeF()},{"weight",int(actualFont.weight())},{"dpi",window.logicalDpiX()}}).toJson());
        }
        auto *surface=window.findChild<QWidget*>("quickPhraseSurface");
        if(!surface||!surface->layout()||!window.layout())return 130;
        const int oldWidth=Settings::mainWidth();
        const int oldHeight=Settings::mainHeight();
        for(const int width:{420,640}){
            Settings::setMainWidth(width);Settings::setMainHeight(450);
            window.applySize();app.processEvents();
            const auto *list=window.phraseList();
            const auto *search=window.searchBox();
            if(!surface->rect().contains(list->geometry())||!surface->rect().contains(search->geometry())||
               list->geometry().intersects(search->geometry())||search->width()<200||list->height()<80)return 131;
        }
        Settings::setMainWidth(oldWidth);Settings::setMainHeight(oldHeight);window.applySize();app.processEvents();
        // Exercise actual configured font sizes, independently of DPI scaling.
        const int originalPointSize=Settings::uiFontSize();
        for(int pointSize:{9,14,18}){
            Settings::setUiFontSize(pointSize);Settings::applyUiFont();window.applySize();window.reapplyPhraseLayout();app.processEvents();
            if(!surface->rect().contains(window.searchBox()->geometry()))return 204;
            for(auto *button:window.findChildren<QPushButton*>()){
                if(!button->isVisible()||button->text().isEmpty())continue;
                if(button->width()<button->fontMetrics().horizontalAdvance(button->text())||button->height()<button->fontMetrics().height())return 205;
            }
            if(auto *item=window.phraseList()->currentItem())
                if(window.phraseList()->visualItemRect(item).height()<window.phraseList()->fontMetrics().height())return 206;
        }
        Settings::setUiFontSize(originalPointSize);Settings::applyUiFont();window.applySize();window.reapplyPhraseLayout();app.processEvents();
        auto *manage=window.findChild<QPushButton*>("phraseManage");
        if(!manage||!manage->isVisible()||window.searchBox()->width()<200)return 116;
        // Simulate a previous-process crash: restore a draft only if its saved
        // source item still matches, without touching the canonical phrase file.
        auto *recoveryItem=window.phraseList()->count()?window.phraseList()->item(0):nullptr;
        if(!recoveryItem)return 283;
        QJsonObject recovery{{"row",0},{"original_text",PhraseItem::text(recoveryItem)},
            {"original_group",PhraseItem::group(recoveryItem)},
            {"original_remark",PhraseItem::remark(recoveryItem)},
            {"original_alias",PhraseItem::searchAlias(recoveryItem)},
            {"original_hotkey",PhraseItem::hotkey(recoveryItem)},
            {"text","r52-recovered-draft"},{"remark","r52-recovered-remark"},
            {"alias",PhraseItem::searchAlias(recoveryItem)},{"hotkey",PhraseItem::hotkey(recoveryItem)}};
        const QString recoveryPath=QDir(Paths::dataDir()).filePath("phrase-drafts.json");
        QJsonObject staleRecovery=recovery;
        staleRecovery["original_text"]=QStringLiteral("stale-source-that-must-not-overwrite");
        staleRecovery["text"]=QStringLiteral("stale-draft-preserve-only");
        if(!DataFile::writeJson(recoveryPath,QJsonDocument(QJsonArray{recovery,staleRecovery})))return 284;
        manage->click();if(!window.isManagingPhrases())return 117;
        if(auto *item=window.phraseList()->currentItem()){
            const int n=PhraseItem::invocationCount(item);
            window.phraseList()->itemClicked(item);
            if(!window.isManagingPhrases()||PhraseItem::invocationCount(item)!=n)return 121;
        }
        auto *manager=window.findChild<QDialog*>("phraseManagerWindow");
        if(!manager||!manager->isWindow()||!manager->isVisible()||window.isVisible())return 118;
        manager->showMinimized();
        app.processEvents();
        if (!manager->isMinimized()) return 1140;
        window.summonByUser();
        app.processEvents();
        if (manager->isMinimized() || !manager->isVisible() || window.isVisible()) return 1141;
        auto *items=manager->findChild<QListView*>("managerItems");
        auto *find=manager->findChild<QLineEdit*>("managerSearch");
        auto *groupView=manager->findChild<QListView*>("managerGroups");
        if(!items||!find||!groupView||items->model()->rowCount()<1)return 122;
        auto *proxy=qobject_cast<QAbstractProxyModel*>(items->model());
        if(!proxy||proxy->sourceModel()!=window.phraseList()->model())return 132;
        auto *countLabel=manager->findChild<QLabel*>("managerCount");
        if(!countLabel||!countLabel->text().contains(QString::number(proxy->rowCount())))return 139;
        items->setCurrentIndex(proxy->mapFromSource(window.phraseList()->model()->index(0,0)));
        auto *recoveredEditor=manager->findChild<QPlainTextEdit*>("managerPreview");
        auto *recoveredRevert=manager->findChild<QPushButton*>("managerRevert");
        if(!recoveredEditor||!recoveredRevert||recoveredEditor->toPlainText()!="r52-recovered-draft"
           ||PhraseItem::text(recoveryItem)=="r52-recovered-draft")return 285;
        recoveredRevert->click();
        QJsonArray retained;
        if(!DataFile::readArray(recoveryPath,retained)||retained.size()!=1
           ||retained.first().toObject().value("text").toString()!="stale-draft-preserve-only"
           ||PhraseItem::text(recoveryItem)=="stale-draft-preserve-only")return 286;
        app.processEvents();
        if(items->sizeHintForRow(0)<items->fontMetrics().height()+12)return 140;
        find->setText("fixture-no-match-7ef991");if(items->model()->rowCount()!=0||items->currentIndex().isValid()||!countLabel->text().contains("0"))return 123;find->clear();
        if(items->model()->rowCount()<1)return 124;
        groupView->setCurrentIndex(groupView->model()->index(0,0));
        auto *testItem=PhraseItem::create("fixture-manager-proxy-only","fixture-remark-proxy",groups.currentName(),"");
        window.phraseList()->addItem(testItem);window.commitPhraseChanges();
        find->setText("fixture-remark-proxy");
        if(proxy->rowCount()!=1||proxy->mapToSource(items->currentIndex()).row()!=window.phraseList()->row(testItem))return 133;
        groupView->setCurrentIndex(groupView->model()->index(1,0));
        if(proxy->rowCount()!=0)return 134;
        testItem->setData(PhraseRole::Favorite,true);window.commitPhraseChanges();
        if(proxy->rowCount()!=1)return 135;
        delete testItem;window.commitPhraseChanges();
        if(proxy->rowCount()!=0||items->currentIndex().isValid())return 136;
        groupView->setCurrentIndex(groupView->model()->index(0,0));find->clear();
        const int priorGroup=groups.currentIndex();
        const int priorCount=groups.count();
        auto *newGroupButton=manager->findChild<QPushButton*>("managerNewGroup");
        if(!newGroupButton)return 141;
        QTimer::singleShot(0,&app,[manager]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            if(dialog->parentWidget()!=manager){dialog->reject();return;}
            if(auto *field=dialog->findChild<QLineEdit*>("groupNameEdit")){
                field->setText("fixture-new-manager-group");dialog->accept();
            }else dialog->reject();
        });
        newGroupButton->click();
        if(groups.count()!=priorCount+1||groupView->currentIndex().data().toString()!="fixture-new-manager-group"||proxy->rowCount()!=0)return 142;
        window.appendPhrasesToGroup("fixture-new-manager-group",{"fixture-new-group-phrase"});
        if(proxy->rowCount()!=1||proxy->mapToSource(items->currentIndex()).data(PhraseRole::Group).toString()!="fixture-new-manager-group")return 143;
        auto *groupActions=manager->findChild<QPushButton*>("managerGroupActions");
        if(!groupActions)return 144;
        bool renameMenuSeen=false,renameDialogSeen=false;
        QTimer::singleShot(0,&app,[&]{
            auto *menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if(!menu||menu->actions().isEmpty())return;
            renameMenuSeen=true;
            menu->setActiveAction(menu->actions().first());
            QTimer::singleShot(0,&app,[&]{
                auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if(!dialog)return;
                if(dialog->parentWidget()!=manager){dialog->reject();return;}
                if(auto *field=dialog->findChild<QLineEdit*>("groupNameEdit")){
                    renameDialogSeen=true;
                    field->setText("fixture-renamed-manager-group");
                    dialog->accept();
                }else dialog->reject();
            });
            QKeyEvent select(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
            QApplication::sendEvent(menu,&select);
        });
        groupActions->click();
        if(!renameMenuSeen||!renameDialogSeen||groups.name(priorCount)!="fixture-renamed-manager-group"||
           groupView->currentIndex().data().toString()!="fixture-renamed-manager-group"||
           proxy->rowCount()!=1||proxy->mapToSource(items->currentIndex()).data(PhraseRole::Group).toString()!="fixture-renamed-manager-group")return 145;
        auto *groupItem=window.phraseList()->item(proxy->mapToSource(items->currentIndex()).row());
        delete groupItem;groups.remove(priorCount);groups.setCurrentIndex(priorGroup);window.commitPhraseChanges();
        groupView->setCurrentIndex(groupView->model()->index(0,0));
        app.processEvents();
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            if(!manager->grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("r26-phrase-manager.png")))return 125;
        }
        // Inline editor: preserve raw directives, isolate unsaved drafts, revert and save.
        auto *inlineText=manager->findChild<QPlainTextEdit*>("managerPreview");
        auto *inlineRemark=manager->findChild<QPlainTextEdit*>("managerRemark");
        auto *inlineSave=manager->findChild<QPushButton*>("managerEdit");
        auto *inlineRevert=manager->findChild<QPushButton*>("managerRevert");
        auto *inlineAdd=manager->findChild<QPushButton*>("managerAdd");
        if(!inlineText||!inlineRemark||!inlineSave||!inlineRevert||!inlineAdd||inlineText->isReadOnly())return 160;
        if(inlineText->height()<=inlineRemark->height()*2)return 198;
        auto *draftItem=PhraseItem::create("r30-original<Enter><sleep 2s>","r30-remark",groups.currentName(),"");
        auto *otherItem=PhraseItem::create("r30-other","",groups.currentName(),"");
        window.phraseList()->addItem(draftItem);window.phraseList()->addItem(otherItem);window.commitPhraseChanges();
        auto selectInline=[&](QListWidgetItem *it){items->setCurrentIndex(proxy->mapFromSource(window.phraseList()->model()->index(window.phraseList()->row(it),0)));};
        selectInline(draftItem);
        if(inlineText->toPlainText()!="r30-original<Enter><sleep 2s>"||inlineSave->isEnabled())return 161;
        inlineText->setPlainText("r30-unsaved<press Ctrl+A>");inlineRemark->setPlainText("draft remark");
        if(!inlineSave->isEnabled()||PhraseItem::text(draftItem)!="r30-original<Enter><sleep 2s>")return 162;
        const QString draftPath=QDir(Paths::dataDir()).filePath("phrase-drafts.json");
        QJsonArray diskDrafts;
        if(!DataFile::readArray(draftPath,diskDrafts)||diskDrafts.isEmpty()
           ||diskDrafts.last().toObject().value("text").toString()!="r30-unsaved<press Ctrl+A>")return 281;
        selectInline(otherItem);selectInline(draftItem);
        if(inlineText->toPlainText()!="r30-unsaved<press Ctrl+A>"||inlineRemark->toPlainText()!="draft remark")return 163;
        inlineRevert->click();
        if(inlineText->toPlainText()!="r30-original<Enter><sleep 2s>"||inlineRemark->toPlainText()!="r30-remark"||inlineSave->isEnabled())return 164;
        diskDrafts=QJsonArray();
        if(!DataFile::readArray(draftPath,diskDrafts)||diskDrafts.size()!=1
           ||diskDrafts.first().toObject().value("text").toString()!="stale-draft-preserve-only")return 282;
        inlineText->setPlainText("r30-saved<Enter>");inlineRemark->setPlainText("r30-saved remark");inlineSave->click();
        if(PhraseItem::text(draftItem)!="r30-saved<Enter>"||PhraseItem::remark(draftItem)!="r30-saved remark"||inlineSave->isEnabled())return 165;
        // Force a real atomic-write failure in the isolated fixture, never the production profile.
        const auto phrasePath=Paths::phrasesFile();
        const auto backupPath=phrasePath+QStringLiteral(".r31-fixture-backup");
        if(!QFile::rename(phrasePath,backupPath)||!QDir().mkdir(phrasePath))return 190;
        inlineText->setPlainText("r31-unsaved-after-write-error");
        bool errorDialogSeen=false;
        QTimer::singleShot(0,&app,[&]{
            if(auto *msg=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){
                errorDialogSeen=msg->windowTitle()==QStringLiteral("保存失败");
                msg->accept();
            }
        });
        inlineSave->click();
        const bool rollbackOk=errorDialogSeen&&PhraseItem::text(draftItem)=="r30-saved<Enter>"&&inlineText->toPlainText()=="r31-unsaved-after-write-error"&&inlineSave->isEnabled();
        if(!QDir().rmdir(phrasePath)||!QFile::rename(backupPath,phrasePath))return 191;
        if(!rollbackOk)return 192;
        inlineRevert->click();
        if(inlineText->toPlainText()!="r30-saved<Enter>"||inlineSave->isEnabled())return 193;
        const int beforeAdd=window.phraseList()->count();inlineAdd->click();
        if(inlineText->toPlainText()!=""||!inlineRevert->isEnabled()||inlineSave->isEnabled()||window.phraseList()->count()!=beforeAdd)return 166;
        inlineText->setPlainText("r30-new<sleep 1s>");inlineSave->click();
        if(window.phraseList()->count()!=beforeAdd+1||inlineSave->isEnabled()||inlineText->toPlainText()!="r30-new<sleep 1s>")return 167;
        inlineAdd->click();inlineText->setPlainText("discard me");inlineRevert->click();
        if(window.phraseList()->count()!=beforeAdd+1||inlineSave->isEnabled())return 168;
        for(auto *w:QApplication::topLevelWidgets())if(w->isVisible()&&w!=manager&&w!=&window&&w->windowTitle().contains(QStringLiteral("修改短语")))return 170;
        for(int i=window.phraseList()->count()-1;i>=0;--i){
            auto *it=window.phraseList()->item(i);
            if(PhraseItem::text(it).startsWith("r30-"))window.discardPhrase(it);
        }
        window.commitPhraseChanges();
        // Select several rows in a realistically sized library and migrate them in one save.
        auto *move = manager->findChild<QPushButton *>("managerMove");
        auto *managerGroupView = manager->findChild<QListView *>("managerGroups");
        if (!move || !managerGroupView || groups.count() < 2) return 321;
        const QString from = groups.name(0), to = groups.name(1);
        QList<QListWidgetItem *> batch;
        for (int i = 0; i < 350; ++i) {
            auto *item = PhraseItem::create(QStringLiteral("batch-body-%1").arg(i), QStringLiteral("批量示例"), from, QString());
            window.phraseList()->addItem(item);
            if (i % 50 == 0) batch.append(item);
        }
        window.commitPhraseChanges();
        managerGroupView->setCurrentIndex(managerGroupView->model()->index(0, 0));
        auto selectBatch = [&] {
            items->selectionModel()->clearSelection();
            for (auto *item : batch) {
                const auto source = window.phraseList()->model()->index(window.phraseList()->row(item), 0);
                items->selectionModel()->select(proxy->mapFromSource(source), QItemSelectionModel::Select | QItemSelectionModel::Rows);
            }
        };
        auto chooseTarget = [&] {
            if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                dialog->setTextValue(to);
                dialog->accept();
            }
        };
        selectBatch();
        if (!move->isEnabled() || inlineText->isEnabled()) return 322;
        const QString movePath = Paths::phrasesFile();
        const QString moveBackup = movePath + ".batch-fixture";
        if (!QFile::rename(movePath, moveBackup) || !QDir().mkdir(movePath)) return 328;
        bool moveError = false;
        QTimer::singleShot(0, &app, [&] {
            chooseTarget();
            QTimer::singleShot(0, &app, [&] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    moveError = box->windowTitle() == QStringLiteral("移动失败");
                    box->accept();
                }
            });
        });
        move->click();
        if (!QDir().rmdir(movePath) || !QFile::rename(moveBackup, movePath) || !moveError) return 329;
        for (auto *item : batch) if (PhraseItem::group(item) != from) return 330;
        selectBatch();
        QTimer::singleShot(0, &app, chooseTarget);
        move->click();
        for (auto *item : batch) if (PhraseItem::group(item) != to) return 323;
        QJsonObject batchDisk;
        if (!DataFile::readObject(Paths::phrasesFile(), batchDisk)) return 324;
        int movedOnDisk = 0;
        for (const auto &value : batchDisk.value("groups").toArray()) {
            const auto group = value.toObject();
            if (group.value("group").toString() != to) continue;
            for (const auto &phrase : group.value("phrases").toArray())
                if (phrase.toObject().value("text").toString().startsWith("batch-body-")) ++movedOnDisk;
        }
        if (movedOnDisk != batch.size()) return 325;
        managerGroupView->setCurrentIndex(managerGroupView->model()->index(0, 0));
        // Exit cancellation must retain an unsaved draft; explicit discard must close management.
        if(proxy->rowCount()>0){
            items->setCurrentIndex(proxy->index(0,0));
            const auto original=inlineText->toPlainText();
            inlineText->setPlainText(original+QStringLiteral(" exit-draft"));
            QTimer::singleShot(0,&app,[]{
                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    if(auto *cancel=box->button(QMessageBox::Cancel))cancel->click();
            });
            if(window.prepareToExit()||!window.isManagingPhrases()||inlineText->toPlainText()!=original+QStringLiteral(" exit-draft"))return 194;
            QTimer::singleShot(0,&app,[]{
                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    if(auto *discard=box->button(QMessageBox::Discard))discard->click();
            });
            if(!window.prepareToExit()||window.isManagingPhrases())return 195;
        }
        manager->reject();if(window.isManagingPhrases()||proxy->sourceModel())return 119;
        int exitRequests=0;
        const auto exitConnection=QObject::connect(&window,&MainWindow::exitRequested,&app,[&]{++exitRequests;});
        const bool originalClosePolicy=Settings::closeToTray();Settings::setCloseToTray(false);
        const bool originalAsk=Settings::askBeforeClose();Settings::setAskBeforeClose(false);
        window.close();
        if(exitRequests!=1||!window.isVisible())return 196;
        Settings::setCloseToTray(originalClosePolicy);Settings::setAskBeforeClose(originalAsk);
        window.closeToTray();
        if(exitRequests!=1||window.isVisible())return 197;
        QObject::disconnect(exitConnection);
        window.summon();app.processEvents();
        window.closeToTray();window.applyAlwaysOnTop();if(window.isVisible())return 199;
        const auto oldPos=Settings::windowPos(WindowSlot::Main);
        Settings::setWindowPos(WindowSlot::Main,QPoint(-30000,-30000));window.summon();app.processEvents();
        if(!QGuiApplication::screenAt(window.frameGeometry().topLeft()))return 200;
        Settings::setWindowPos(WindowSlot::Main,oldPos);window.summon();
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            if(!window.grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("r23-phrase-preview.png")))return 63;
        }
        auto *tabs=window.findChild<QTabBar*>("phraseGroupTabs");
        if(!tabs||tabs->count()!=groups.count()+2)return 75;
        auto *list=window.phraseList();
        auto *first=PhraseItem::create("sample-ordinary","",groups.currentName(),"");
        auto *second=PhraseItem::create("sample-favorite","","fixture-other","");
        second->setData(PhraseRole::Favorite,true);
        list->addItem(first);list->addItem(second);
        PhraseItem::recordInvocation(first);
        PhraseItem::recordInvocation(second);PhraseItem::recordInvocation(second);
        auto ranked=PhraseItem::frequentlyUsed(*list,2);
        if(ranked.size()!=2||ranked[0]!=second||ranked[1]!=first)return 90;
        if(!window.findChild<QPushButton*>("phraseFrequent"))return 91;
        bool foundFavorite=false;
        for(const auto &g:PhraseStore::toJson(*list,groups)){
            for(const auto &p:g.toObject().value("phrases").toArray()){
                auto o=p.toObject();
                if(o.value("text").toString()=="sample-favorite")foundFavorite=o.value("favorite").toBool()&&o.value("invocations").toInt()==2;
            }
        }
        if(!foundFavorite)return 82;
        tabs->setCurrentIndex(0);if(first->isHidden()||second->isHidden())return 76;
        tabs->setCurrentIndex(1);if(!first->isHidden()||second->isHidden())return 77;
        tabs->setCurrentIndex(groups.currentIndex()+2);if(first->isHidden()||!second->isHidden())return 78;
        if(groups.count()>1){
            const int oldGroup=groups.currentIndex();
            const int nextGroup=(oldGroup+1)%groups.count();
            tabs->setCurrentIndex(nextGroup+2);
            if(groups.currentIndex()!=nextGroup||tabs->currentIndex()!=nextGroup+2)return 87;
            tabs->setCurrentIndex(oldGroup+2);
        }
        // No-result searches must never leave a stale hidden selection.
        tabs->setCurrentIndex(0);
        list->setCurrentItem(first);
        window.searchBox()->setText("fixture-no-match-7ef991");
        if(list->currentItem()!=nullptr||!list->visibleItems().isEmpty())return 92;
        const int beforeCount=PhraseItem::invocationCount(first);
        window.outputPhrase(first);
        if(PhraseItem::invocationCount(first)!=beforeCount)return 93;
        window.searchBox()->clear();
        if(list->visibleItems().isEmpty()||!list->currentItem()||list->currentItem()->isHidden())return 94;
        // Stats are coalesced; explicit flush persists them and ordinary edits still save immediately.
        QFile statsFile(Paths::phrasesFile());
        if(!statsFile.open(QIODevice::ReadOnly))return 98;
        const QByteArray original=statsFile.readAll();statsFile.close();
        for(int i=0;i<20;++i)window.recordPhraseInvocation(first);
        if(!statsFile.open(QIODevice::ReadOnly)||statsFile.readAll()!=original)return 99;
        statsFile.close();
        window.flushPendingPhraseStats();
        QJsonObject stats;
        if(!DataFile::readObject(Paths::phrasesFile(),stats))return 100;
        bool countSaved=false;
        for(const auto &g:stats.value("groups").toArray())for(const auto &p:g.toObject().value("phrases").toArray()){
            auto o=p.toObject();
            if(o.value("text").toString()=="sample-ordinary")countSaved=o.value("invocations").toInt()==beforeCount+20;
        }
        if(!countSaved)return 101;
        delete first;delete second;
        window.groupPanel()->show();
        if(!window.groupPanel()->isVisible()||window.groupPanel()->rowCount()!=groups.count()+2)return 104;
        window.groupPanel()->hide();
        if(window.groupPanel()->isVisible())return 105;
        vault->click();app.processEvents();
        if(!VaultDialog::active()||!vault->isChecked()||window.phraseList()->isVisible()||!window.hasBlockingWindow())return 53;
        phrases->click();app.processEvents();
        if(VaultDialog::active()||!phrases->isChecked()||!window.phraseList()->isVisible())return 54;
        vault->click();app.processEvents();
        window.hide();app.processEvents();
        if(VaultDialog::active()||!phrases->isChecked())return 55;
        BrowseHook::stop();return 0;
    }
#endif // LEXKEY_ENABLE_FIXTURES
    // Unknown/diagnostic options must never fall through into ordinary startup,
    // profile loading or single-instance notification.
    if(argc!=1 && !(argc==2 && (QString::fromLocal8Bit(argv[1])=="--autostart" ||
                                 QString::fromLocal8Bit(argv[1])=="--create-admin-task"))) return 64;
    StartupTiming::begin();
    bool autostarted = false;
    // Persist the explicitly chosen profile across ordinary restarts. Never guess an older profile.
    QFile profileLocation(Paths::appDir()+"/data-location.txt");
    if(profileLocation.exists()){
        bool ok=false;
        if(profileLocation.open(QIODevice::ReadOnly)&&profileLocation.size()<=4096){
            auto directory=QString::fromUtf8(profileLocation.readAll()).trimmed();
            if(directory.startsWith(QChar(0xfeff)))directory.remove(0,1);
            ok=!directory.isEmpty()&&Paths::selectDataDir(directory);
        }
        if(!ok){
            QApplication errorApp(argc,argv);
            QMessageBox::critical(nullptr,QStringLiteral("语钥 LexKey"),QStringLiteral("data-location.txt 指向的数据目录无效。请修正路径，或移除该配置恢复独立数据目录。"));
            return 84;
        }
    } // 注册表 Run 项和计划任务都会带上 --autostart
    for (int i = 1; i < argc; ++i) {
        // 提权去建计划任务的那份实例：建完就退出，退出码告诉等着它的实例成没成。
        // 必须在单实例检测之前处理，否则会被当成第二个实例拦下
        if (QString(argv[i]) == "--create-admin-task") return AutoStart::createAdminTask() ? 0 : 1;
        if (QString(argv[i]) == "--autostart") autostarted = true;
    }

    // 必须在 QApplication 之前：后启动的实例要在什么 Qt 对象都还没建的时候就退出
    if (SingleInstance::notifyIfRunning()) return 0;

    // 先恢复可能在上次崩溃时中断的多文件备份导入，再允许迁移或读取设置。
    QString importRecoveryError;
    if (!Backup::recoverImportTransaction(importRecoveryError)) {
        QApplication recoveryApp(argc, argv);
        QMessageBox::critical(nullptr, QStringLiteral("语钥 · 数据恢复"),
            QStringLiteral("检测到未完成的数据导入事务，语钥已停止启动以保护原始数据。\n\n%1\n\n请勿删除数据目录中的事务日志或旧快照。")
                .arg(importRecoveryError));
        return 86;
    }

    // 2.1.0 以前的数据文件搬进 data/。要赶在下面读“以管理员权限启动”之前
    DataFile::migrateLegacyFiles();

    // “以管理员权限启动”：手动启动时自己提权重开一份。放在单实例检测之后——已经在跑时双击 exe 只是想叫出窗口，不该弹 UAC。
    // 开机自启的那份绝不走这里：要么由计划任务直接以管理员权限起来，要么宁可这次以普通权限跑，也不在开机时弹 UAC
    if (Settings::readRunAsAdminFromFile() && !Elevation::isProcessElevated() && !autostarted) {
        SingleInstance::release(); // 先让出互斥体，否则提权的那份会被单实例检测拦下
        if (Elevation::relaunchElevated()) return 0;
        SingleInstance::notifyIfRunning(); // 用户拒绝了 UAC：抢回互斥体，以普通权限接着跑
    }

    StartupTiming::mark("pre_qt");
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName("LexKey");
    QGuiApplication::setApplicationDisplayName(QStringLiteral("语钥"));
    QCoreApplication::setOrganizationName("LexKey");
    app.setWindowIcon(QIcon(Paths::icon("lexkey.ico")));
    // Do not present an empty/default profile as valid when an existing file is unreadable.
    QJsonObject existing;
    if (!DataFile::writesBlocked(Paths::settingsFile())) DataFile::readObject(Paths::settingsFile(), existing);
    if (!DataFile::writesBlocked(Paths::phrasesFile())) DataFile::readObject(Paths::phrasesFile(), existing);
    if (DataFile::writesBlocked(Paths::settingsFile()) || DataFile::writesBlocked(Paths::phrasesFile())) {
        QMessageBox::critical(nullptr, QStringLiteral("语钥 · 数据保护"),
            QStringLiteral("现有数据无法安全读取或保留，本次启动已停止。原文件不会被默认数据覆盖。请检查文件占用、权限及磁盘后重启。"));
        return 87;
    }
    StartupTiming::mark("qt_initialized");
    LexKeyApp lexKeyApp(autostarted);
    StartupTiming::finish();
    return app.exec();
}
