#pragma once

#include "output/outputparser.h"
#include "output/clipboardsnapshot.h"

#include <QObject>
#include <QTimer>
#include <QVector>

// 把一段高级输入按动作串行执行，动作之间隔 Settings::outputDelayMs()。
// 同一时间只有一个成员计时器在等待，停掉它就能一次性作废所有尚未执行的步骤。
class OutputRunner : public QObject {
  public:
    // 正在输出时忽略新的请求；批量编辑期间也忽略
    static void start(const QString &text, quintptr expectedWindow=0, quintptr expectedFocus=0, unsigned long expectedPid=0);
    // 锁屏、注销、会话断开、睡眠时调用；没有正在输出就什么也不做
    static void stop();

  private:
    enum class Step {
        None,
        NextAction,
        PasteText,
        WriteFileClipboard,
        PasteFile,
        FinishSleep,
        RestoreClipboard,
    };

    explicit OutputRunner(const QVector<OutputAction> &actions, QObject *parent);
    ~OutputRunner() override;

    void run();
    void finish();
    void abort(const QString &reason);
    void waitFor(int ms, Step step);
    void finishAction();
    void runWaitingStep();
    void runCurrentAction();
    void paste();
    // 设置里开了“切换窗口就停止”时，每次真正发按键前核对前台程序还是不是开始输出时那个
    bool targetStillInFront(bool pendingAction=false);
    bool clipboardStillUnchanged() const;
    void restoreClipboardIfUnchanged();

    QVector<OutputAction> actions_;
    int index_ = 0;
    QTimer timer_;
    Step waitingStep_ = Step::None;
    OutputAction pendingFile_;
    bool ended_ = false;
    quintptr expectedWindow_ = 0;
    quintptr expectedFocus_ = 0;
    unsigned long expectedPid_ = 0;
    bool directTextInput_ = false;
    bool stopOnSwitch_ = true;
    bool singleClipboardPaste_=false;
    bool mumuClipboard_=false;
    quintptr directTarget_ = 0;
    quintptr directFocus_ = 0; // Lock direct Unicode injection to the original focused control.
    unsigned long clipboardSequence_ = 0;
    bool clipboardText_ = false;
    QString clipboardTextContent_; // 普通文本粘贴前校验剪贴板所有权与预期内容
    ClipboardSnapshot clipboardSnapshot_;
    bool clipboardPayloadWritten_ = false;
    unsigned long targetProcess_ = 0; // 输出开始时绑定的目标进程 ID

    static OutputRunner *current_;
};
