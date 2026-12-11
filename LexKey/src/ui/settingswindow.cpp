#include "ui/settingswindow.h"
#include "ui/vaultdialog.h"
#include <QSignalBlocker>

#include "app/lexkeyapp.h"
#include "app/updatechecker.h"
#include "core/backup.h"
#include "core/files.h"
#include "core/groupmodel.h"
#include "core/phrase.h"
#include "core/settings.h"
#include "platform/nativeui.h"
#include "core/version.h"
#include "hotkey/globalhotkey.h"
#include "hotkey/hotkeyinput.h"
#include "platform/startup.h"
#include "ui/batchedit.h"
#include "ui/grouppanel.h"
#include "ui/mainwindow.h"
#include "ui/phraselist.h"
#include "ui/stylesheets.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScreen>
#include <QScopedValueRollback>
#include <QSpinBox>


#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <windows.h>

namespace {

// 滚轮落在数字框或没展开的下拉框上时不改值，改为滚动所在的页面
class WheelToScrollFilter : public QObject {
  public:
    using QObject::QObject;

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() != QEvent::Wheel) return QObject::eventFilter(watched, event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget) return QObject::eventFilter(watched, event);
        if (auto *combo = qobject_cast<QComboBox *>(widget)) {
            if (combo->view() && combo->view()->isVisible()) return QObject::eventFilter(watched, event);
        }
        QWidget *ancestor = widget->parentWidget();
        while (ancestor && !qobject_cast<QScrollArea *>(ancestor))
            ancestor = ancestor->parentWidget();
        if (auto *area = qobject_cast<QScrollArea *>(ancestor)) QApplication::sendEvent(area->viewport(), event);
        return true; // 找没找到滚动页都吃掉，绝不能让滚轮改值
    }
};

// 一页 = 独立的滚动区域（各页记住自己的滚动位置）+ 竖排分组框的内容控件
QScrollArea *makePage(QTabWidget *tabs, const QString &iconFile, const QString &title, QVBoxLayout *&layout) {
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    area->viewport()->setObjectName("settingsViewport");
    auto *content = new QWidget;
    content->setObjectName("settingsPage");
    layout = new QVBoxLayout(content);
    layout->setContentsMargins(22, 20, 22, 24);
    layout->setSpacing(20);
    area->setWidget(content);
    Q_UNUSED(iconFile);tabs->addTab(area,title);
    return area;
}

// 分组框用网格排：第 0 列说明文字，第 1 列控件，第 2 列吃掉多余宽度让控件靠左
QGridLayout *makeGroupBox(const QString &title, QVBoxLayout *pageLayout) {
    auto *box = new QGroupBox(title); box->setFlat(false);
    auto *grid = new QGridLayout(box);
    grid->setContentsMargins(18, 20, 18, 16);
    grid->setHorizontalSpacing(20);
    grid->setVerticalSpacing(12);
    grid->setColumnStretch(0, 1);
    pageLayout->addWidget(box);
    return grid;
}

QLabel *addRow(QGridLayout *grid, const QString &text, QWidget *widget) {
    const int row = grid->rowCount();
    auto *label = new QLabel(text);label->setWordWrap(true);label->setBuddy(widget);
    grid->addWidget(label, row, 0);
    grid->addWidget(widget, row, 1,1,2,Qt::AlignRight|Qt::AlignVCenter);
    return label;
}

void addCheckBox(QGridLayout *grid, QCheckBox *checkBox) {
    grid->addWidget(checkBox, grid->rowCount(), 0, 1, 3);
}

// 缩进的子选项：父选项不勾时子选项取消勾选并整行隐藏。返回整行，填值时父选项信号被屏蔽，要靠它手动摆正显隐
QWidget *addSubCheckBox(QGridLayout *grid, QCheckBox *parentCheck, QCheckBox *childCheck) {
    auto *row = new QWidget; // 用容器整体右推，不直接给复选框设 margin，免得碰到它的原生外观
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(24, 0, 0, 0);
    rowLayout->addWidget(childCheck);
    grid->addWidget(row, grid->rowCount(), 0, 1, 3);
    QObject::connect(parentCheck, &QCheckBox::toggled, row, [row, childCheck](bool on) {
        if (!on) childCheck->setChecked(false); // 别藏着一个仍然生效的开关
        row->setVisible(on);
    });
    row->setVisible(parentCheck->isChecked());
    return row;
}

QLabel *addHint(QGridLayout *grid, const QString &text) {
    auto *label = new QLabel(text);
    label->setObjectName("settingsHint");
    label->setWordWrap(true);
    grid->addWidget(label, grid->rowCount(), 0, 1, 3);
    return label;
}

QSpinBox *makeSpinBox(int minimum, int maximum, int width, QObject *wheelFilter) {
    auto *box = new QSpinBox;
    box->setRange(minimum, maximum);
    const int digits = qMax(QString::number(minimum).size(), QString::number(maximum).size());
    const int digitWidth = box->fontMetrics().horizontalAdvance(QLatin1Char('8'));
    box->setMinimumWidth(qMax(width, 100 + digits * digitWidth));
    box->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    box->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    box->setToolTip(QStringLiteral("− 减小，＋ 增大；也可直接输入数值。"));
    box->installEventFilter(wheelFilter);
    return box;
}

QPushButton *makeButton(const QString &text, QWidget *parent = nullptr) {
    auto *button = new QPushButton(text, parent);
    button->setMinimumWidth(92); button->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);
    return button;
}

} // namespace

SettingsWindow::SettingsWindow(LexKeyApp *app, MainWindow *mainWindow, HotkeyRegistry &hotkeys)
    : QWidget(nullptr), app_(app), mainWindow_(mainWindow), hotkeys_(hotkeys) {
    setObjectName("settingsWindow"); // 专用 QSS 靠这个 ID
    setStyleSheet(StyleSheets::kSettings);
    setWindowTitle("设置");
    setWindowIcon(QIcon(Paths::icon("lexkey.ico")));

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(18, 16, 18, 18); // 照 TrafficMonitor 量的
    outer->setSpacing(7);
    auto *tabs = new QTabWidget(this);tabs->setObjectName("settingsTabs");
    tabs->setIconSize(QSize(16, 16));
    outer->addWidget(tabs, 1);

    wheelFilter_ = new WheelToScrollFilter(this);
    buildGeneralPage(tabs);
    buildMainWindowPage(tabs);
    buildInputPage(tabs);
    buildAdvancedPage(tabs);
    buildAboutPage(tabs);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(12);
    buttons->addStretch();
    QPushButton *okButton = makeButton("确定", this);
    QPushButton *cancelButton = makeButton("取消", this);
    applyButton_ = makeButton("应用", this);
    applyButton_->setObjectName("settingsApplyButton");
    buttons->addWidget(okButton);
    buttons->addWidget(cancelButton);
    buttons->addWidget(applyButton_);
    saveStatus_ = new QLabel(this);
    saveStatus_->setObjectName("settingsSaveStatus");
    saveStatus_->setWordWrap(true);
    saveStatus_->hide();
    outer->addWidget(saveStatus_);
    outer->addLayout(buttons);

    loadValues();
    connectChangeTracking();
    connect(applyButton_, &QPushButton::clicked, this, [this]() {
        apply();
    });
    connect(okButton, &QPushButton::clicked, this, [this]() {
        if (apply()) close();
    });
    cancelButton->setObjectName("settingsCancelButton");
    connect(cancelButton, &QPushButton::clicked, this, [this]{loadValues();close();});
}

void SettingsWindow::buildMainWindowPage(QTabWidget *tabs) {
    QVBoxLayout *page = nullptr;
    makePage(tabs, QString(), QStringLiteral("外观"), page);
    auto spin = [this](int minimum, int maximum, int width) {
        return makeSpinBox(minimum, maximum, width, wheelFilter_);
    };

    QGridLayout *font = makeGroupBox("界面字体", page);
    uiFontFamilyCombo_ = new QFontComboBox;
    uiFontFamilyCombo_->setObjectName("uiFontFamily");
    uiFontFamilyCombo_->setMinimumWidth(190);
    addRow(font, "字体", uiFontFamilyCombo_);
    uiFontSizeSpin_ = spin(9, 18, 59);
    uiFontSizeSpin_->setObjectName("uiFontSize");
    addRow(font, "字号（pt）", uiFontSizeSpin_);
    fontPreview_=new QLabel(QStringLiteral("语钥 · 快捷短语　Aa 123"));
    fontPreview_->setObjectName("settingsFontPreview");
    fontPreview_->setWordWrap(true);
    font->addWidget(fontPreview_,font->rowCount(),0,1,3);
    auto *resetFont=makeButton(QStringLiteral("恢复默认字体"));resetFont->setObjectName("settingsResetFont");
    font->addWidget(resetFont,font->rowCount(),0,1,3,Qt::AlignRight);
    connect(resetFont,&QPushButton::clicked,this,[this]{
        QFont font=QFontDatabase::families().contains(QStringLiteral("Microsoft YaHei UI"),Qt::CaseInsensitive)
            ?QFont(QStringLiteral("Microsoft YaHei UI")):QFontDatabase::systemFont(QFontDatabase::GeneralFont);
        uiFontFamilyCombo_->setCurrentFont(font);uiFontSizeSpin_->setValue(11);
    });

    QGridLayout *window = makeGroupBox("快捷面板",page);
    widthSpin_ = spin(420, 2000, 70);
    addRow(window, "宽度（px）", widthSpin_);
    heightSpin_ = spin(340, 2000, 70);
    addRow(window, "高度（px）", heightSpin_);
    QGridLayout *items = makeGroupBox("短语项", page);
    itemHeightSpin_ = spin(10, 100, 59);
    addRow(items, "默认行高（像素）", itemHeightSpin_);
    addHint(items, "只影响新建分组时的行高。要改某个分组的行高，请在主窗口右键修改该分组。");
    page->addStretch();
}

void SettingsWindow::buildInputPage(QTabWidget *tabs) {
    QVBoxLayout *page = nullptr;
    makePage(tabs, QString(), QStringLiteral("输入"), page);
    QGridLayout *hotkey = makeGroupBox("快捷键", page);
    hotkeyEdit_ = new HotkeyEdit(hotkeys_, hotkeys_.showHotkey());
    hotkeyEdit_->setMinimumWidth(170); hotkeyEdit_->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);
    addRow(hotkey, "快速搜索短语", hotkeyEdit_);
    addHint(hotkey, "快捷键会直接搜索全部分组。输入关键词后按 Enter 输入选中短语，按 Esc 返回原程序。默认 Ctrl+Alt+Space，可在此录制修改。");
    // 编辑期间临时注销所有快捷键；焦点离开时不合规就恢复原值。合规的新快捷键要等“应用”才注册。
    // 只校验这次真录过的：没改过的、勾选框切模式换上去的写法都不校验（增强快捷键关着时只有增强模式才认的照样留着，应用时提示已失效）。
    // 只有用户主动录入时才要求呼出快捷键关着增强快捷键也能用（mustWorkNow）
    hotkeyEdit_->setFocusOutHandler([this]() {
        const QString value = hotkeyEdit_->hotkey();
        if (!hotkeyEdit_->recordedSinceFocus() || value == Settings::hotkey()) return;
        if (value.isEmpty() || !validateHotkey(value, enhancedHotkeyCheck_->isChecked(), true, hotkeys_, hotkeyEdit_, nullptr, otherHotkeyUses(true, captureHotkeyEdit_->hotkey(), currentPhraseHotkeys())))
            hotkeyEdit_->setHotkey(Settings::hotkey());
    });

    captureHotkeyEdit_ = new HotkeyEdit(hotkeys_, hotkeys_.captureHotkey());
    captureHotkeyEdit_->setMinimumWidth(170); captureHotkeyEdit_->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);
    captureHotkeyEdit_->setClearButtonEnabled(true); // 清空就是不启用
    addRow(hotkey, "选中文字存入短语库", captureHotkeyEdit_);
    captureHotkeyEdit_->setFocusOutHandler([this]() {
        const QString value = captureHotkeyEdit_->hotkey();
        if (value != Settings::captureHotkey() && !validateCaptureHotkey(value, hotkeyEdit_->hotkey(), currentPhraseHotkeys())) captureHotkeyEdit_->setHotkey(Settings::captureHotkey());
    });

    // 勾选状态立即决定两个输入框怎么录、按哪种模式校验；切换全局模式要等“应用”
    enhancedHotkeyCheck_ = new QCheckBox("增强快捷键");
    addCheckBox(hotkey, enhancedHotkeyCheck_);
    addHint(hotkey, "快捷键改为松开时触发；支持修饰键作为快捷键（如点按 Ctrl）；支持两段组合作为快捷键（如 Ctrl+K, Ctrl+D）");
    enhancedOnlyHint_ = addHint(hotkey, QString());
    // 勾选一变，两个输入框的值立刻换成目标模式的写法（和应用时同一套转换，来回勾是幂等的），
    // 已失效后缀和灰字都按换完的全集算，看到的就是应用后的样子。短语这里只算不改，应用时才落盘
    connect(enhancedHotkeyCheck_, &QCheckBox::toggled, this, [this](bool on) {
        hotkeyEdit_->setEnhancedMode(on);
        captureHotkeyEdit_->setEnhancedMode(on);
        const QStringList converted = convertHotkeysForMode(QStringList{hotkeyEdit_->hotkey(), captureHotkeyEdit_->hotkey()} + currentPhraseHotkeys(), on);
        hotkeyEdit_->setHotkey(converted[0]);
        captureHotkeyEdit_->setHotkey(converted[1]);
        updateEnhancedOnlyHint();
    });

    QGridLayout *advanced = makeGroupBox("高级输入", page);
    outputDelaySpin_ = makeSpinBox(0, 2000, 70, wheelFilter_);
    outputDelaySpin_->setObjectName("outputDelaySpin");
    outputDelaySpin_->setAccessibleName(QStringLiteral("输入动作间的等待时间（毫秒）"));
    outputDelaySpin_->setSuffix(QStringLiteral(" 毫秒"));
    outputDelaySpin_->setMinimumWidth(174);
    addRow(advanced, "输入动作间的等待时间", outputDelaySpin_);
    addHint(advanced, "语钥完成一个键盘动作后，等这么久再执行下一个。目标程序漏收按键时可适当调大。");
    stopOnSwitchCheck_ = new QCheckBox("切换程序时停止输入");
    addCheckBox(advanced, stopOnSwitchCheck_);
    directTextInputCheck_ = new QCheckBox(QStringLiteral("单行文本直接输入（不经剪贴板）"));
    addCheckBox(advanced, directTextInputCheck_);
    addHint(advanced, QStringLiteral("多行文本及制表符在此模式下不输入；图片和文件仍使用剪贴板。"));

    page->addStretch();
}

void SettingsWindow::buildGeneralPage(QTabWidget *tabs) {
    QVBoxLayout *page = nullptr;
    makePage(tabs, QString(), QStringLiteral("常规"), page);
    QGridLayout *window = makeGroupBox("窗口行为",page);
    alwaysOnTopCheck_ = new QCheckBox("快捷面板置顶");
    addCheckBox(window, alwaysOnTopCheck_);
    askBeforeCloseCheck_=new QCheckBox(QStringLiteral("关闭窗口时询问退出方式"));
    askBeforeCloseCheck_->setObjectName("askBeforeCloseCheck");
    addCheckBox(window,askBeforeCloseCheck_);
    closeToTrayCheck_=new QCheckBox(QStringLiteral("不询问时，收起到托盘（否则彻底退出）"));
    connect(askBeforeCloseCheck_,&QCheckBox::toggled,this,[this](bool ask){closeToTrayCheck_->setEnabled(!ask);});
    closeToTrayCheck_->setObjectName("closeToTrayCheck");
    addCheckBox(window,closeToTrayCheck_);
    addHint(window,QStringLiteral("勾选上方选项，即可恢复退出提示。"));
    searchOnSummonCheck_ = new QCheckBox("呼出后自动搜索");
    addCheckBox(window, searchOnSummonCheck_);
    floatingBallCheck_=new QCheckBox(QStringLiteral("启用语钥悬浮球"));
    floatingBallCheck_->setObjectName("floatingBallCheck");
    addCheckBox(window,floatingBallCheck_);
    addHint(window,QStringLiteral("点击呼出语钥，拖动改变位置；靠近左右屏幕边缘松手收纳，悬停展开。位置自动记忆，不影响快捷键。"));

    // 两个开关互相独立：只开管理员的话开机不自启、手动启动时自己提权；都开的话开机由计划任务直接以管理员权限启动
    QGridLayout *vault = makeGroupBox(QStringLiteral("密码箱"), page);
    const std::array<QString,4> vaultLabels{QStringLiteral("切离密码箱时锁定"),
        QStringLiteral("关闭或收起语钥窗口时锁定"),QStringLiteral("密码箱空闲 5 分钟时锁定"),
        QStringLiteral("打开密码箱时自动解锁")};
    const std::array<const char*,4> ids{"vaultSettingsSwitch","vaultSettingsClose","vaultSettingsIdle","vaultSettingsAutoLogin"};
    for(size_t i=0;i<vaultChecks_.size();++i){
        vaultChecks_[i]=new QCheckBox(vaultLabels[i]);
        vaultChecks_[i]->setObjectName(ids[i]);
        addCheckBox(vault,vaultChecks_[i]);
    }
    addHint(vault, QStringLiteral("Windows 锁屏、注销或休眠时始终锁定。自动解锁需要先在密码箱中记住本机登录。"));
    vaultForget_=new QCheckBox(QStringLiteral("应用时清除本机记住的登录（不会删除密码箱内容）"));
    vaultForget_->setObjectName("vaultSettingsForget");
    addCheckBox(vault,vaultForget_);
    QGridLayout *startup = makeGroupBox("启动", page);
    autoStartCheck_ = new QCheckBox("开机自启动");
    addCheckBox(startup, autoStartCheck_);
    runAsAdminCheck_ = new QCheckBox("以管理员权限启动");
    addCheckBox(startup, runAsAdminCheck_);
    addHint(startup, "需要向管理员权限程序输入时启用。");

    QGridLayout *backup = makeGroupBox("备份与恢复", page);
    auto *backupRow = new QWidget;
    auto *backupLayout = new QHBoxLayout(backupRow);
    backupLayout->setSpacing(8);
    backupLayout->setContentsMargins(0, 0, 0, 0);
    QPushButton *exportButton = makeButton("导出备份");
    QPushButton *importButton = makeButton("导入备份");
    backupLayout->addWidget(exportButton);
    backupLayout->addWidget(importButton);
    backupLayout->addStretch();
    backup->addWidget(backupRow, backup->rowCount(), 0, 1, 3);
    addHint(backup, "普通备份包含明文短语、分组和设置，不含密码箱；请妥善保管。导入会完全覆盖这些内容，并立即重启语钥。");
    connect(exportButton, &QPushButton::clicked, this, &SettingsWindow::exportBackup);
    connect(importButton, &QPushButton::clicked, this, &SettingsWindow::importBackup);
    page->addStretch();
}

void SettingsWindow::buildAdvancedPage(QTabWidget *tabs) {
    QVBoxLayout *page = nullptr;
    makePage(tabs, QString(), QStringLiteral("高级"), page);
    auto spin = [this](int minimum, int maximum, int width) {
        return makeSpinBox(minimum, maximum, width, wheelFilter_);
    };

    QGridLayout *items = makeGroupBox("列表细节",page);
    paddingHorizontalSpin_ = spin(0, 100, 59);
    addRow(items, "左右内边距（px）", paddingHorizontalSpin_);
    paddingVerticalSpin_ = spin(0, 100, 59);
    addRow(items, "上下内边距（px）", paddingVerticalSpin_);
    badgeTopLeftCheck_ = new QCheckBox("角标显示在左侧");
    addCheckBox(items, badgeTopLeftCheck_);


    QGridLayout *groups = makeGroupBox("分组", page);
    groupPanelAlwaysVisibleCheck_ = new QCheckBox("始终显示分组侧栏");
    addCheckBox(groups, groupPanelAlwaysVisibleCheck_);
    groupPanelHoverSwitchCheck_ = new QCheckBox("鼠标悬停即选中分组");
    addCheckBox(groups, groupPanelHoverSwitchCheck_);
    groupPanelDelaySpin_ = spin(0, 5000, 70);
    groupPanelDelayLabel_ = addRow(groups, "分组面板收起延时（ms）", groupPanelDelaySpin_);
    // 面板常显时根本不收起，延时这一行就藏起来
    connect(groupPanelAlwaysVisibleCheck_, &QCheckBox::toggled, groupPanelDelaySpin_, [this]() {
        updateGroupPanelDelayVisibility();
    });
    updateGroupPanelDelayVisibility();
    selectFirstCheck_ = new QCheckBox("切换分组后始终选中第一条短语");
    addCheckBox(groups, selectFirstCheck_);

    toolTipDelaySpin_ = spin(0, 5000, 70);
    addRow(groups, "悬停提示延时（ms）", toolTipDelaySpin_);


    QGridLayout *scroll = makeGroupBox("滚动", page);
    scrollStepSpin_ = spin(1, 100, 59);
    addRow(scroll, "滚动条滚动速度", scrollStepSpin_);
    safeAreaSpin_ = spin(0, 1000, 59);
    addRow(scroll, "短语滚动缓冲区（px）", safeAreaSpin_);
    groupPanelSafeAreaSpin_ = spin(0, 1000, 59);
    addRow(scroll, "分组滚动缓冲区（px）", groupPanelSafeAreaSpin_);
    QGridLayout *keyboard = makeGroupBox("键盘操作", page);
    badgePassthroughCheck_ = new QCheckBox("钉住时保留角标键原功能");
    addCheckBox(keyboard, badgePassthroughCheck_);
    badgeCtrlCheck_ = new QCheckBox("Ctrl + 角标输入短语");
    badgeCtrlRow_ = addSubCheckBox(keyboard, badgePassthroughCheck_, badgeCtrlCheck_);
    enterPassthroughCheck_ = new QCheckBox("钉住时保留回车键原功能");
    addCheckBox(keyboard, enterPassthroughCheck_);
    enterCtrlCheck_ = new QCheckBox("Ctrl + 回车输入短语");
    enterCtrlRow_ = addSubCheckBox(keyboard, enterPassthroughCheck_, enterCtrlCheck_);
    arrowPassthroughCheck_ = new QCheckBox("钉住时保留方向键原功能");
    addCheckBox(keyboard, arrowPassthroughCheck_);
    arrowCtrlCheck_ = new QCheckBox("Ctrl + 方向键浏览");
    arrowCtrlRow_ = addSubCheckBox(keyboard, arrowPassthroughCheck_, arrowCtrlCheck_);
    page->addStretch();
}

void SettingsWindow::buildAboutPage(QTabWidget *tabs) {
    QVBoxLayout *page = nullptr;
    makePage(tabs, "info.ico", "关于", page);

    QGridLayout *about = makeGroupBox("语钥 LexKey", page);
    addRow(about, QStringLiteral("产品版本"), new QLabel(kIntegratedRelease));
    addRow(about, QStringLiteral("短语引擎兼容版本"), new QLabel(kAppVersion));
    auto *link = new QLabel(QStringLiteral("<a href=\"https://github.com/DarkKandaoMaster/QuickSay\">原始开源项目（MIT 许可）</a>"));
    link->setOpenExternalLinks(true);
    link->setCursor(Qt::PointingHandCursor);
    addRow(about, "开源来源", link);
    addHint(about, "语钥 LexKey 将快捷短语库与独立加密密码箱整合在同一桌面应用中。");

    QGridLayout *update = makeGroupBox("更新", page);
    checkUpdatesCheck_ = new QCheckBox("启动时检查更新");
    checkUpdatesCheck_->setChecked(false);
    checkUpdatesCheck_->setEnabled(false);
    checkUpdatesCheck_->hide();
    addHint(update,QStringLiteral("自动更新暂未开放。当前版本由语钥独立维护。"));
    page->addStretch();
}

void SettingsWindow::connectChangeTracking() {
    for(auto *box:vaultChecks_)connect(box,&QCheckBox::toggled,this,&SettingsWindow::updateApplyButton);
    connect(vaultForget_,&QCheckBox::toggled,this,[this](bool checked){
        vaultChecks_[3]->setEnabled(vaultBaseline_.hasRememberedLogin&&!checked);
        updateApplyButton();
    });
    for (HotkeyEdit *edit : {hotkeyEdit_, captureHotkeyEdit_}) {
        connect(edit, &HotkeyEdit::hotkeyChanged, this, [this]() {
            updateApplyButton();
            updateEnhancedOnlyHint();
        });
    }
    for (QCheckBox *check : {askBeforeCloseCheck_, closeToTrayCheck_, alwaysOnTopCheck_, searchOnSummonCheck_, floatingBallCheck_, stopOnSwitchCheck_, directTextInputCheck_, groupPanelAlwaysVisibleCheck_, groupPanelHoverSwitchCheck_, selectFirstCheck_, badgeTopLeftCheck_, badgePassthroughCheck_, enterPassthroughCheck_, arrowPassthroughCheck_,
             badgeCtrlCheck_, enterCtrlCheck_, arrowCtrlCheck_, autoStartCheck_, runAsAdminCheck_, checkUpdatesCheck_, enhancedHotkeyCheck_}) {
        connect(check, &QCheckBox::toggled, this, &SettingsWindow::updateApplyButton);
    }
    for (QSpinBox *spin : {widthSpin_, heightSpin_, itemHeightSpin_, paddingHorizontalSpin_, paddingVerticalSpin_, scrollStepSpin_, safeAreaSpin_, groupPanelSafeAreaSpin_, groupPanelDelaySpin_, outputDelaySpin_, toolTipDelaySpin_, uiFontSizeSpin_}) {
        connect(spin, &QSpinBox::valueChanged, this, &SettingsWindow::updateApplyButton);
    }
    connect(uiFontFamilyCombo_, &QFontComboBox::currentFontChanged, this, [this](const QFont &) {
        updateApplyButton();
    });
}

void SettingsWindow::updateGroupPanelDelayVisibility() {
    const bool visible = !groupPanelAlwaysVisibleCheck_->isChecked();
    groupPanelDelayLabel_->setVisible(visible);
    groupPanelDelaySpin_->setVisible(visible);
}

void SettingsWindow::loadVaultValues(){
    vaultBaseline_=VaultDialog::securitySettings();
    for(size_t i=0;i<vaultChecks_.size();++i){
        const QSignalBlocker blocker(vaultChecks_[i]);
        vaultChecks_[i]->setChecked(vaultBaseline_.options[i]);
    }
    const QSignalBlocker blocker(vaultForget_);
    vaultForget_->setChecked(false);
    vaultForget_->setEnabled(vaultBaseline_.hasRememberedLogin);
    vaultChecks_[3]->setEnabled(vaultBaseline_.hasRememberedLogin);
}
VaultDialog::SecuritySettings SettingsWindow::vaultValues() const{
    auto values=vaultBaseline_;
    for(size_t i=0;i<vaultChecks_.size();++i)values.options[i]=vaultChecks_[i]->isChecked();
    return values;
}
bool SettingsWindow::vaultValuesChanged() const{
    return vaultForget_->isChecked()||vaultValues().options!=vaultBaseline_.options;
}

// 把设置填回所有控件，等于丢弃未应用的修改
void SettingsWindow::loadValues() {
    loadVaultValues();
    const QList<QWidget *> controls = {hotkeyEdit_, captureHotkeyEdit_, askBeforeCloseCheck_, closeToTrayCheck_, alwaysOnTopCheck_, searchOnSummonCheck_, floatingBallCheck_, stopOnSwitchCheck_, directTextInputCheck_, toolTipDelaySpin_, widthSpin_, heightSpin_, uiFontFamilyCombo_, uiFontSizeSpin_, itemHeightSpin_, paddingHorizontalSpin_, paddingVerticalSpin_, scrollStepSpin_, safeAreaSpin_,
        groupPanelDelaySpin_, groupPanelSafeAreaSpin_, groupPanelAlwaysVisibleCheck_, groupPanelHoverSwitchCheck_, selectFirstCheck_, badgeTopLeftCheck_, outputDelaySpin_, badgePassthroughCheck_, enterPassthroughCheck_, arrowPassthroughCheck_,
        badgeCtrlCheck_, enterCtrlCheck_, arrowCtrlCheck_, autoStartCheck_, runAsAdminCheck_, checkUpdatesCheck_, enhancedHotkeyCheck_};
    for (QWidget *control : controls)
        control->blockSignals(true);
    hotkeyEdit_->setHotkey(Settings::hotkey());
    captureHotkeyEdit_->setHotkey(Settings::captureHotkey());
    enhancedHotkeyCheck_->setChecked(Settings::enhancedHotkey());
    // 信号被屏蔽了，录入模式和灰字提示要手动摆正
    hotkeyEdit_->setEnhancedMode(Settings::enhancedHotkey());
    captureHotkeyEdit_->setEnhancedMode(Settings::enhancedHotkey());
    updateEnhancedOnlyHint();
    alwaysOnTopCheck_->setChecked(Settings::alwaysOnTop());
    closeToTrayCheck_->setChecked(Settings::closeToTray());
    askBeforeCloseCheck_->setChecked(Settings::askBeforeClose());
    closeToTrayCheck_->setEnabled(!askBeforeCloseCheck_->isChecked());
    toolTipDelaySpin_->setValue(Settings::toolTipDelayMs());
    searchOnSummonCheck_->setChecked(Settings::searchOnSummon());
    floatingBallCheck_->setChecked(Settings::floatingBall());
    stopOnSwitchCheck_->setChecked(Settings::stopOutputOnWindowSwitch());
    directTextInputCheck_->setChecked(Settings::directTextInput());
    widthSpin_->setValue(Settings::mainWidth());
    heightSpin_->setValue(Settings::mainHeight());
    uiFontFamilyCombo_->setCurrentFont(QFont(Settings::uiFontFamily()));
    uiFontSizeSpin_->setValue(Settings::uiFontSize());
    itemHeightSpin_->setValue(Settings::defaultItemHeight());
    paddingHorizontalSpin_->setValue(Settings::itemPaddingHorizontal());
    paddingVerticalSpin_->setValue(Settings::itemPaddingVertical());
    scrollStepSpin_->setValue(Settings::scrollStep());
    safeAreaSpin_->setValue(Settings::scrollSafePixels());
    groupPanelDelaySpin_->setValue(Settings::groupPanelDelayMs());
    groupPanelSafeAreaSpin_->setValue(Settings::groupPanelSafePixels());
    groupPanelAlwaysVisibleCheck_->setChecked(Settings::groupPanelAlwaysVisible());
    groupPanelHoverSwitchCheck_->setChecked(Settings::groupPanelHoverSwitch());
    selectFirstCheck_->setChecked(Settings::selectFirstOnGroupSwitch());
    updateGroupPanelDelayVisibility(); // 信号被屏蔽了，显隐要手动摆正
    badgeTopLeftCheck_->setChecked(Settings::badgeTopLeft());
    outputDelaySpin_->setValue(Settings::outputDelayMs());
    badgePassthroughCheck_->setChecked(Settings::badgeKeyPassthroughWhenPinned());
    enterPassthroughCheck_->setChecked(Settings::enterKeyPassthroughWhenPinned());
    arrowPassthroughCheck_->setChecked(Settings::arrowKeyPassthroughWhenPinned());
    badgeCtrlRow_->setVisible(badgePassthroughCheck_->isChecked());
    enterCtrlRow_->setVisible(enterPassthroughCheck_->isChecked());
    arrowCtrlRow_->setVisible(arrowPassthroughCheck_->isChecked());
    // 子选项必须在父选项之后填：父选项的 toggled 会清空子选项
    badgeCtrlCheck_->setChecked(Settings::badgeKeyCtrlWhenPinned());
    enterCtrlCheck_->setChecked(Settings::enterKeyCtrlWhenPinned());
    arrowCtrlCheck_->setChecked(Settings::arrowKeyCtrlWhenPinned());
    autoStartCheck_->setChecked(Settings::autoStart());
    runAsAdminCheck_->setChecked(Settings::runAsAdmin());
    checkUpdatesCheck_->setChecked(false);
    for (QWidget *control : controls)
        control->blockSignals(false);
    updateApplyButton();
}

bool SettingsWindow::hasUnappliedChanges() const {
    return vaultValuesChanged() || hotkeyEdit_->hotkey() != Settings::hotkey() ||
        captureHotkeyEdit_->hotkey() != Settings::captureHotkey() ||
        enhancedHotkeyCheck_->isChecked() != Settings::enhancedHotkey() ||
        askBeforeCloseCheck_->isChecked() != Settings::askBeforeClose() ||
        closeToTrayCheck_->isChecked() != Settings::closeToTray() ||
        alwaysOnTopCheck_->isChecked() != Settings::alwaysOnTop() ||
        toolTipDelaySpin_->value() != Settings::toolTipDelayMs() ||
        searchOnSummonCheck_->isChecked() != Settings::searchOnSummon() ||
        floatingBallCheck_->isChecked()!=Settings::floatingBall() ||
        stopOnSwitchCheck_->isChecked() != Settings::stopOutputOnWindowSwitch() ||
        directTextInputCheck_->isChecked() != Settings::directTextInput() ||
        widthSpin_->value() != Settings::mainWidth() ||
        heightSpin_->value() != Settings::mainHeight() ||
        uiFontFamilyCombo_->currentFont().family() != Settings::uiFontFamily() ||
        uiFontSizeSpin_->value() != Settings::uiFontSize() ||
        itemHeightSpin_->value() != Settings::defaultItemHeight() ||
        paddingHorizontalSpin_->value() != Settings::itemPaddingHorizontal() ||
        paddingVerticalSpin_->value() != Settings::itemPaddingVertical() ||
        scrollStepSpin_->value() != Settings::scrollStep() ||
        safeAreaSpin_->value() != Settings::scrollSafePixels() ||
        groupPanelDelaySpin_->value() != Settings::groupPanelDelayMs() ||
        groupPanelSafeAreaSpin_->value() != Settings::groupPanelSafePixels() ||
        groupPanelAlwaysVisibleCheck_->isChecked() != Settings::groupPanelAlwaysVisible() ||
        groupPanelHoverSwitchCheck_->isChecked() != Settings::groupPanelHoverSwitch() ||
        selectFirstCheck_->isChecked() != Settings::selectFirstOnGroupSwitch() ||
        badgeTopLeftCheck_->isChecked() != Settings::badgeTopLeft() ||
        outputDelaySpin_->value() != Settings::outputDelayMs() ||
        badgePassthroughCheck_->isChecked() != Settings::badgeKeyPassthroughWhenPinned() ||
        enterPassthroughCheck_->isChecked() != Settings::enterKeyPassthroughWhenPinned() ||
        arrowPassthroughCheck_->isChecked() != Settings::arrowKeyPassthroughWhenPinned() ||
        badgeCtrlCheck_->isChecked() != Settings::badgeKeyCtrlWhenPinned() ||
        enterCtrlCheck_->isChecked() != Settings::enterKeyCtrlWhenPinned() ||
        arrowCtrlCheck_->isChecked() != Settings::arrowKeyCtrlWhenPinned() ||
        autoStartCheck_->isChecked() != Settings::autoStart() ||
        runAsAdminCheck_->isChecked() != Settings::runAsAdmin() ||
        checkUpdatesCheck_->isChecked() != Settings::checkUpdatesOnStartup();
}

void SettingsWindow::updateApplyButton() {
    if(fontPreview_){QFont preview=uiFontFamilyCombo_->currentFont();preview.setPointSize(uiFontSizeSpin_->value());preview.setWeight(QFont::Medium);preview.setStyleStrategy(QFont::PreferAntialias);preview.setHintingPreference(QFont::PreferFullHinting);fontPreview_->setFont(preview);}
    applyButton_->setEnabled(savePending_ || hasUnappliedChanges());
}

bool SettingsWindow::persistAppliedSettings() {
    savePending_ = !Settings::save();
    saveStatus_->setText(savePending_
        ? QStringLiteral("设置未写入磁盘。部分修改已在当前会话生效，请检查数据目录后再点应用。")
        : QString());
    saveStatus_->setVisible(savePending_);
    updateApplyButton();
    return !savePending_;
}

// “应用”和“确定”都走这里：先校验，再把界面上的值落到设置和正在运行的程序上。返回 false 表示没应用成功
bool SettingsWindow::apply() {
    // 焦点离开输入框时旧快捷键已恢复注册，这里才是新快捷键真正生效的地方。两个快捷键都按复选框的勾选状态校验，都过了再动手
    const bool enhanced = enhancedHotkeyCheck_->isChecked();
    const bool modeChanging = enhanced != Settings::enhancedHotkey();
    if (modeChanging && BatchEdit::isActive()) { // 批量编辑期间短语都锁着，不能改它们的快捷键
        QMessageBox::information(this, "提示", "请关闭批量编辑窗口后再切换增强快捷键。");
        return false;
    }
    QString newHotkey = hotkeyEdit_->hotkey();
    QString newCaptureHotkey = captureHotkeyEdit_->hotkey();
    QStringList phraseHotkeys = currentPhraseHotkeys();
    if (modeChanging) {
        // 切换模式时全部快捷键（含输入框里还没应用的）一起换成新模式的写法：开 → 不分左右的改成左侧；关 → 左侧的改成不分左右，
        // 含右侧修饰键的、换完和已有的同名的保持原样，在普通模式下显示为已失效。先在内存里算好，校验都过了才落到数据上
        QStringList all = QStringList{newHotkey, newCaptureHotkey} + phraseHotkeys;
        all = convertHotkeysForMode(all, enhanced);
        newHotkey = all[0];
        newCaptureHotkey = all[1];
        phraseHotkeys = all.mid(2);
        // 打开之前把换完的全集两两查一遍：关着时休眠的增强快捷键、以前普通模式下允许的重复（短语和呼出快捷键一样），
        // 一开增强模式就会被同一次按键一起触发。有冲突就什么都不改
        if (enhanced) {
            QVector<HotkeyUse> uses = otherHotkeyUses(true, newCaptureHotkey, phraseHotkeys);
            uses.prepend({newHotkey, "呼出主窗口"});
            QStringList conflicts = hotkeyConflicts(uses);
            if (!conflicts.isEmpty()) {
                const int total = conflicts.size();
                if (total > 10) conflicts = conflicts.mid(0, 10) << QString("……共 %1 处").arg(total);
                QMessageBox::warning(this, "无法开启增强快捷键", QString("下面这些快捷键开启增强快捷键后会互相冲突（一个是另一个的第一段，或者会被同一次按键同时触发），请先修改：  \n\n%1  ").arg(conflicts.join("  \n")));
                enhancedHotkeyCheck_->setChecked(false);
                updateApplyButton();
                return false;
            }
        }
    }

    const bool hotkeyChanged = newHotkey != Settings::hotkey();
    if (hotkeyChanged) {
        // 这里不要求现在就能用（mustWorkNow）：录入时失焦已经拦过一遍，走到这里还是增强型的只能是切模式换出来的，
        // 拒绝了回退的存盘值同样是增强型，不如照常保存、提示已失效
        if (newHotkey.isEmpty() || !validateHotkey(newHotkey, enhanced, false, hotkeys_, hotkeyEdit_, nullptr, otherHotkeyUses(true, newCaptureHotkey, phraseHotkeys))) {
            hotkeyEdit_->setHotkey(Settings::hotkey());
            updateApplyButton();
            return false;
        }
        if (newHotkey == newCaptureHotkey) {
            QMessageBox::warning(hotkeyEdit_, "快捷键不合规", "不能和“选中文字存入短语库”的快捷键相同  ");
            hotkeyEdit_->setHotkey(Settings::hotkey());
            updateApplyButton();
            return false;
        }
    }
    const bool captureChanged = newCaptureHotkey != Settings::captureHotkey();
    if (captureChanged && !validateCaptureHotkey(newCaptureHotkey, newHotkey, phraseHotkeys)) {
        captureHotkeyEdit_->setHotkey(Settings::captureHotkey());
        updateApplyButton();
        return false;
    }

    // 先切模式（全部快捷键按新模式重新注册），再换呼出、存短语快捷键，后者就直接注册在新模式下
    if (modeChanging) {
        hotkeys_.setEnhancedMode(enhanced);
        Settings::setEnhancedHotkey(enhanced);
        PhraseList *list = mainWindow_->phraseList();
        bool phrasesConverted = false;
        for (int i = 0; i < list->count() && i < phraseHotkeys.size(); ++i) {
            if (PhraseItem::hotkey(list->item(i)) == phraseHotkeys[i]) continue;
            PhraseItem::setHotkey(list->item(i), phraseHotkeys[i]);
            phrasesConverted = true;
        }
        if (phrasesConverted) mainWindow_->commitPhraseChanges(); // 落盘（导入备份后冻结落盘时它自己跳过）+ 按新模式重建短语快捷键 + 过滤
    }
    if (hotkeyChanged) {
        hotkeys_.showHotkey()->setShortcut(newHotkey, true);
        Settings::setHotkey(newHotkey);
    }
    if (captureChanged) {
        const bool enabled = !newCaptureHotkey.isEmpty();
        // 普通模式下只有增强模式才认的写法本来就不注册（存着、显示已失效），注册不上不是被别的程序占了
        const bool registrableNow = enhanced || !HotkeySpec::parse(newCaptureHotkey).requiresEnhancedMode();
        if (!hotkeys_.captureHotkey()->setShortcut(newCaptureHotkey, enabled) && enabled && registrableNow) {
            QMessageBox::warning(captureHotkeyEdit_, "快捷键不可用", "该快捷键可能已被其他程序占用，请换一个  ");
            hotkeys_.captureHotkey()->setShortcut(Settings::captureHotkey(), !Settings::captureHotkey().isEmpty());
            captureHotkeyEdit_->setHotkey(Settings::captureHotkey());
            updateApplyButton();
            return false;
        }
        Settings::setCaptureHotkey(newCaptureHotkey);
    }

    const bool badgeChanged = badgeTopLeftCheck_->isChecked() != Settings::badgeTopLeft();
    const bool sizeChanged = widthSpin_->value() != Settings::mainWidth() || heightSpin_->value() != Settings::mainHeight();
    const bool paddingChanged = paddingHorizontalSpin_->value() != Settings::itemPaddingHorizontal() || paddingVerticalSpin_->value() != Settings::itemPaddingVertical();
    const bool alwaysOnTopChanged = alwaysOnTopCheck_->isChecked() != Settings::alwaysOnTop();
    const bool uiFontChanged = uiFontFamilyCombo_->currentFont().family() != Settings::uiFontFamily() ||
        uiFontSizeSpin_->value() != Settings::uiFontSize();

    // 安全区、面板延时、切组首选项、输出间隔、悬停提示延迟这些都是用的时候现读设置，写进去就立即生效
    Settings::setMainWidth(widthSpin_->value());
    Settings::setMainHeight(heightSpin_->value());
    Settings::setUiFontFamily(uiFontFamilyCombo_->currentFont().family());
    Settings::setUiFontSize(uiFontSizeSpin_->value());
    Settings::setAlwaysOnTop(alwaysOnTopCheck_->isChecked());
    Settings::setAskBeforeClose(askBeforeCloseCheck_->isChecked());
    Settings::setCloseToTray(closeToTrayCheck_->isChecked());
    Settings::setToolTipDelayMs(toolTipDelaySpin_->value());
    Settings::setSearchOnSummon(searchOnSummonCheck_->isChecked());
    Settings::setFloatingBall(floatingBallCheck_->isChecked());
    Settings::setStopOutputOnWindowSwitch(stopOnSwitchCheck_->isChecked());
    Settings::setDirectTextInput(directTextInputCheck_->isChecked());
    Settings::setDefaultItemHeight(itemHeightSpin_->value());
    Settings::setItemPaddingHorizontal(paddingHorizontalSpin_->value());
    Settings::setItemPaddingVertical(paddingVerticalSpin_->value());
    Settings::setScrollStep(scrollStepSpin_->value());
    Settings::setScrollSafePixels(safeAreaSpin_->value());
    Settings::setGroupPanelDelayMs(groupPanelDelaySpin_->value());
    Settings::setGroupPanelSafePixels(groupPanelSafeAreaSpin_->value());
    Settings::setGroupPanelAlwaysVisible(groupPanelAlwaysVisibleCheck_->isChecked());
    Settings::setGroupPanelHoverSwitch(groupPanelHoverSwitchCheck_->isChecked());
    Settings::setSelectFirstOnGroupSwitch(selectFirstCheck_->isChecked());
    Settings::setBadgeTopLeft(badgeTopLeftCheck_->isChecked());
    Settings::setOutputDelayMs(outputDelaySpin_->value());
    Settings::setBadgeKeyPassthroughWhenPinned(badgePassthroughCheck_->isChecked());
    Settings::setEnterKeyPassthroughWhenPinned(enterPassthroughCheck_->isChecked());
    Settings::setArrowKeyPassthroughWhenPinned(arrowPassthroughCheck_->isChecked());
    Settings::setBadgeKeyCtrlWhenPinned(badgeCtrlCheck_->isChecked());
    Settings::setEnterKeyCtrlWhenPinned(enterCtrlCheck_->isChecked());
    Settings::setArrowKeyCtrlWhenPinned(arrowCtrlCheck_->isChecked());
    Settings::setCheckUpdatesOnStartup(checkUpdatesCheck_->isChecked());

    if (uiFontChanged) {
        Settings::applyUiFont();
        mainWindow_->applySize();
        mainWindow_->reapplyPhraseLayout();
    }
    if(badgeChanged&&!uiFontChanged)mainWindow_->reapplyPhraseLayout();
    mainWindow_->applyScrollStep();
    mainWindow_->applyFloatingBall();
    if (paddingChanged) mainWindow_->reapplyPhraseLayout(); // 内边距变了行高也变，要连多列一起重排
    if (sizeChanged) mainWindow_->applySize();
    mainWindow_->groupPanel()->applyAlwaysVisible(); // 常显、悬停切换开关可能刚改过；面板高度按主窗口高度算，也要重摆
    if (alwaysOnTopChanged) mainWindow_->applyAlwaysOnTop();

    if (!persistAppliedSettings()) return false;

    // 自启这两项最后应用：可能弹 UAC、可能失败，失败要恢复原样
    const bool oldAutoStart = Settings::autoStart();
    const bool oldRunAsAdmin = Settings::runAsAdmin();
    const bool newRunAsAdmin = runAsAdminCheck_->isChecked();
    const bool startupChanged = autoStartCheck_->isChecked() != oldAutoStart || newRunAsAdmin != oldRunAsAdmin;
    if (startupChanged) {
        Settings::setAutoStart(autoStartCheck_->isChecked());
        Settings::setRunAsAdmin(newRunAsAdmin);
        const bool applied = AutoStart::apply(false);
        LexKeyApp::reinstallHooks(); // 刚才可能卡在 UAC 上好几秒
        if (!applied) {
            Settings::setAutoStart(oldAutoStart);
            Settings::setRunAsAdmin(oldRunAsAdmin);
            AutoStart::apply(true); // 按原设置恢复系统状态，不打扰模式保证这里不再弹 UAC
            persistAppliedSettings();
            loadValues();
            QMessageBox::information(this, "提示", "应用开机自启动设置失败");
            return false;
        }
        if (!persistAppliedSettings()) return false;
    }

    if(vaultValuesChanged()){
        if(!VaultDialog::saveSecuritySettings(vaultBaseline_,vaultValues(),vaultForget_->isChecked())){
            saveStatus_->setText(QStringLiteral("密码箱设置或本机记住的登录未能完整更新，请检查数据目录后重试。"));
            saveStatus_->show();
            updateApplyButton();
            return false;
        }
        loadVaultValues();
    }

    // 输入框换成转换后的写法（没切模式时就是刚应用的值，不会变）
    hotkeyEdit_->setHotkey(Settings::hotkey());
    captureHotkeyEdit_->setHotkey(Settings::captureHotkey());
    updateEnhancedOnlyHint();
    updateApplyButton();
    // 只提醒呼出快捷键（叫不出主窗口了），照样保存：数据都留着，重新开启就恢复。其余已失效的只在灰字里报个数
    if ((modeChanging || hotkeyChanged) && !enhanced && HotkeySpec::parse(Settings::hotkey()).requiresEnhancedMode()) QMessageBox::information(this, "提示", "全局快捷键已失效。  ");

    // 刚勾上“以管理员权限启动”而当前进程还是普通权限：问一句要不要现在重启，而不是直接把正在用的 语钥 掐掉
    if (startupChanged && newRunAsAdmin && !oldRunAsAdmin && !Elevation::isProcessElevated()) {
        QMessageBox box(QMessageBox::Question, "语钥", "重启语钥生效", QMessageBox::NoButton, this);
        QPushButton *restartButton = box.addButton("立即重启", QMessageBox::RejectRole); // 交换角色让它显示在右边
        QPushButton *laterButton = box.addButton("暂不重启", QMessageBox::AcceptRole); // 不重启也行，下次启动照样生效
        box.setDefaultButton(restartButton);
        box.setEscapeButton(laterButton);
        box.exec();
        if (box.clickedButton() == restartButton && !app_->restartElevated()) {
            QMessageBox::information(this, "提示", "重启失败，请手动重启"); // 用户拒绝了 UAC；开关仍会在下次启动时生效
        }
    }
    return true;
}

void SettingsWindow::open() {
    if (!isVisible()) {
        // 用户可能绕过 语钥 自己删了计划任务或注册表项，以系统里的真实状态为准
        const bool enabled = AutoStart::isEnabledInSystem();
        if (Settings::autoStart() != enabled) {
            Settings::setAutoStart(enabled);
            Settings::save();
        }
        loadValues();
        WindowStyle::moveOnScreen(this,Settings::windowPos(WindowSlot::Settings));
        show();
    }
    if (isMinimized()) showNormal();
    raise();
    activateWindow();
}

// 正文里的 <img>/<file> 路径保持原文，不读取路径指向的文件
void SettingsWindow::exportBackup() {
    if(QMessageBox::question(this,QStringLiteral("导出普通备份"),
        QStringLiteral("普通备份含明文短语、分组及设置，不含加密密码箱。请仅保存到可信位置。继续？"),
        QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes)return;
    const QString defaultName = QString("语钥备份_%1").arg(QDate::currentDate().toString(Qt::ISODate));
    const QString selected = QFileDialog::getSaveFileName(this, "导出语钥备份", QDir::home().filePath(defaultName), "语钥备份文件 (*)");
    if (selected.isEmpty()) return;
    // 用户手动输了 .txt 之类的扩展名也照样导出成无扩展名文件
    const QFileInfo selectedInfo(selected);
    QString filePath = selected;
    if (!selectedInfo.suffix().isEmpty()) filePath = selectedInfo.dir().filePath(selectedInfo.completeBaseName());
    QString error;
    if(!DataFile::safeExportDestination(filePath,error)){
        QMessageBox::warning(this,QStringLiteral("导出备份失败"),error);return;
    }
    if (filePath != selected && QFile::exists(filePath)) {
        if (QMessageBox::question(this, "确认覆盖", QString("文件“%1”已存在，是否覆盖？").arg(QFileInfo(filePath).fileName()), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    }
    if (!DataFile::safeExportDestination(filePath,error) ||
        !DataFile::writeAtomically(filePath, Backup::create(*mainWindow_->phraseList(), mainWindow_->groups()), error)) {
        QMessageBox::warning(this, "导出备份失败", QString("无法导出备份：%1").arg(error));
        return;
    }
    QMessageBox::information(this, "导出备份成功", QString("备份已导出到：\n%1").arg(QDir::toNativeSeparators(filePath)));
}

// 校验阶段只读不写；用户确认后才替换三个数据文件，所以取消、校验失败、替换失败都不会动现有数据
void SettingsWindow::importBackup() {
    const QString filePath = QFileDialog::getOpenFileName(this, "导入语钥备份", QDir::homePath(), "语钥备份文件 (*)");
    if (filePath.isEmpty()) return;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "导入备份失败", QString("无法读取备份：%1").arg(file.errorString()));
        return;
    }
    const QByteArray fileData = file.readAll();
    file.close();
    Backup::Data backup;
    QString error;
    if (!Backup::parse(fileData, backup, error)) {
        QMessageBox::warning(this, "导入备份失败", QString("文件无效或已损坏：%1").arg(error));
        return;
    }
    if (QMessageBox::warning(this, "确认导入备份", "导入备份将完全覆盖当前的全部设置、分组和短语，且无法撤销。\n\n是否继续？", QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;

    Backup::moveWindowsOntoScreens(backup.settings);
    if (!Backup::replaceDataFiles(backup, error)) {
        QMessageBox::warning(this, "导入备份失败", QString("导入失败：%1").arg(error));
        return;
    }
    Settings::freezeWrites(); // 从这一刻起旧进程只准退出，绝不能再落盘覆盖导入结果

    bool versionKnown = false;
    const int comparison = compareVersions(backup.appVersion, kAppVersion, versionKnown);
    if (versionKnown && comparison > 0) {
        QMessageBox::warning(this, "导入成功", QString("刚刚导入的备份来自 语钥 的较新版本（%1），某些设置或短语内容可能无法被完整识别或支持。建议更新到最新版本。").arg(backup.appVersion));
    } else if (!versionKnown || comparison < 0) {
        const QString exportedAt = backup.exportedAtUtc.toLocalTime().toString("yyyy年M月d日 HH:mm:ss");
        QMessageBox::warning(this, "导入成功", QString("刚刚导入的备份版本较旧或未知（导出于：%1），建议重新导出以更新备份。").arg(exportedAt));
    } else {
        QMessageBox::information(this, "导入成功", "备份已完整导入，语钥 将立即重启。");
    }
    app_->restartAfterImport(this);
}

void SettingsWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    loadVaultValues();updateApplyButton();
    if (sizeInitialized_) {
        // Reopen on a smaller screen without restoring an off-screen frame.
        if(!isMaximized()&&!isMinimized()){
            targetOuterSize_=outerSize();
            fitToTargetSize(computedBorder());
        }
        return;
    }
    sizeInitialized_ = true;
    // 目标尺寸只取一次：校正时再读设置会读到上次四舍五入后存回去的值，越变越大
    targetOuterSize_ = Settings::settingsWindowSize();
    // 这时原生窗口已建好但还没显示，Qt 也还没把几何同步过去，GetWindowRect 拿到的是个无关的尺寸，
    // 拿它算边框会让窗口先以错误大小露面再跳一下。所以这次按窗口样式直接算边框
    fitToTargetSize(computedBorder());
    QTimer::singleShot(0, this, [this]() {
        fitToTargetSize(outerSize() - size());
    }); // 真正贴到屏幕上后按实际边框再校正一次（抹掉换算的四舍五入误差、跨 DPI 屏的偏差）
}

// 不用 frameGeometry()：它只算 DWM 那圈看得见的边，不含 Win10/11 外面那圈透明拖拽边
QSize SettingsWindow::outerSize() {
    RECT rect;
    if (!GetWindowRect(reinterpret_cast<HWND>(winId()), &rect)) return frameGeometry().size();
    const qreal ratio = devicePixelRatioF(); // GetWindowRect 给的是物理像素
    return QSize(qRound((rect.right - rect.left) / ratio), qRound((rect.bottom - rect.top) / ratio));
}

bool SettingsWindow::validateCaptureHotkey(const QString &hotkey, const QString &summon, const QStringList &phraseHotkeys) {
    if (hotkey.isEmpty()) return true;
    // 普通模式下也收只有增强模式才认的写法，存着不注册、显示已失效
    if (!validateHotkey(hotkey, enhancedHotkeyCheck_->isChecked(), false, hotkeys_, captureHotkeyEdit_, nullptr, otherHotkeyUses(false, summon, phraseHotkeys))) return false;
    // validateHotkey 只和短语快捷键查重，呼出快捷键要自己比
    if (hotkey == summon || hotkey == Settings::hotkey()) {
        QMessageBox::warning(captureHotkeyEdit_, "快捷键不合规", "不能和呼出主窗口的快捷键相同  ");
        return false;
    }
    return true;
}

QVector<HotkeyUse> SettingsWindow::otherHotkeyUses(bool forSummon, const QString &otherValue, const QStringList &phraseHotkeys) const {
    // 注册表里的呼出、存短语快捷键还是旧值，用调用方给的（输入框里正在改的、或切换模式时转换后的）
    QVector<HotkeyUse> uses;
    if(auto *vault=hotkeys_.vaultHotkey())uses.append({vault->hotkey(),QStringLiteral("呼出密码箱")});
    if (!otherValue.isEmpty()) uses.append({otherValue, forSummon ? "“选中文字存入短语库”" : "呼出主窗口"});
    for (int i = 0; i < phraseHotkeys.size(); ++i) {
        if (phraseHotkeys[i].isEmpty()) continue;
        const QString owner = hotkeys_.phraseOwner(i);
        uses.append({phraseHotkeys[i], owner.isEmpty() ? QString("第 %1 条短语").arg(i + 1) : owner});
    }
    return uses;
}

QStringList SettingsWindow::currentPhraseHotkeys() const {
    QStringList hotkeys;
    const PhraseList *list = mainWindow_->phraseList();
    for (int i = 0; i < list->count(); ++i)
        hotkeys.append(PhraseItem::hotkey(list->item(i)));
    return hotkeys;
}

void SettingsWindow::updateEnhancedOnlyHint() {
    // 短语还是当前模式的写法，按复选框的目标模式换算后再数，和应用后一致
    const int count = countSleepingHotkeys(QStringList{hotkeyEdit_->hotkey(), captureHotkeyEdit_->hotkey()} + currentPhraseHotkeys(), enhancedHotkeyCheck_->isChecked());
    enhancedOnlyHint_->setText(QString("有 %1 条快捷键已失效。").arg(count));
    enhancedOnlyHint_->setVisible(count > 0);
}

// 和 GetWindowRect 一样含透明拖拽边，但不依赖窗口当前的实际几何
QSize SettingsWindow::computedBorder() {
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    const qreal ratio = devicePixelRatioF();
    RECT rect{0, 0, 0, 0};
    if (!AdjustWindowRectExForDpi(&rect, GetWindowLongW(hwnd, GWL_STYLE), FALSE, GetWindowLongW(hwnd, GWL_EXSTYLE), qRound(ratio * 96))) return QSize();
    return QSize(qRound((rect.right - rect.left) / ratio), qRound((rect.bottom - rect.top) / ratio));
}

// 把“外框 620*576”换算成客户区尺寸：最小外框和默认外框都和 TrafficMonitor 中文设置窗口一致
void SettingsWindow::fitToTargetSize(const QSize &border) {
    if(isMaximized()||isMinimized())return;
    const QScopedValueRollback<bool> fitting(fittingSize_,true);
    const auto *display=screen();
    if(!display)return;
    const QRect available=display->availableGeometry();
    // The native frame query may fail for a virtual screen. Use Qt's frame
    // margins as a fallback; do not retain a minimum larger than the work area.
    QSize frame=border;
    if(frame.isEmpty())frame=frameGeometry().size()-size();
    frame=QSize(qMax(0,frame.width()),qMax(0,frame.height()));
    const QSize capacity=QSize(qMax(1,available.width()-frame.width()),
                               qMax(1,available.height()-frame.height()));
    const QSize normalMinimum=(QSize(620,576)-frame).expandedTo(QSize(1,1));
    setMinimumSize(normalMinimum.boundedTo(capacity));
    resize((targetOuterSize_-frame).expandedTo(minimumSize()).boundedTo(capacity));
    const QRect actual=frameGeometry();
    const QPoint bounded(qBound(available.left(),actual.left(),qMax(available.left(),available.right()-actual.width()+1)),
                         qBound(available.top(),actual.top(),qMax(available.top(),available.bottom()-actual.height()+1)));
    if(bounded!=actual.topLeft())move(pos()+bounded-actual.topLeft());
}

void SettingsWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (Settings::writesFrozen() || !sizeInitialized_ || fittingSize_) return;
    if (isMaximized() || isMinimized() || !isVisible()) return; // 只记普通状态的尺寸
    Settings::setSettingsWindowSize(outerSize());
    Settings::saveLater();
}

void SettingsWindow::moveEvent(QMoveEvent *event) {
    QWidget::moveEvent(event);
    if (Settings::writesFrozen() || fittingSize_ || !isActiveWindow()) return;
    Settings::setWindowPos(WindowSlot::Settings, pos());
    Settings::saveLater();
}

void SettingsWindow::closeEvent(QCloseEvent *event) {
    if(hasUnappliedChanges()){
        const auto answer=QMessageBox::question(this,QStringLiteral("未应用的设置"),QStringLiteral("设置尚未应用，是否放弃修改？"),QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel);
        if(answer!=QMessageBox::Discard){event->ignore();return;}
    }
    loadValues();
    QWidget::closeEvent(event);
}
