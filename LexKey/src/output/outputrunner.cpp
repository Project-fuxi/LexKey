#include "output/outputrunner.h"

#include "core/settings.h"
#include "output/keyinjector.h"
#include "output/outputtarget.h"
#include "ui/batchedit.h"
#include "ui/vaultdialog.h"
#include "ui/popups.h"

#include <QApplication>
#include <QClipboard>
#include <QMessageBox>
#include <QMimeData>
#include <QFileInfo>

#include <windows.h>

OutputRunner *OutputRunner::current_ = nullptr;

void OutputRunner::start(const QString &text, quintptr expectedWindow, quintptr expectedFocus, unsigned long expectedPid) {
    if (BatchEdit::isActive()) return; // 否则短语会被直接粘进正在编辑的临时文件
    if (VaultDialog::active()) return;
    if (current_) {showCursorHint(QStringLiteral("上一条短语仍在输入，请稍后重试。"),3000);return;}
    current_ = new OutputRunner(parseOutputActions(text), qApp);
    current_->expectedWindow_=expectedWindow;
    current_->expectedFocus_=expectedFocus;
    current_->expectedPid_=expectedPid;
    current_->run();
}

void OutputRunner::stop() {
    if (current_) current_->finish();
}

OutputRunner::OutputRunner(const QVector<OutputAction> &actions, QObject *parent) : QObject(parent), actions_(actions), timer_(this) {
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this]() {
        runWaitingStep();
    });
}

OutputRunner::~OutputRunner() {
    // 正常情况下 finish() 早已清理过；随 QApplication 一起销毁时再兜底一次
    timer_.stop();
    if (current_ == this) current_ = nullptr;
}

void OutputRunner::run() {
    directTextInput_ = Settings::directTextInput();
    stopOnSwitch_ = Settings::stopOutputOnWindowSwitch();
    const HWND target = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    directTarget_ = reinterpret_cast<quintptr>(target);
    targetProcess_ = pid;
    if(!directTextInput_&&actions_.size()==1&&actions_.first().type==OutputAction::Type::Text&&pid){
        HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(process){
            wchar_t path[32768]={};DWORD length=32768;
            if(QueryFullProcessImageNameW(process,0,path,&length))
                mumuClipboard_=OutputTarget::mumuClipboardCompatibility(QFileInfo(QString::fromWCharArray(path,length)).fileName(),false,true);
            CloseHandle(process);
        }
    }
    if(expectedWindow_){
        GUITHREADINFO info={};info.cbSize=sizeof(info);
        const DWORD thread=GetWindowThreadProcessId(target,nullptr);
        if(!thread||!GetGUIThreadInfo(thread,&info)||
           !OutputTarget::sameFocusedTarget(expectedWindow_,expectedFocus_,expectedPid_,
               directTarget_,reinterpret_cast<quintptr>(info.hwndFocus),pid)){
            abort(QStringLiteral("原输入控件已变化，未发送内容。"));return;
        }
        directFocus_=expectedFocus_;
    }
    singleClipboardPaste_ = actions_.size() == 1
        && (actions_.first().type == OutputAction::Type::Text || actions_.first().type == OutputAction::Type::File);
    if (!expectedWindow_ && (directTextInput_ || singleClipboardPaste_)) {
        const DWORD thread = GetWindowThreadProcessId(target, nullptr);
        GUITHREADINFO info = {}; info.cbSize = sizeof(info);
        if (thread && GetGUIThreadInfo(thread, &info) && info.hwndFocus) {
            directFocus_ = reinterpret_cast<quintptr>(info.hwndFocus);
        } else {
            abort(QStringLiteral("无法确认输入控件，已取消输出。"));
            return;
        }
    }
    clipboardSequence_ = GetClipboardSequenceNumber();
    clipboardTextContent_.clear();
    if (!targetStillInFront()) {
        abort(QStringLiteral("无有效输入目标，已取消输出。"));
        return;
    }
    {
        bool needsClipboard = false;
        for (const auto &action : actions_) {
            if ((!directTextInput_ && action.type == OutputAction::Type::Text) || action.type == OutputAction::Type::File) {
                needsClipboard = true;
                break;
            }
        }
        if (needsClipboard) {
            const unsigned long beforeSnapshot = GetClipboardSequenceNumber();
            if (!clipboardSnapshot_.capture(QApplication::clipboard()->mimeData())) {
                abort(QStringLiteral("当前剪贴板内容无法安全暂存（超过 16 MiB 或格式不可用），已取消输出。"));
                return;
            }
            const unsigned long afterSnapshot = GetClipboardSequenceNumber();
            if (beforeSnapshot != afterSnapshot) {
                abort(QStringLiteral("准备输出时剪贴板发生变化，未覆盖新内容。"));
                return;
            }
            clipboardSequence_ = afterSnapshot;
        }
    }
    if (directTextInput_) {
        for (const auto &action : actions_) {
            if (action.type == OutputAction::Type::Text && !KeyInjector::canSendUnicodeText(action.text)) {
                abort(QStringLiteral("直接输入仅支持单行文本。多行短语请在设置中关闭直接输入模式后重试。"));
                return;
            }
        }

    }
    if (!KeyInjector::releasePressedModifiers()) {
        abort(QStringLiteral("系统拒绝输入，已取消。"));
        return;
    }
    runCurrentAction();
}

// 正常结束、可靠的发送失败、系统事件打断都走这里
void OutputRunner::finish() {
    if (ended_) return;
    ended_ = true;
    timer_.stop();
    waitingStep_ = Step::None;
    restoreClipboardIfUnchanged();
    clipboardTextContent_.fill(QChar(0));
    clipboardTextContent_.clear();
    for (auto &action : actions_) {
        action.text.fill(QChar(0));
        action.text.clear();
        action.filePath.fill(QChar(0));
        action.filePath.clear();
    }
    pendingFile_.text.fill(QChar(0));
    pendingFile_.text.clear();
    pendingFile_.filePath.fill(QChar(0));
    pendingFile_.filePath.clear();
    if (current_ == this) current_ = nullptr;
    deleteLater();
}

void OutputRunner::abort(const QString &reason) {
    finish();
    showCursorHint(reason,4200);
}

void OutputRunner::waitFor(int ms, Step step) {
    if (ended_) return;
    waitingStep_ = step;
    timer_.start(qMax(0, ms));
}

void OutputRunner::finishAction() {
    if (index_ >= actions_.size()) {
        if (clipboardPayloadWritten_ && clipboardSnapshot_.isValid() && clipboardStillUnchanged()) {
            waitFor(OutputTarget::clipboardRestoreMs(mumuClipboard_), Step::RestoreClipboard); // 给目标应用时间读取剪贴板，再恢复调用前的内容
        } else {
            finish();
        }
        return;
    }
    waitFor(Settings::outputDelayMs(), Step::NextAction);
}

// 比进程而不是窗口：目标程序自己弹个对话框、换个子窗口不算切走
bool OutputRunner::targetStillInFront(bool pendingAction) {
    const HWND current = GetForegroundWindow();
    DWORD process = 0;
    GetWindowThreadProcessId(current, &process);
    if(OutputTarget::requiresExactFocus(directTextInput_,singleClipboardPaste_,expectedWindow_!=0,
                                          pendingAction?index_==1:index_==0)){
        GUITHREADINFO info={};info.cbSize=sizeof(info);
        const DWORD thread=GetWindowThreadProcessId(current,nullptr);
        if(!thread||!GetGUIThreadInfo(thread,&info)||
           !OutputTarget::sameFocusedTarget(directTarget_,directFocus_,targetProcess_,
               reinterpret_cast<quintptr>(current),reinterpret_cast<quintptr>(info.hwndFocus),process))return false;
    }
    return OutputTarget::allows(directTarget_, targetProcess_,
                                reinterpret_cast<quintptr>(current), process,
                                GetCurrentProcessId(), directTextInput_, stopOnSwitch_);
}

bool OutputRunner::clipboardStillUnchanged() const {
    if (!clipboardPayloadWritten_)
        return OutputTarget::clipboardUnchanged(clipboardSequence_, GetClipboardSequenceNumber());

    if (clipboardText_) {
        // Text equality and Qt ownership alone are insufficient: another process
        // may replace the clipboard with identical text between two steps.
        // Check the native sequence on both sides of the Qt clipboard read.
        const unsigned long before = GetClipboardSequenceNumber();
        if (!OutputTarget::clipboardUnchanged(clipboardSequence_, before)) return false;
        const QString observed = QApplication::clipboard()->text();
        const bool owned = QApplication::clipboard()->ownsClipboard();
        const unsigned long after = GetClipboardSequenceNumber();
        return OutputTarget::clipboardTextTransactionUnchanged(
            clipboardSequence_, before, after, clipboardTextContent_, observed, owned);
    }

    // File drops (including failed writes after EmptyClipboard) have a native owner.
    DWORD ownerPid=0;
    GetWindowThreadProcessId(GetClipboardOwner(),&ownerPid);
    return ownerPid==GetCurrentProcessId() &&
        OutputTarget::clipboardUnchanged(clipboardSequence_,GetClipboardSequenceNumber());
}

void OutputRunner::restoreClipboardIfUnchanged() {
    if (!clipboardSnapshot_.isValid()) {
        clipboardSnapshot_.clear();
        clipboardPayloadWritten_ = false;
        return;
    }

    if (clipboardPayloadWritten_ && clipboardStillUnchanged()) {
        if (QMimeData *previous = clipboardSnapshot_.createMimeData()){
            // Preparing MIME data can take time; do not restore over a newer sequence.
            if(OutputTarget::clipboardUnchanged(clipboardSequence_,GetClipboardSequenceNumber()))
                QApplication::clipboard()->setMimeData(previous,QClipboard::Clipboard);
            else delete previous;
        }
    }

    // If another app took ownership or changed the text, never overwrite that newer clipboard.
    clipboardSnapshot_.clear();
    clipboardPayloadWritten_ = false;
}

void OutputRunner::paste() {
    const bool singlePaste = singleClipboardPaste_ || (expectedWindow_ && index_==1);
    const HWND foreground = GetForegroundWindow();
    const DWORD thread = GetWindowThreadProcessId(foreground, nullptr);
    GUITHREADINFO info = {}; info.cbSize = sizeof(info);
    const bool focusChanged = singlePaste && directFocus_ &&
        (!thread || !GetGUIThreadInfo(thread, &info) || reinterpret_cast<quintptr>(info.hwndFocus) != directFocus_);
    if (!targetStillInFront(true) || (singlePaste && reinterpret_cast<quintptr>(foreground) != directTarget_) || focusChanged) {
        abort(QStringLiteral("输入目标已改变，已中止。请检查已输出内容。"));
        return;
    }
    if (!clipboardStillUnchanged()) {
        abort(QStringLiteral("剪贴板已改变，未继续粘贴。"));
        return;
    }
    // Clipboard reads may dispatch messages: confirm the same target again just before sending.
    const HWND finalForeground=GetForegroundWindow();
    const DWORD finalThread=GetWindowThreadProcessId(finalForeground,nullptr);
    GUITHREADINFO finalInfo={};finalInfo.cbSize=sizeof(finalInfo);
    if(!targetStillInFront(true)||
       (singlePaste&&reinterpret_cast<quintptr>(finalForeground)!=directTarget_)||
       (singlePaste&&directFocus_&&(!finalThread||!GetGUIThreadInfo(finalThread,&finalInfo)||
         reinterpret_cast<quintptr>(finalInfo.hwndFocus)!=directFocus_))){
        abort(QStringLiteral("输入目标已改变，未继续粘贴。"));return;
    }
    if(!OutputTarget::clipboardUnchanged(clipboardSequence_,GetClipboardSequenceNumber())){
        abort(QStringLiteral("剪贴板已改变，未继续粘贴。"));return;
    }
    const bool sent = KeyInjector::sendCtrlV();
    if (sent) finishAction();
    else abort(QStringLiteral("系统拒绝粘贴，未自动重试。"));
}

void OutputRunner::runWaitingStep() {
    if (ended_) return;
    const Step step = waitingStep_;
    waitingStep_ = Step::None;
    switch (step) {
    case Step::NextAction:
        runCurrentAction();
        break;
    case Step::PasteText:
    case Step::PasteFile:
        paste();
        break;
    case Step::WriteFileClipboard: {
        if (!targetStillInFront(true) || !clipboardStillUnchanged()){
            abort(QStringLiteral("文件输入已中止：目标或剪贴板改变。"));break;
        }
        bool touched=false;
        const bool installed=KeyInjector::setClipboardFile(pendingFile_.filePath,&clipboardSequence_,&touched);
        if(touched){
            clipboardText_=false;
            clipboardTextContent_.clear();
            clipboardPayloadWritten_=true;
        }
        if(!installed)abort(QStringLiteral("文件剪贴板写入失败，已中止。"));
        else waitFor(50, Step::PasteFile);
        break;
    }
    case Step::FinishSleep:
        finishAction();
        break;
    case Step::RestoreClipboard:
        restoreClipboardIfUnchanged();
        finish();
        break;
    case Step::None:
        break;
    }
}

void OutputRunner::runCurrentAction() {
    if (ended_) return;
    if (index_ >= actions_.size()) {
        finish();
        return;
    }

    if (!targetStillInFront()) {
        abort(QStringLiteral("输入目标已改变，已中止。请检查已输出内容。"));
        return;
    }
    const OutputAction action = actions_.at(index_++);
    switch (action.type) {
    case OutputAction::Type::Text:
        if (directTextInput_) {
            if (targetStillInFront(true) && KeyInjector::sendUnicodeText(action.text, directTarget_, directFocus_)) finishAction();
            else abort(QStringLiteral("直接输入未完成，请检查目标内容。"));
            break;
        }
        if (!clipboardStillUnchanged()) {
            abort(QStringLiteral("剪贴板已改变，未覆盖新内容。"));
            return;
        }
        QApplication::clipboard()->setText(action.text);
        clipboardText_ = true;
        clipboardPayloadWritten_ = true;
        clipboardTextContent_ = action.text;
        clipboardSequence_ = GetClipboardSequenceNumber();
        if (!clipboardSequence_ || !QApplication::clipboard()->ownsClipboard()) {
            abort(QStringLiteral("无法确认剪贴板写入，已取消粘贴。"));
            return;
        }
        // 写剪贴板后要等目标程序能读到新内容；立刻粘贴会读到旧内容，粘出空行或上一条
        waitFor(OutputTarget::textClipboardReadyMs(mumuClipboard_), Step::PasteText);
        break;
    case OutputAction::Type::File:
        if (!clipboardStillUnchanged()) {
            abort(QStringLiteral("剪贴板已改变，未覆盖新内容。"));
            return;
        }
        pendingFile_ = action;
        // 微信里连着粘图片偶尔出错，先等 1 秒能规避
        waitFor(1000, Step::WriteFileClipboard);
        break;
    case OutputAction::Type::Press:
        if (targetStillInFront(true) && KeyInjector::sendCombo(action)) finishAction();
        else abort(QStringLiteral("按键输出未完成，请检查目标内容。"));
        break;
    case OutputAction::Type::Sleep:
        waitFor(action.sleepMs, Step::FinishSleep);
        break;
    }
}
