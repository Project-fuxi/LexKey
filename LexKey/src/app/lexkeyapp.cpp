#include "app/lexkeyapp.h"

#include "app/updatechecker.h"
#include "core/files.h"
#include "core/startuptiming.h"
#include "core/settings.h"
#include "hotkey/globalhotkey.h"
#include "output/keyinjector.h"
#include "output/outputrunner.h"
#include "ui/vaultdialog.h"
#include "platform/nativeui.h"
#include "platform/startup.h"
#include "ui/batchedit.h"
#include "ui/grouppanel.h"
#include "ui/mainwindow.h"
#include "ui/popups.h"
#include "ui/settingswindow.h"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QFileInfo>
#include <QLineEdit>
#include <QMessageBox>
#include <QSystemTrayIcon>
#include <QWinEventNotifier>

#include <windows.h>
#include <wtsapi32.h>

// 进程级的 Win32 消息处理：
//   - 锁屏、注销、会话断开、睡眠时立即停止正在进行的高级输入
//   - 主窗口和分组面板呼出时不放 DWM 弹出动画，收起时保留
//   - 点主窗口不激活它（点搜索框除外，那会进入搜索模式）
class AppNativeEventFilter : public QAbstractNativeEventFilter {
  public:
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
};

namespace {
const int kHookWatchdogIntervalMs = 60 * 1000; // 钩子被系统摘掉后最多失灵这么久
} // namespace

LexKeyApp::LexKeyApp(bool autostarted) {
    // 必须抢在任何可能显示主窗口、装浏览钩子的代码之前装好，原因见 HotkeyHook::install
    HotkeyHook::install();
    hookWatchdog_.setInterval(kHookWatchdogIntervalMs);
    connect(&hookWatchdog_, &QTimer::timeout, this, &LexKeyApp::reinstallHooks);
    hookWatchdog_.start();

    // 用户又启动了一次 语钥：后启动的实例置位事件后自己退出，这边把主窗口显示出来
    instanceNotifier_ = new QWinEventNotifier(SingleInstance::showWindowEvent(), this);
    connect(instanceNotifier_, &QWinEventNotifier::activated, this, [this]() {
        ResetEvent(SingleInstance::showWindowEvent()); // 手动重置事件，不重置会一直触发
        if (mainWindow_) mainWindow_->summonByUser();
    });

    qApp->setQuitOnLastWindowClosed(false); // 显式退出统一交由 requestExit，自动收起不结束进程
    StartupTiming::mark("hooks_and_notifier");
    const bool hadSettings=QFileInfo::exists(Paths::settingsFile());
    Settings::load();
    Settings::applyUiFont();
    GlobalHotkey::setEnhancedMode(Settings::enhancedHotkey()); // 赶在 MainWindow 注册短语快捷键之前
    // 纠正程序挪过位置后过期的路径，保证注册表项和计划任务互斥。不打扰模式：这里绝不弹 UAC
    // Debug 版不做：开发时一启动就会把开机自启改指到 build/debug，或者把日常在用那份的自启删掉
#ifndef QT_DEBUG
    StartupTiming::mark("before_autostart");
    // A fresh portable copy must not alter system startup registrations.
    if(hadSettings||Settings::autoStart())AutoStart::apply(true);
    StartupTiming::mark("after_autostart");
#endif

    mainWindow_ = std::make_unique<MainWindow>(groups_, hotkeys_);
    StartupTiming::mark("main_window_created");
    nativeFilter_ = std::make_unique<AppNativeEventFilter>();
    qApp->installNativeEventFilter(nativeFilter_.get());
    // WTS 通知要注册到真实的窗口句柄上；主窗口开机时不显示，句柄也一直在
    const HWND sessionWindow = reinterpret_cast<HWND>(mainWindow_->winId());
    const bool sessionRegistered = WTSRegisterSessionNotification(sessionWindow, NOTIFY_FOR_THIS_SESSION) != FALSE;
    connect(qApp, &QCoreApplication::aboutToQuit, this, [sessionWindow, sessionRegistered]() {
        OutputRunner::stop(); // 退出前停掉计时器、恢复输出状态
        Settings::flushPendingSave();
        if (sessionRegistered) WTSUnRegisterSessionNotification(sessionWindow);
    });

    // 短语快捷键在 MainWindow 里已经注册过，呼出快捷键排在它们之后注册
    auto *showHotkey = new GlobalHotkey(Settings::hotkey(), false, &hotkeys_);
    const bool showRegistered=showHotkey->setRegistered(true);
    connect(showHotkey, &GlobalHotkey::activated, mainWindow_.get(), &MainWindow::quickSearchFromHotkey);
    hotkeys_.setShowHotkey(showHotkey);
    const QString captureSequence = Settings::captureHotkey();
    auto *captureHotkey = new GlobalHotkey(captureSequence, !captureSequence.isEmpty(), &hotkeys_); // 空的不注册
    connect(captureHotkey, &GlobalHotkey::activated, this, &LexKeyApp::captureSelection);
    hotkeys_.setCaptureHotkey(captureHotkey);
    const QString vaultSequence=QStringLiteral("Ctrl+Alt+K");
    const auto vaultSpec=HotkeySpec::parse(vaultSequence);
    bool conflict=false;
    for(const auto &use:hotkeys_.uses({})){
        const auto existing=HotkeySpec::parse(use.hotkey);
        if(HotkeySpec::sameTrigger(existing,vaultSpec)||HotkeySpec::prefixConflict(existing,vaultSpec)){conflict=true;break;}
    }
    if(!conflict){
        auto *vaultHotkey=new GlobalHotkey(vaultSequence,false,&hotkeys_);
        if(vaultHotkey->setRegistered(true)){
            hotkeys_.setVaultHotkey(vaultHotkey);
            connect(vaultHotkey,&GlobalHotkey::activated,mainWindow_.get(),&MainWindow::summonVault);
        }else delete vaultHotkey;
    }

    connect(mainWindow_.get(), &MainWindow::settingsRequested, this, &LexKeyApp::openSettings);
    connect(mainWindow_.get(), &MainWindow::exitRequested, this, &LexKeyApp::requestExit);
    QApplication::setEffectEnabled(Qt::UI_AnimateTooltip, false);

    StartupTiming::mark("hotkeys_and_session");
    createTrayIcon();
    mainWindow_->applyFloatingBall();
    StartupTiming::mark("tray_created");
    exitEvent_=SingleInstance::createExitRequestEvent();
    if(exitEvent_){
        exitNotifier_=new QWinEventNotifier(exitEvent_,this);
        connect(exitNotifier_,&QWinEventNotifier::activated,this,[this]{
            ResetEvent(exitEvent_);
            // Upgrade requests never discard drafts, close a modal dialog, or interrupt a vault session.
            if(!mainWindow_||mainWindow_->hasBlockingWindow()||mainWindow_->isManagingPhrases()||
               (settingsWindow_&&settingsWindow_->isVisible())||VaultDialog::active())return;
            requestExit();
        });
    }
    if(!showRegistered&&!Settings::hotkey().isEmpty()){
        QTimer::singleShot(400,this,[this]{
            if(trayIcon_)trayIcon_->showMessage(QStringLiteral("语钥快搜快捷键不可用"),
                QStringLiteral("%1 未能注册。可点击托盘打开语钥，在设置中更换快捷键。").arg(Settings::hotkey()),
                QSystemTrayIcon::Warning,6000);
        });
    }

    if (!autostarted) mainWindow_->summon();
    // 开机自启的那份多等一会儿：开机时系统还在忙，网络也未必通了
    if (Settings::checkUpdatesOnStartup()) QTimer::singleShot(autostarted ? 10000 : 3000, qApp, []() {
        UpdateChecker::check(false);
    });
}

LexKeyApp::~LexKeyApp() {
    if(exitNotifier_){exitNotifier_->setEnabled(false);delete exitNotifier_;exitNotifier_=nullptr;}
    if(exitEvent_){CloseHandle(exitEvent_);exitEvent_=nullptr;}
    qApp->removeNativeEventFilter(nativeFilter_.get());
}

void LexKeyApp::reinstallHooks() {
    // 顺序同 CLAUDE.md：先快捷键钩子、再浏览钩子，浏览钩子先执行
    HotkeyHook::reinstall();
    BrowseHook::reinstallIfActive();
}

void LexKeyApp::openSettings(){
    if(VaultDialog::active()||BatchEdit::isActive())return;
    if(mainWindow_->isManagingPhrases()){mainWindow_->summonByUser();return;}
    if(!settingsWindow_){
        settingsWindow_=std::make_unique<SettingsWindow>(this,mainWindow_.get(),hotkeys_);
        mainWindow_->registerSettingsWindow(settingsWindow_.get());
    }
    settingsWindow_->open();
}
void LexKeyApp::createTrayIcon() {
    trayIcon_ = new QSystemTrayIcon(this);
    trayIcon_->setIcon(QIcon(Paths::icon("lexkey.ico")));
    connect(trayIcon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (BatchEdit::isActive()) {
            mainWindow_->summonByUser();
            return;
        }
        if (reason == QSystemTrayIcon::Trigger) {
            mainWindow_->summonByUser();
        } else if (reason == QSystemTrayIcon::Context) {
            switch (TrayMenu::exec()) {
            case TrayMenu::Choice::Settings:
                openSettings();
                break;
            case TrayMenu::Choice::Quit:
                requestExit();
                break;
            case TrayMenu::Choice::None:
                break;
            }
        }
    });
    trayIcon_->show();
    trayIcon_->setToolTip(hotkeys_.vaultHotkey() ? QStringLiteral("语钥 · 密码箱 Ctrl+Alt+K") : QStringLiteral("语钥 LexKey"));
}

void LexKeyApp::requestExit(){
    if(BatchEdit::isActive()){
        QMessageBox::information(mainWindow_.get(),QStringLiteral("语钥"),QStringLiteral("请先结束批量编辑，再退出语钥。"));
        return;
    }
    if(settingsWindow_&&settingsWindow_->isVisible()&&!settingsWindow_->close())return;
    if(!mainWindow_ || !mainWindow_->prepareToExit()) return;
    hookWatchdog_.stop();
    OutputRunner::stop();
    BrowseHook::stop();
    setHotkeysRegistered(false);
    if(trayIcon_)trayIcon_->hide();
    Settings::flushPendingSave();
    qApp->quit();
}

void LexKeyApp::captureSelection() {
    if (VaultDialog::active()) return;
    // 批量编辑期间短语都锁着；导入备份后不许再落盘
    if (BatchEdit::isActive() || Settings::writesFrozen()) return;
    SelectionCapture::start([this](const QString &text) {
        if (VaultDialog::active() || BatchEdit::isActive() || Settings::writesFrozen()) return; // 等剪贴板的这一秒里状态可能变了
        if (text.trimmed().isEmpty()) {
            trayIcon_->showMessage("语钥 LexKey", "没有复制到文字，请先选中要保存的文字。", QSystemTrayIcon::Warning, 3000);
            return;
        }
        const QString group = mainWindow_->addPhraseToCurrentGroup(text);
        // 成功了不发托盘通知：Windows 通知会排队，连存十条就要一条条弹上半分钟，还都堆进通知中心
        showCursorHint(QString("已存入分组“%1”").arg(group));
    });
}

void LexKeyApp::setHotkeysRegistered(bool registered) {
    // 先让出快捷键：新实例起来得比这份退得快的话，会撞上还没释放的快捷键
    if (!registered) hotkeys_.setPhraseHotkeysRegistered(false);
    if (GlobalHotkey *showHotkey = hotkeys_.showHotkey()) showHotkey->setRegistered(registered);
    if(auto *vaultHotkey=hotkeys_.vaultHotkey())vaultHotkey->setRegistered(registered);
    GlobalHotkey *captureHotkey = hotkeys_.captureHotkey();
    if (captureHotkey && !captureHotkey->hotkey().isEmpty()) captureHotkey->setRegistered(registered);
    if (registered) hotkeys_.setPhraseHotkeysRegistered(true);
}

void LexKeyApp::releaseSingleInstance() {
    // 不让出互斥体，新实例会被单实例检测拦下，结果谁也没起来。先停监听，它盯着的句柄马上要关掉
    instanceNotifier_->setEnabled(false);
    SingleInstance::release();
}

bool LexKeyApp::restartElevated() {
    setHotkeysRegistered(false);
    releaseSingleInstance();
    // 刚为管理员开机自启弹过 UAC 建好了计划任务的话，直接用它重启，不再弹第二次
    if ((Settings::autoStart() && AutoStart::runAdminTaskNow()) || Elevation::relaunchElevated()) {
        qApp->quit();
        return true;
    }
    // 用户拒绝了 UAC：把让出去的东西抢回来，以普通权限接着跑
    reinstallHooks();
    SingleInstance::notifyIfRunning();
    instanceNotifier_->setHandle(SingleInstance::showWindowEvent()); // 重新抢到的是新句柄
    instanceNotifier_->setEnabled(true);
    setHotkeysRegistered(true);
    return false;
}

void LexKeyApp::restartAfterImport(QWidget *errorDialogParent) {
    // 不提供“稍后重启”：旧进程带着导入前的状态多跑一刻都可能把导入结果覆盖掉
    OutputRunner::stop();
    BrowseHook::stop();
    setHotkeysRegistered(false);
    releaseSingleInstance();
    QString error;
    if (!Elevation::launchViaExplorer(error)) {
        QMessageBox::critical(errorDialogParent, "重启失败", QString("备份已经导入，但无法通过 Windows Explorer 重新启动 语钥：%1\n\n请手动启动 语钥。").arg(error));
    }
    qApp->quit();
}

bool AppNativeEventFilter::nativeEventFilter(const QByteArray &, void *message, qintptr *result) {
    const MSG *msg = static_cast<MSG *>(message);
    if (msg->message == WM_WTSSESSION_CHANGE) {
        if (msg->wParam == WTS_SESSION_LOCK || msg->wParam == WTS_SESSION_LOGOFF || msg->wParam == WTS_CONSOLE_DISCONNECT || msg->wParam == WTS_REMOTE_DISCONNECT) { if(auto *window=MainWindow::instance())window->cancelPendingQuickOutput(); OutputRunner::stop(); VaultDialog::lock(); }
        // 锁屏期间的按键在安全桌面上，钩子收不到（Win+L 的 Win 松开就丢了），锁屏和解锁时都把快捷键状态机清掉
        HotkeyHook::resetState();
    } else if (msg->message == WM_POWERBROADCAST && msg->wParam == PBT_APMSUSPEND) {
        if(auto *window=MainWindow::instance())window->cancelPendingQuickOutput();
        VaultDialog::lock(); // 睡眠和休眠都会先收到它
        OutputRunner::stop();
        HotkeyHook::resetState();
    } else if (msg->message == WM_ENDSESSION && msg->wParam) {
        // 关机、注销时处理完这条消息进程就会被结束，事件循环里排着的延迟保存等不到了
        Settings::flushPendingSave();
    }

    MainWindow *window = MainWindow::instance();
    if (!window) return false;

    // 可见状态真正变化之前切换 DWM 过渡动画：要显示了就禁用，要隐藏了就恢复。lParam 非 0 是父窗口最小化之类连带的，不管
    if (msg->message == WM_SHOWWINDOW && msg->lParam == 0) {
        const HWND mainHwnd = reinterpret_cast<HWND>(window->winId());
        const HWND panelHwnd = reinterpret_cast<HWND>(window->groupPanel()->existingWinId());
        if (msg->hwnd == mainHwnd || (panelHwnd && msg->hwnd == panelHwnd)) WindowStyle::setTransitionsDisabled(reinterpret_cast<WId>(msg->hwnd), msg->wParam != 0);
    }

    // 主窗口是固定尺寸，但还带着 WS_THICKFRAME，系统照样在边框上显示拉伸光标。Qt 自己会把边框改成 HTBORDER，
    // 可它只管激活的窗口，而主窗口从不激活，只好自己来：顶边并进标题栏（照样能拖着移动），其余边框不给拉伸光标
    if (msg->message == WM_NCHITTEST && msg->hwnd == reinterpret_cast<HWND>(window->winId())) {
        const LRESULT hit = DefWindowProcW(msg->hwnd, msg->message, msg->wParam, msg->lParam);
        switch (hit) {
        case HTTOP:
        case HTTOPLEFT:
        case HTTOPRIGHT:
            *result = HTCAPTION;
            return true;
        case HTLEFT:
        case HTRIGHT:
        case HTBOTTOM:
        case HTBOTTOMLEFT:
        case HTBOTTOMRIGHT:
            *result = HTBORDER;
            return true;
        }
        return false;
    }

    if (msg->message == WM_MOUSEACTIVATE && !window->isSearchMode() && !VaultDialog::active()) {
        const HWND mainHwnd = reinterpret_cast<HWND>(window->winId());
        // 对搜索框调 winId() 会让它（连同兄弟控件）变成原生子窗口，之后点它们都会收到各自的 WM_MOUSEACTIVATE
        const HWND searchHwnd = reinterpret_cast<HWND>(window->searchBox()->winId());
        if (msg->hwnd == searchHwnd || IsChild(searchHwnd, msg->hwnd)) {
            window->enterSearchMode();
            *result = MA_ACTIVATE;
            return true;
        }
        if (msg->hwnd == mainHwnd || IsChild(mainHwnd, msg->hwnd)) {
            *result = MA_NOACTIVATE;
            return true;
        }
    }
    return false;
}
