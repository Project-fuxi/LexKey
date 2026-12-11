#include "ui/mainwindow.h"

#include "core/files.h"
#include "core/assettransfer.h"
#include <QFileDialog>
#include <QDrag>
#include <QMimeData>
#include <QDropEvent>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include "core/groupmodel.h"
#include "core/phrase.h"
#include "core/phrasesearch.h"
#include "core/pinyinindex.h"
#include "core/settings.h"
#include "core/version.h"
#include "hotkey/globalhotkey.h"
#include "hotkey/hotkeyinput.h"
#include "output/keyinjector.h"
#include "output/outputrunner.h"
#include "output/outputtarget.h"
#include "platform/nativeui.h"
#include "ui/batchedit.h"
#include "ui/grouppanel.h"
#include "ui/phraseeditor.h"
#include "ui/phraselist.h"
#include "ui/quicksearchpalette.h"
#include "ui/popups.h"
#include "ui/stylesheets.h"
#include "ui/vaultdialog.h"
#include <QScrollArea>

#include <QApplication>
#include <QSystemTrayIcon>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QStackedWidget>
#include <QFrame>
#include <QPlainTextEdit>
#include <QInputDialog>
#include <QListWidget>
#include <QListView>
#include <QStringListModel>
#include <QSortFilterProxyModel>
#include <QItemSelectionModel>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QtMath>
#include <QStyle>
#include <QShortcut>
#include <QScreen>
#include <QMouseEvent>
#include <QEnterEvent>
#include <QMessageBox>
#include <QCheckBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QTabBar>
#include <QSignalBlocker>
#include <QPersistentModelIndex>
#include <QToolTip>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QDir>
#include <functional>
#include <algorithm>
#include <memory>

#include <windows.h>

MainWindow *MainWindow::instance_ = nullptr;

MainWindow::MainWindow(GroupModel &groups, HotkeyRegistry &hotkeys) : QWidget(nullptr), groups_(groups), hotkeys_(hotkeys) {
    instance_ = this;
    phraseStatsTimer_=new QTimer(this);
    phraseStatsTimer_->setSingleShot(true);phraseStatsTimer_->setInterval(1500);
    connect(phraseStatsTimer_,&QTimer::timeout,this,[this]{PhraseStore::save(*list_,groups_);});
    connect(qApp,&QCoreApplication::aboutToQuit,this,&MainWindow::flushPendingPhraseStats);
    setStyleSheet(StyleSheets::kApp);
    setWindowTitle(QStringLiteral("语钥"));
    setWindowIcon(QIcon(Paths::icon("lexkey.ico")));

    list_ = new PhraseList(this);
    PhraseStore::load(*list_, groups_);
    for(int i=0;i<groups_.count();++i)if(groups_.name(i)==Settings::lastGroup()){groups_.setCurrentIndex(i);break;}
    applyScrollStep();
    hotkeys_.rebuildPhraseHotkeys(*list_);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if(managingPhrases_){updatePhraseActions();return;}
        outputPhrase(item);
    });

    navigator_ = new PhraseNavigator(list_, groups_, this);
    groupButton_ = new GroupButton(this);
    groupPanel_ = new GroupPanel(this, groups_, groupButton_);
    navigator_->setGroupPanel(groupPanel_);
    groupPanel_->refreshButtonText();

    search_ = new QLineEdit(this);
    search_->setClearButtonEnabled(true);
    search_->setPlaceholderText(QStringLiteral("搜索当前范围"));
    search_->setAccessibleName(QStringLiteral("搜索短语"));
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) {
        Q_UNUSED(text);
        refreshFilter();
        list_->selectFirstVisible();
    });

    connect(list_->model(), &QAbstractItemModel::rowsMoved, this, [this]() {
        commitPhraseChanges();
    }); // 拖动排序完成
    connect(&groups_, &GroupModel::moved, this, [this]() {
        syncGroupTabs();
        groupPanel_->rebuild();
        if(!checkedGroupMove_)PhraseStore::save(*list_, groups_);
    });

    // 过滤要在量行高之前做，量到的才是当前分组里看得见的条目
    refreshFilter();
    reapplyPhraseLayout();
    list_->selectFirstVisible();
    connect(&groups_, &GroupModel::currentChanged, this, &MainWindow::onCurrentGroupChanged);
    connectGroupSignals();

    createIconButtons();
    groupTabs_=new QTabBar(this);
    groupTabs_->setObjectName("phraseGroupTabs");
    groupTabs_->setExpanding(false);
    groupTabs_->setUsesScrollButtons(true);
    groupTabs_->setElideMode(Qt::ElideRight);
    groupTabs_->setFocusPolicy(Qt::NoFocus);
    groupTabs_->setAccessibleName(QStringLiteral("短语分组与筛选"));
    connect(groupTabs_,&QTabBar::currentChanged,this,[this](int index){
        selectGroupNavigationRow(index);
    });
    frequentButton_=new QPushButton(QStringLiteral("常用"),this);
    frequentButton_->setObjectName("phraseFrequent");
    frequentButton_->setToolTip(QStringLiteral("按调用次数排列，仅统计手动调用短语"));
    frequentButton_->setFocusPolicy(Qt::NoFocus);
    connect(frequentButton_,&QPushButton::clicked,this,&MainWindow::showFrequentMenu);
    syncGroupTabs();
    manageButton_=new QPushButton(QStringLiteral("管理"),this);
    manageButton_->setObjectName("phraseManage");manageButton_->setCheckable(true);
    manageButton_->setFocusPolicy(Qt::NoFocus);
    manageButton_->setToolTip(QStringLiteral("编辑、整理短语；全库导入导出请使用分组操作"));
    connect(manageButton_,&QPushButton::toggled,this,&MainWindow::setPhraseManagement);
    list_->setAccessibleDescription(QStringLiteral("单击短语输入，管理用于编辑"));
    buildQuickLayout();

    phraseMenu_.setParent(this,Qt::Popup); // Keep it an owned popup, not a page in the window layout.
    phraseMenu_.setStyleSheet(StyleSheets::kApp);
    pickTextAction_ = phraseMenu_.addAction("选取文字");
    editAction_ = phraseMenu_.addAction("修改");
    addAfterAction_ = phraseMenu_.addAction("在当前短语后添加短语");
    moveMenu_ = phraseMenu_.addMenu("移动到分组"); // 子菜单是 phraseMenu_ 的子对象，样式表跟着继承
    moveMenu_->setToolTipsVisible(true);
    favoriteAction_=phraseMenu_.addAction(QStringLiteral("收藏短语"));
    deleteAction_ = phraseMenu_.addAction("删除");
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QWidget::customContextMenuRequested, this, &MainWindow::showPhraseContextMenu);

    qApp->installEventFilter(this);
    setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint); // 只留关闭按钮
    if (Settings::alwaysOnTop()) setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
    applySize();
}

MainWindow::~MainWindow() {
    delete floatingBall_;floatingBall_=nullptr;
    flushPendingPhraseStats();
    qApp->removeEventFilter(this);
    if (quickPalette_) {
        quickPalette_->hide();
        delete quickPalette_;
        quickPalette_ = nullptr;
    }
    if (instance_ == this) instance_ = nullptr;
}

MainWindow *MainWindow::instance() {
    return instance_;
}

PhraseList *MainWindow::phraseList() const {
    return list_;
}
GroupModel &MainWindow::groups() const {
    return groups_;
}
GroupPanel *MainWindow::groupPanel() const {
    return groupPanel_;
}
PhraseNavigator *MainWindow::navigator() const {
    return navigator_;
}
QLineEdit *MainWindow::searchBox() const {
    return search_;
}
HotkeyRegistry &MainWindow::hotkeys() const {
    return hotkeys_;
}

bool MainWindow::isQuickSearchPaletteVisible() const {
    return quickPalette_ && quickPalette_->isVisible();
}

QLineEdit *MainWindow::quickSearchPaletteSearchBox() const {
    return quickPalette_ ? quickPalette_->searchEdit() : nullptr;
}

QListWidget *MainWindow::quickSearchPaletteResults() const {
    return quickPalette_ ? quickPalette_->results() : nullptr;
}

QDialog *MainWindow::quickSearchPaletteDialog() const {
    return quickPalette_;
}

void MainWindow::ensureQuickSearchPalette() {
    if (quickPalette_) return;
    quickPalette_ = new QuickSearchPalette();
    connect(quickPalette_->searchEdit(), &QLineEdit::textChanged,
            this, [this] { refreshQuickSearchPalette(); });
    connect(quickPalette_->results(), &QListWidget::currentRowChanged,
            this, [this] { updateQuickSearchPreview(); });
    connect(quickPalette_, &QuickSearchPalette::activateRequested,
            this, &MainWindow::acceptQuickSearchPalette);
    connect(quickPalette_, &QDialog::rejected,
            this, [this] { cancelQuickSearchPalette(true); });
    connect(quickPalette_, &QuickSearchPalette::focusLost,
            this, [this] { cancelQuickSearchPalette(false); });
}

void MainWindow::refreshQuickSearchPalette() {
    if (!quickPaletteActive_ || !quickPalette_) return;

    const QString query = quickPalette_->searchEdit()->text().trimmed();
    const auto terms=PhraseSearch::queryTerms(query);
    QListWidget *results = quickPalette_->results();
    results->clear();

    struct RankedPhrase {
        int row = -1;
        int score = 0;
        int usage = 0;
        int fuzzy = 0;
        unsigned fields = 0;
    };
    QVector<RankedPhrase> ranked;
    ranked.reserve(list_->count());

    for (int row = 0; row < list_->count(); ++row) {
        QListWidgetItem *source = list_->item(row);
        const int usage = PhraseItem::invocationCount(source);
        if (query.isEmpty()) {
            ranked.append({row, 0, usage});
            continue;
        }

        const PhraseSearch::Match match = PhraseSearch::rankTerms(terms, {
            PhraseItem::searchAlias(source),
            PhraseItem::remark(source),
            PhraseItem::text(source),
            PhraseItem::group(source),
            PhraseItem::hotkey(source),
            PinyinIndex::searchAliases(PhraseItem::text(source) + QLatin1Char(' ') + PhraseItem::remark(source))
        });
        if (match.found()) ranked.append({row, match.score, usage, match.fuzzyTerms, match.fieldMask});
    }

    std::stable_sort(ranked.begin(), ranked.end(), [&query](const RankedPhrase &a, const RankedPhrase &b) {
        if (!query.isEmpty() && a.fuzzy != b.fuzzy) return a.fuzzy < b.fuzzy;
        if (!query.isEmpty() && a.score != b.score) return a.score > b.score;
        if (a.usage != b.usage) return a.usage > b.usage;
        return a.row < b.row;
    });

    constexpr int resultLimit = 30;
    const int matches = ranked.size();
    const int shown = qMin(matches, resultLimit);
    for (int i = 0; i < shown; ++i) {
        const int row = ranked.at(i).row;
        QListWidgetItem *source = list_->item(row);
        QString title = PhraseItem::remark(source);
        if (title.isEmpty()) title = PhraseItem::text(source).section('\n', 0, 0);
        title = title.simplified();
        if (title.size() > 76) title = title.left(73) + QChar(0x2026);
        const QString group = PhraseItem::group(source);
        const QString excerpt=PhraseSearch::snippet(PhraseItem::text(source),terms);
        // Keep the group and identifying label, then show a separate body excerpt.
        const QString display=query.isEmpty()?QStringLiteral("%1    ·    %2").arg(title,group):QStringLiteral("%1    ·    %2\n%3").arg(title,group,excerpt);
        auto *entry = new QListWidgetItem(display, results);
        entry->setData(Qt::UserRole,
            QVariant::fromValue(QPersistentModelIndex(list_->model()->index(row, 0))));
        const QStringList fieldLabels={QStringLiteral("别名"),QStringLiteral("备注"),QStringLiteral("正文"),
            QStringLiteral("分组"),QStringLiteral("快捷键"),QStringLiteral("拼音/首字母")};
        QStringList reasons;
        for(int field=0;field<fieldLabels.size();++field)
            if(ranked.at(i).fields&(1u<<field))reasons<<fieldLabels.at(field);
        QString reason=reasons.join(QStringLiteral("、"));
        if(ranked.at(i).fuzzy)reason+=QStringLiteral("（含近似匹配）");
        entry->setData(Qt::UserRole+1,reason);
        entry->setToolTip(Qt::convertFromPlainText(title+QLatin1Char('\n')+excerpt+
            (reason.isEmpty()?QString():QStringLiteral("\n命中：")+reason)));
    }

    if (shown == 0) {
        auto *empty = new QListWidgetItem(
            list_->count()==0 ? QStringLiteral("还没有短语 · 请在主窗口新建")
                              : QStringLiteral("没有匹配的短语 · 试试更短的关键词或拼音"), results);
        empty->setFlags(Qt::NoItemFlags);
        quickPalette_->setPreview(QString(), QString());
    } else {
        results->setCurrentRow(0);
        updateQuickSearchPreview();
    }

    const auto target=static_cast<HWND>(quickPaletteForegroundBefore_);
    DWORD targetPid=0;
    if(target)GetWindowThreadProcessId(target,&targetPid);
    const bool validTarget=target&&IsWindow(target)&&quickFocusBefore_&&quickPidBefore_&&
        targetPid==quickPidBefore_&&targetPid!=GetCurrentProcessId()&&IsWindow(reinterpret_cast<HWND>(quickFocusBefore_));
    quickPalette_->setResultCount(shown);
    quickPalette_->setHintText(shown>0&&!validTarget
        ? QStringLiteral("原输入目标不可用 · Enter 不发送 · Esc 关闭")
        : shown==0
        ? QStringLiteral("继续搜索或清空关键词    Esc 关闭")
        : matches > resultLimit
        ? QStringLiteral("↑ ↓ 选择    Enter 返回原窗口插入    Esc 关闭    ·    %1 / %2 条").arg(resultLimit).arg(matches)
        : QStringLiteral("↑ ↓ 选择    Enter 返回原窗口插入    Esc 关闭"));
}

void MainWindow::updateQuickSearchPreview() {
    if (!quickPaletteActive_ || !quickPalette_) return;
    QListWidgetItem *entry = quickPalette_->results()->currentItem();
    if (!entry) {
        quickPalette_->setPreview(QString(), QString());
        return;
    }

    const QPersistentModelIndex index =
        entry->data(Qt::UserRole).value<QPersistentModelIndex>();
    if (!index.isValid() || index.model() != list_->model() || index.row() >= list_->count()) {
        quickPalette_->setPreview(QString(), QString());
        return;
    }

    QListWidgetItem *source = list_->item(index.row());
    const QString reason=entry->data(Qt::UserRole+1).toString();
    quickPalette_->setPreview(PhraseItem::group(source)+(reason.isEmpty()?QString():QStringLiteral(" · 命中：")+reason), PhraseItem::text(source));
}

void MainWindow::cancelQuickSearchPalette(bool restoreFocus) {
    if (!quickPaletteActive_) return;
    const bool returnToMainSearch = quickPaletteWasMainSearchMode_;
    const HWND previous = static_cast<HWND>(quickPaletteForegroundBefore_);

    quickPaletteActive_ = false;
    quickSearchMode_ = false;
    if (quickPalette_) quickPalette_->hide();
    search_->setText(quickPalettePreviousSearchText_);
    refreshFilter();
    syncGroupTabs();
    if (quickPalettePreviousSelection_.isValid()
        && quickPalettePreviousSelection_.model() == list_->model()
        && quickPalettePreviousSelection_.row() < list_->count()) {
        auto *previousItem = list_->item(quickPalettePreviousSelection_.row());
        if (previousItem && !previousItem->isHidden()) list_->setCurrentItem(previousItem);
        else list_->selectFirstVisible();
    } else {
        list_->selectFirstVisible();
    }

    if (restoreFocus && returnToMainSearch) {
        searchMode_ = true;
        foregroundBeforeSearch_ = previous;
        searchFocusBefore_=quickFocusBefore_;searchPidBefore_=quickPidBefore_;
        WindowStyle::setNoActivate(winId(), false);
        raise();
        activateWindow();
        search_->setFocus(Qt::ShortcutFocusReason);
        search_->selectAll();
        BrowseHook::stop();
    } else {
        searchMode_ = false;
        foregroundBeforeSearch_ = nullptr;
        WindowStyle::setNoActivate(winId(), true);
        WindowStyle::addNoActivate(winId());
        if (isVisible()) BrowseHook::start();
        else BrowseHook::stop();

        if (restoreFocus && previous && IsWindow(previous)) {
            DWORD owner = 0;
            GetWindowThreadProcessId(previous, &owner);
            if (owner != GetCurrentProcessId()) SetForegroundWindow(previous);
        }
    }

    quickPaletteWasMainSearchMode_ = false;
    quickPalettePreviousSearchText_.clear();
    quickPalettePreviousSelection_ = QPersistentModelIndex();
    quickPaletteForegroundBefore_ = nullptr;
    quickFocusBefore_=0;quickPidBefore_=0;
}

void MainWindow::dismissQuickSearchPalette(bool restoreFocus) {
    cancelQuickSearchPalette(restoreFocus);
}

void MainWindow::cancelPendingQuickOutput(){
    if(pendingQuickOutput_){pendingQuickOutput_->stop();pendingQuickOutput_->deleteLater();pendingQuickOutput_=nullptr;}
}
void MainWindow::acceptQuickSearchPalette() {
    cancelPendingQuickOutput();
    if (!quickPaletteActive_ || !quickPalette_) return;
    QListWidgetItem *entry = quickPalette_->results()->currentItem();
    if (!entry || !(entry->flags() & Qt::ItemIsEnabled)) {
        quickPalette_->searchEdit()->setFocus(Qt::ShortcutFocusReason);
        return;
    }

    const QPersistentModelIndex index =
        entry->data(Qt::UserRole).value<QPersistentModelIndex>();
    if (!index.isValid() || index.model() != list_->model() || index.row() >= list_->count()) {
        refreshQuickSearchPalette();
        return;
    }

    QListWidgetItem *source = list_->item(index.row());
    const HWND target = static_cast<HWND>(quickPaletteForegroundBefore_);
    DWORD pid=0,currentPid=0;
    GetWindowThreadProcessId(target,&pid);
    const HWND foreground=GetForegroundWindow();
    GetWindowThreadProcessId(foreground,&currentPid);
    const auto expectedFocus=quickFocusBefore_;
    const auto expectedPid=quickPidBefore_;
    if (!target || !IsWindow(target) || !expectedFocus || !expectedPid ||
        pid!=expectedPid || pid==GetCurrentProcessId() ||
        (foreground!=target && currentPid!=GetCurrentProcessId())) {
        cancelQuickSearchPalette(false);
        showCursorHint(QStringLiteral("原输入窗口或焦点不可用，请重新定位光标后再呼出快搜。"),4200);
        return;
    }

    quickPaletteActive_ = false;
    // Restore while the palette is still foreground; hiding it first can lose
    // the foreground activation privilege and let another window take focus.
    if(foreground!=target)SetForegroundWindow(target);
    quickSearchMode_ = false;
    quickPalette_->hide();
    search_->setText(quickPalettePreviousSearchText_);
    refreshFilter();
    syncGroupTabs();

    searchMode_=false;
    foregroundBeforeSearch_=nullptr;
    searchFocusBefore_=0;searchPidBefore_=0;
    WindowStyle::setNoActivate(winId(),true);
    WindowStyle::addNoActivate(winId());
    quickPaletteWasMainSearchMode_ = false;
    quickPalettePreviousSearchText_.clear();
    quickPalettePreviousSelection_ = QPersistentModelIndex();
    quickPaletteForegroundBefore_ = nullptr;
    quickFocusBefore_=0;quickPidBefore_=0;
    if(!Settings::pinned())closeToTray();
    if(isVisible())BrowseHook::start();else BrowseHook::stop();
    if(vaultMode_||managingPhrases_||Settings::writesFrozen())return;
    const QPersistentModelIndex sourceIndex(list_->model()->index(list_->row(source),0));
    const QString text=PhraseItem::text(source);
    // SetForegroundWindow is asynchronous across input queues. Allow the original
    // window a short bounded settling interval; never activate a different window.
    auto *settle=new QTimer(this);pendingQuickOutput_=settle;settle->setInterval(15);
    auto elapsed=std::make_shared<QElapsedTimer>();elapsed->start();
    connect(settle,&QTimer::timeout,this,[this,settle,elapsed,target,expectedFocus,expectedPid,sourceIndex,text]{
        const HWND active=GetForegroundWindow();DWORD activePid=0;
        const DWORD thread=GetWindowThreadProcessId(active,&activePid);
        GUITHREADINFO info={};info.cbSize=sizeof(info);
        const bool exact=thread&&GetGUIThreadInfo(thread,&info)&&OutputTarget::sameFocusedTarget(
            reinterpret_cast<quintptr>(target),expectedFocus,expectedPid,reinterpret_cast<quintptr>(active),
            reinterpret_cast<quintptr>(info.hwndFocus),activePid);
        const bool canceled=pendingQuickOutput_!=settle||quickPaletteActive_||searchMode_||vaultMode_||managingPhrases_||hasBlockingWindow()||Settings::writesFrozen()||
            !sourceIndex.isValid()||sourceIndex.model()!=list_->model()||
            PhraseItem::text(list_->item(sourceIndex.row()))!=text||!IsWindow(target);
        if(!canceled&&exact&&elapsed->elapsed()<120){
            cancelPendingQuickOutput();
            recordPhraseInvocation(list_->item(sourceIndex.row()));
            OutputRunner::start(text,reinterpret_cast<quintptr>(target),expectedFocus,expectedPid);return;
        }
        // Do not wait through a switch to an unrelated app or retry focus stealing.
        if(canceled||(active!=target&&activePid!=GetCurrentProcessId())||elapsed->elapsed()>=120){
            if(pendingQuickOutput_==settle)cancelPendingQuickOutput();else{settle->stop();settle->deleteLater();}
            if(!canceled)showCursorHint(QStringLiteral("未能恢复原输入控件，未发送内容。请重新定位光标后再试。"),4200);
        }
    });
    settle->start();
}

void MainWindow::createIconButtons() {
    auto makeButton = [this](const QString &icon, const QString &toolTip) {
        auto *button = new QPushButton("", this);
        button->setObjectName("iconButton");
        button->setIcon(QIcon(Paths::icon(icon)));
        button->setIconSize(QSize(20, 20));
        button->setToolTip(toolTip);
        button->setAccessibleName(toolTip.section(QChar(0xff08),0,0));
        return button;
    };
    settingsButton_ = makeButton("settings.svg", "设置（右键：收起、退出）");
    connect(settingsButton_, &QPushButton::clicked, this, &MainWindow::settingsRequested);
    settingsButton_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(settingsButton_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos){
        QMenu menu(this);
        auto *tray=menu.addAction(QStringLiteral("收起到托盘"));
        auto *quit=menu.addAction(QStringLiteral("退出语钥"));
        auto *chosen=menu.exec(settingsButton_->mapToGlobal(pos));
        if(chosen==tray)closeToTray();
        else if(chosen==quit)emit exitRequested();
    });

    addButton_=new QPushButton(QStringLiteral("＋ 新建"),this);
    addButton_->setObjectName("phraseAction");
    addButton_->setFocusPolicy(Qt::NoFocus);
    connect(addButton_, &QPushButton::clicked, this, [this]() {
        openManagerAdd(groups_.currentName());
    });

    pinButton_ = makeButton(Settings::pinned() ? "pin_on.svg" : "pin_off.svg", "钉住/取消钉住窗口（ ` ）");
    connect(pinButton_, &QPushButton::clicked, this, &MainWindow::togglePinned);
    updatePinButton();
    phraseButton_ = new QPushButton(QStringLiteral("短语库"), this);
    phraseButton_->setObjectName("phrasePageTab");
    phraseButton_->setCheckable(true);phraseButton_->setChecked(true);
    connect(phraseButton_,&QPushButton::clicked,this,[this]{if(vaultMode_)VaultDialog::dismiss();else phraseButton_->setChecked(true);});
    vaultButton_ = new QPushButton(QStringLiteral("密码箱"), this);
    vaultButton_->setObjectName("vaultPageTab");
    vaultButton_->setCheckable(true);
    vaultButton_->setToolTip(QStringLiteral("打开独立加密凭据库"));
    connect(vaultButton_, &QPushButton::clicked, this, &MainWindow::summonVault);
}

void MainWindow::summonVault(){
        cancelPendingQuickOutput();
        HWND quickSearchTarget = quickPaletteActive_
            ? static_cast<HWND>(quickPaletteForegroundBefore_) : nullptr;
        if (quickPaletteActive_) cancelQuickSearchPalette(false);
        if(vaultMode_){vaultButton_->setChecked(true);raise();activateWindow();return;}
        if(hasBlockingWindowExcept(settingsWindow_)){vaultButton_->setChecked(false);return;}
        if(managingPhrases_)setPhraseManagement(false);
        HWND target = quickSearchTarget ? quickSearchTarget
                    : searchMode_ ? static_cast<HWND>(foregroundBeforeSearch_) : GetForegroundWindow();
        if (searchMode_) leaveSearchMode();
        if(!isVisible())summon();
        vaultMode_=true;BrowseHook::stop();hotkeys_.setPhraseHotkeysRegistered(false);
        groupPanel_->hide();
        phraseSurface_->hide();
        phraseButton_->setChecked(false);vaultButton_->setChecked(true);
        setAttribute(Qt::WA_ShowWithoutActivating,false);
        WindowStyle::setNoActivate(winId(),false);
        vaultPage_=VaultDialog::open(this,reinterpret_cast<quintptr>(target),[this]{leaveVaultPage();});
        if(!vaultPage_){leaveVaultPage();return;}
        vaultScroll_->setWidget(vaultPage_);
        vaultScroll_->show();vaultPage_->show();raise();activateWindow();
}

void MainWindow::leaveVaultPage(){
    vaultScroll_->hide();vaultScroll_->takeWidget();
    vaultMode_=false;vaultPage_.clear();hotkeys_.setPhraseHotkeysRegistered(true);
    phraseButton_->setChecked(true);vaultButton_->setChecked(false);
    phraseSurface_->show();
    updatePhraseActions();
    setAttribute(Qt::WA_ShowWithoutActivating,true);
    WindowStyle::setNoActivate(winId(),true);
    if(isVisible()){BrowseHook::start();groupPanel_->applyAlwaysVisible();}
}
void MainWindow::connectGroupSignals() {
    connect(groupPanel_, &GroupPanel::newGroupRequested, this, &MainWindow::createGroup);
    connect(groupPanel_, &GroupPanel::editGroupRequested, this, &MainWindow::editGroup);
    connect(groupPanel_, &GroupPanel::batchEditRequested, this, [this](int index) {
        BatchEdit::start(this, index);
    });
    connect(groupPanel_, &GroupPanel::batchAddRequested, this, [this](int index) {
        BatchEdit::startAdd(this, index);
    });
    connect(groupPanel_, &GroupPanel::deleteGroupRequested, this, &MainWindow::deleteGroup);
}

// Only group navigation uses this drag implementation. Phrase selection stays untouched.
class ManagerGroupModel final : public QStringListModel {
public:
    using QStringListModel::QStringListModel;
    std::function<bool(int,int)> reorder;
    Qt::ItemFlags flags(const QModelIndex &i) const override{
        auto f=QStringListModel::flags(i);
        if(!i.isValid()||i.row()<2)f&=~(Qt::ItemIsDragEnabled|Qt::ItemIsDropEnabled);
        return f;
    }
    bool moveRows(const QModelIndex &parent,int row,int count,const QModelIndex &dest,int child) override{
        if(parent.isValid()||dest.isValid()||count!=1||row<2||child<2||row>=rowCount()||child>rowCount()||child==row||child==row+1)return false;
        return reorder&&reorder(row,child>row?child-1:child);
    }
};
class ManagerGroupView final : public QListView {
public:
    using QListView::QListView;
    std::function<bool()> canReorder;
protected:
    void startDrag(Qt::DropActions) override {
        const int row=currentIndex().row();
        if(row<2||!canReorder||!canReorder())return;
        dragging_=row;
        QDrag drag(this);auto *mime=new QMimeData;
        mime->setData("application/x-lexkey-manager-group",QByteArray::number(row));
        drag.setMimeData(mime);GroupDragPreview::set(this,dragging_,dragging_);drag.exec(Qt::MoveAction);GroupDragPreview::clear(this);
        dragging_=-1;
    }
    void dragEnterEvent(QDragEnterEvent *event) override {
        if(event->source()==this&&dragging_>=2&&canReorder&&canReorder())event->acceptProposedAction();else event->ignore();
    }
    void dragMoveEvent(QDragMoveEvent *event) override {
        const auto pos=event->position().toPoint();
        if(event->source()==this&&dragging_>=2&&canReorder&&canReorder()){
            GroupDragPreview::scroll(this,pos);const int target=GroupDragPreview::target(this,pos);
            if(target>=2){GroupDragPreview::set(this,dragging_,target);event->acceptProposedAction();return;}
        }
        GroupDragPreview::clear(this);event->ignore();
    }
    void dragLeaveEvent(QDragLeaveEvent *event) override{GroupDragPreview::clear(this);event->accept();}
    void dropEvent(QDropEvent *event) override {
        const int target=GroupDragPreview::target(this,event->position().toPoint());
        GroupDragPreview::clear(this);
        if(event->source()==this&&dragging_>=2&&target>=2&&model()->moveRow({},dragging_,{},target>dragging_?target+1:target))event->acceptProposedAction();else event->ignore();
    }
private:
    int dragging_=-1;
};
class ManagerRowDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index) const override{
        if(!index.data(PhraseRole::Favorite).toBool()){QStyledItemDelegate::paint(painter,option,index);return;}
        QStyleOptionViewItem opt(option);initStyleOption(&opt,index);
        opt.text.remove(0,2); // proxy prefixes the visual favorite marker
        const QStyle *style=opt.widget?opt.widget->style():QApplication::style();
        const auto original=opt.rect;
        opt.text.clear();style->drawControl(QStyle::CE_ItemViewItem,&opt,painter,opt.widget);
        initStyleOption(&opt,index);opt.text.remove(0,2);opt.rect.adjust(29,0,0,0);
        style->drawControl(QStyle::CE_ItemViewItem,&opt,painter,opt.widget);
        painter->save();painter->setRenderHint(QPainter::Antialiasing);
        painter->setBrush(QColor("#FFE39A"));painter->setPen(Qt::NoPen);
        const QRect chip(original.left()+5,original.center().y()-11,24,22);painter->drawRoundedRect(chip,5,5);
        const QPointF center=chip.center();
        QPolygonF star;
        for(int i=0;i<10;++i){const qreal angle=(i*36.0-90.0)*3.141592653589793/180.0;const qreal radius=i%2?4.1:9.0;
            star<<center+QPointF(radius*qCos(angle),radius*qSin(angle));}
        painter->setBrush(QColor("#9A5700"));painter->setPen(Qt::NoPen);painter->drawPolygon(star);painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem &option,const QModelIndex &index) const override{
        auto size=QStyledItemDelegate::sizeHint(option,index);
        size.setHeight(qMax(size.height(),option.fontMetrics.height()+12));
        return size;
    }
};
class ManagerPhraseProxy final : public QSortFilterProxyModel {
public:
    explicit ManagerPhraseProxy(QObject *parent):QSortFilterProxyModel(parent){setDynamicSortFilter(false);}
    void setShowBody(bool value){
        if(showBody_==value)return;showBody_=value;
        if(rowCount())emit dataChanged(index(0,0),index(rowCount()-1,0),{Qt::DisplayRole,Qt::ToolTipRole});
    }
    void setScope(int scope,const QString &group,const QString &query){
        scope_=scope;group_=group;query_=query;invalidateFilter();
    }
    QVariant data(const QModelIndex &index,int role=Qt::DisplayRole) const override {
        if(!index.isValid())return {};
        const QModelIndex source=mapToSource(index);
        if(role==Qt::DisplayRole){
            QString value=source.data(PhraseRole::Remark).toString();
            const QString firstLine = source.data(PhraseRole::Text).toString().section(QLatin1Char('\n'), 0, 0).simplified();
            value = value.simplified();
            if (value.isEmpty()) value = firstLine;
            else if (showBody_ && !firstLine.isEmpty() && value != firstLine)
                value = QStringLiteral("%1  ·  %2").arg(value, firstLine);
            if(value.size()>100)value=value.left(99)+QStringLiteral("…");
            if(source.data(PhraseRole::Favorite).toBool())value=QStringLiteral("★ ")+value;
            return value;
        }
        if(role==Qt::ToolTipRole) {
            const QString remark = source.data(PhraseRole::Remark).toString();
            const QString body = source.data(PhraseRole::Text).toString();
            const QString summary = body.left(240) + (body.size() > 240 ? QStringLiteral("…") : QString());
            return Qt::convertFromPlainText(remark.trimmed().isEmpty() ? summary : showBody_ ? remark + QLatin1Char('\n') + summary : remark);
        }
        if(role==Qt::ForegroundRole||role==Qt::BackgroundRole||role==Qt::SizeHintRole)return {};
        return QSortFilterProxyModel::data(index,role);
    }
protected:
    bool filterAcceptsRow(int row,const QModelIndex &parent) const override {
        if(!sourceModel())return false;
        const auto source=sourceModel()->index(row,0,parent);
        if(scope_==1&&!source.data(PhraseRole::Favorite).toBool())return false;
        if(scope_>=2&&source.data(PhraseRole::Group).toString()!=group_)return false;
        return query_.isEmpty()
            || source.data(PhraseRole::Text).toString().contains(query_, Qt::CaseInsensitive)
            || source.data(PhraseRole::Remark).toString().contains(query_, Qt::CaseInsensitive)
            || source.data(PhraseRole::SearchAlias).toString().contains(query_, Qt::CaseInsensitive);
    }
private:
    int scope_=0;QString group_,query_;bool showBody_=false;
};
QListWidgetItem *MainWindow::managerSelection() const{
    if(!managerItems_||!managerProxy_)return nullptr;
    const auto ix=managerProxy_->mapToSource(managerItems_->currentIndex());
    if (managerItems_->selectionModel()->selectedRows().size() == 1) {
        const auto selected = managerProxy_->mapToSource(managerItems_->selectionModel()->selectedRows().first());
        if (selected.isValid()) return list_->item(selected.row());
    }
    return ix.isValid()&&ix.model()==list_->model()?list_->item(ix.row()):nullptr;
}
class PhraseManagerDialog final : public QDialog {
public:
    using QDialog::QDialog;
    std::function<bool()> allowClose;
    void reject() override { if(!allowClose || allowClose()) QDialog::reject(); }
};
void MainWindow::ensureManager(){
    if(manager_)return;
    auto *dialog=new PhraseManagerDialog(this,Qt::Window);manager_=dialog;dialog->allowClose=[this]{return canCloseManager();};
    manager_->setObjectName("phraseManagerWindow");
    manager_->setWindowTitle(QStringLiteral("短语管理"));
    manager_->setWindowIcon(windowIcon());
    manager_->setMinimumSize(760,480);manager_->resize(1040,680);
    manager_->setStyleSheet(StyleSheets::kApp);
    addAuxiliaryWindow(manager_);
    auto *layout=new QVBoxLayout(manager_);layout->setContentsMargins(20,18,20,18);layout->setSpacing(14);
    auto *intro=new QHBoxLayout;
    auto *headingText=new QVBoxLayout;headingText->setSpacing(3);
    auto *title=new QLabel(QStringLiteral("短语管理"),manager_);title->setObjectName("managerTitle");
    auto *subtitle=new QLabel(QStringLiteral("整理分组、编辑内容与快捷触发方式"),manager_);subtitle->setObjectName("managerSubtitle");
    headingText->addWidget(title);headingText->addWidget(subtitle);
    intro->addLayout(headingText);intro->addStretch();layout->addLayout(intro);
    auto *toolbar=new QHBoxLayout;
    auto make=[this](const QString &label,const char *name){
        auto *button=new QPushButton(label,manager_);button->setObjectName(name);button->setMinimumHeight(28);button->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);button->setAutoDefault(false);return button;
    };
    auto *add=make(QStringLiteral("新建短语"),"managerAdd");managerAdd_=add;
    auto *newGroup=make(QStringLiteral("新建分组"),"managerNewGroup");
    auto *groupMenu=make(QStringLiteral("分组操作"),"managerGroupActions");
    managerSearch_=new QLineEdit(manager_);managerSearch_->setObjectName("managerSearch");managerSearch_->setPlaceholderText(QStringLiteral("搜索短语、备注或别名"));managerSearch_->setAccessibleName(QStringLiteral("搜索短语、备注或别名"));managerSearch_->setClearButtonEnabled(true);
    toolbar->addWidget(add);toolbar->addWidget(newGroup);toolbar->addWidget(groupMenu);toolbar->addWidget(managerSearch_,1);
    auto *showBody=new QCheckBox(QStringLiteral("显示短语正文"),manager_);
    showBody->setObjectName("managerShowBody");showBody->setChecked(Settings::managerShowBody());
    showBody->setToolTip(QStringLiteral("有备注时显示备注及正文；未勾选时只显示备注。无备注始终显示正文。"));
    toolbar->addWidget(showBody);
    layout->addLayout(toolbar);
    auto *splitter=new QSplitter(Qt::Horizontal,manager_);
    auto *groupPane=new QWidget(splitter);auto *groupLayout=new QVBoxLayout(groupPane);
    groupLayout->setContentsMargins(0,0,0,0);groupLayout->setSpacing(5);
    auto *groupHeading=new QLabel(QStringLiteral("分组"),groupPane);
    groupHeading->setContentsMargins(2,3,2,3);
    groupHeading->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Minimum);
    groupLayout->addWidget(groupHeading);
    auto *groupView=new ManagerGroupView(groupPane);managerGroups_=groupView;
    managerGroups_->setObjectName("managerGroups");managerGroups_->setMinimumWidth(186);
    groupView->setDragEnabled(true);groupView->setAcceptDrops(true);groupView->setDragDropMode(QAbstractItemView::InternalMove);
    groupView->setDefaultDropAction(Qt::MoveAction);groupView->setDropIndicatorShown(false);
    groupView->setToolTip(QStringLiteral("拖动普通分组调整顺序；全部和收藏固定在顶部。"));
    groupView->canReorder=[this]{return !managerNew_&&managerDrafts_.isEmpty()&&!BatchEdit::isActive()&&!Settings::writesFrozen();};
    auto *groupModel=new ManagerGroupModel(manager_);managerGroupModel_=groupModel;
    groupModel->reorder=[this,groupView](int from,int to){
        if(!groupView->canReorder()||from<2||to<2||from>=groups_.count()+2||to>=groups_.count()+2||from==to)return false;
        const auto name=groups_.name(from-2);if(!moveGroupChecked(from-2,to-2))return false;refreshManager(true,name);return true;
    };
    managerGroups_->setModel(managerGroupModel_);groupLayout->addWidget(managerGroups_,1);
    auto *itemsPane=new QWidget(splitter);auto *itemsLayout=new QVBoxLayout(itemsPane);
    itemsLayout->setContentsMargins(0,0,0,0);itemsLayout->setSpacing(5);
    managerCount_=new QLabel(itemsPane);managerCount_->setObjectName("managerCount");
    managerCount_->setContentsMargins(4,3,2,3);
    managerCount_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Minimum);
    itemsLayout->addWidget(managerCount_);
    managerItems_=new QListView(itemsPane);managerItems_->setObjectName("managerItems");managerItems_->setMinimumWidth(200);
    itemsLayout->addWidget(managerItems_,1);
    managerProxy_=new ManagerPhraseProxy(manager_);
    managerProxy_->setShowBody(showBody->isChecked());
    connect(showBody,&QCheckBox::toggled,this,[this,showBody](bool value){
        if(Settings::writesFrozen()){QSignalBlocker guard(showBody);showBody->setChecked(Settings::managerShowBody());return;}
        const bool previous=Settings::managerShowBody();Settings::setManagerShowBody(value);
        if(!Settings::save()){Settings::setManagerShowBody(previous);QSignalBlocker guard(showBody);showBody->setChecked(previous);
            QMessageBox::warning(manager_,QStringLiteral("设置保存失败"),QStringLiteral("未能保存正文显示选项。"));return;}
        managerProxy_->setShowBody(value);
    });
    managerItems_->setModel(managerProxy_);
    for(auto *view:{managerGroups_,managerItems_}){
        view->setEditTriggers(QAbstractItemView::NoEditTriggers);view->setUniformItemSizes(true);
        view->setSelectionMode(view == managerItems_ ? QAbstractItemView::ExtendedSelection
                                                    : QAbstractItemView::SingleSelection);
        if(view==managerGroups_)view->setItemDelegate(new GroupDragPreview::Delegate(view,true));
        else view->setItemDelegate(new ManagerRowDelegate(view));
        view->setSpacing(0);view->setTextElideMode(Qt::ElideRight);view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }
    auto *details=new QWidget(splitter);
    auto *detailsPane=new QVBoxLayout(details);
    detailsPane->setContentsMargins(8,0,0,0);
    managerEditorPages_=new QStackedWidget(details);
    detailsPane->addWidget(managerEditorPages_);
    auto *empty=new QFrame(managerEditorPages_);
    empty->setObjectName("managerEditorEmpty");
    auto *emptyLayout=new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(18,18,18,18);
    emptyLayout->setSpacing(5);
    managerEmptyTitle_=new QLabel(empty);
    managerEmptyTitle_->setObjectName("managerEmptyTitle");
    managerEmptyHint_=new QLabel(empty);
    managerEmptyHint_->setObjectName("managerEmptyHint");
    for(auto *label:{managerEmptyTitle_,managerEmptyHint_}){
        label->setTextFormat(Qt::PlainText);
        label->setAlignment(Qt::AlignHCenter);
        label->setWordWrap(true);
    }
    emptyLayout->addStretch();
    emptyLayout->addWidget(managerEmptyTitle_);
    emptyLayout->addWidget(managerEmptyHint_);
    emptyLayout->addStretch();
    managerEditorPages_->addWidget(empty);

    auto *form=new QWidget(managerEditorPages_);
    managerEditor_=form;
    managerEditorPages_->addWidget(form);
    auto *detailLayout=new QVBoxLayout(form);
    detailLayout->setContentsMargins(0,0,0,0);
    detailLayout->setSpacing(6);
    auto *heading=new QHBoxLayout;
    auto *editorHeading=new QVBoxLayout;
    editorHeading->setSpacing(3);
    managerEditorTitle_=new QLabel(form);
    managerEditorTitle_->setObjectName("managerEditorTitle");
    editorHeading->addWidget(managerEditorTitle_);
    managerInfo_=new QLabel(form);
    managerInfo_->setObjectName("managerEditorInfo");
    managerInfo_->setTextFormat(Qt::PlainText);
    managerInfo_->setWordWrap(true);
    editorHeading->addWidget(managerInfo_);
    heading->addLayout(editorHeading,1);
    auto *help=make(QStringLiteral("指令帮助"),"managerHelp");
    heading->addWidget(help,0,Qt::AlignTop);
    connect(help,&QPushButton::clicked,this,[this]{showAdvancedInputHelp(manager_);});
    detailLayout->addLayout(heading);
    auto *draftStatusRow = new QHBoxLayout;
    managerDraftStatus_ = new QLabel(details);
    managerDraftStatus_->setObjectName("managerDraftStatus");
    managerDraftStatus_->setTextFormat(Qt::PlainText);
    managerDraftStatus_->setWordWrap(true);
    managerDraftStatus_->hide();
    draftStatusRow->addWidget(managerDraftStatus_, 1);
    managerRetryDraft_ = make(QStringLiteral("重试草稿保存"), "managerRetryDraft");
    managerRetryDraft_->hide();
    draftStatusRow->addWidget(managerRetryDraft_);
    connect(managerRetryDraft_, &QPushButton::clicked, this, &MainWindow::persistManagerDrafts);
    managerPreview_=createPhraseTextEdit(form);
    managerPreview_->setObjectName("managerPreview");
    managerPreview_->setPlaceholderText(QStringLiteral("输入短语正文，可包含指令"));
    auto *bodyLabel=new QLabel(QStringLiteral("短语正文"),form);
    bodyLabel->setBuddy(managerPreview_);
    detailLayout->addWidget(bodyLabel);
    detailLayout->addWidget(managerPreview_,1);

    auto *fields=new QGridLayout;
    fields->setContentsMargins(0,0,0,0);
    fields->setHorizontalSpacing(10);
    fields->setVerticalSpacing(6);
    fields->setColumnStretch(1,1);

    auto *remarkLabel=new QLabel(QStringLiteral("备注"),form);
    managerRemark_=new QPlainTextEdit(form);
    managerRemark_->setObjectName("managerRemark");
    managerRemark_->setPlaceholderText(QStringLiteral("选填，便于辨认这条短语"));
    managerRemark_->setFixedHeight(qMax(38,managerRemark_->fontMetrics().lineSpacing()*2+12));
    remarkLabel->setBuddy(managerRemark_);
    fields->addWidget(remarkLabel,0,0);
    fields->addWidget(managerRemark_,0,1,1,2);

    auto *aliasLabel=new QLabel(QStringLiteral("搜索别名"),form);
    managerAlias_=new QLineEdit(form);
    managerAlias_->setObjectName("managerSearchAlias");
    managerAlias_->setPlaceholderText(QStringLiteral("可填拼音、首字母或简称，例如：ziran; zr"));
    aliasLabel->setBuddy(managerAlias_);
    fields->addWidget(aliasLabel,1,0);
    fields->addWidget(managerAlias_,1,1,1,2);

    auto *keyLabel=new QLabel(QStringLiteral("快捷键"),form);
    managerHotkey_=new HotkeyEdit(hotkeys_,nullptr,form);
    managerHotkey_->setObjectName("managerHotkey");
    keyLabel->setBuddy(managerHotkey_);
    auto *clearKey=make(QStringLiteral("清除"),"managerClearKey");
    connect(clearKey,&QPushButton::clicked,managerHotkey_,&HotkeyEdit::clear);
    fields->addWidget(keyLabel,2,0);
    fields->addWidget(managerHotkey_,2,1);
    fields->addWidget(clearKey,2,2);
    detailLayout->addLayout(fields);
    managerRevert_=make(QStringLiteral("还原"),"managerRevert");editSelected_=make(QStringLiteral("保存"),"managerEdit");
    splitter->addWidget(groupPane);splitter->addWidget(itemsPane);splitter->addWidget(details);splitter->setSizes({190,240,480});splitter->setStretchFactor(2,1);
    layout->addWidget(splitter,1);
    layout->addLayout(draftStatusRow);
    auto *actions=new QHBoxLayout;
    favoriteSelected_=make(QStringLiteral("收藏"),"managerFavorite");
    moveSelected_=make(QStringLiteral("移动"),"managerMove");deleteSelected_=make(QStringLiteral("删除"),"managerDelete");
    auto *done=make(QStringLiteral("关闭"),"managerClose");
    for(auto *button:{favoriteSelected_,moveSelected_,deleteSelected_})actions->addWidget(button);
    actions->addStretch();actions->addWidget(managerRevert_);actions->addWidget(editSelected_);actions->addWidget(done);layout->addLayout(actions);
    connect(managerPreview_,&QPlainTextEdit::textChanged,this,&MainWindow::updateManagerDraft);
    connect(managerRemark_,&QPlainTextEdit::textChanged,this,&MainWindow::updateManagerDraft);
    connect(managerAlias_,&QLineEdit::textChanged,this,&MainWindow::updateManagerDraft);
    connect(managerHotkey_,&HotkeyEdit::hotkeyChanged,this,&MainWindow::updateManagerDraft);
    connect(managerRevert_,&QPushButton::clicked,this,&MainWindow::revertManagerEditor);
    auto *saveShortcut=new QShortcut(QKeySequence::Save,manager_);
    connect(saveShortcut,&QShortcut::activated,this,[this]{if(!managerHotkey_->hasFocus())saveManagerEditor();});
    auto busy=[this](){


        return managerNew_||BatchEdit::isActive();
    };
    auto groupIndex=[this](){return managerGroups_->currentIndex().row()-2;};
    connect(managerGroups_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &index) {
        if (managerNew_ && index.row() >= 2) {
            managerNewGroup_ = index.data().toString();
            managerInsertAfter_ = QPersistentModelIndex();
            persistManagerDrafts();
        }
        refreshManager();
    });
    connect(managerSearch_,&QLineEdit::textChanged,this,[this]{refreshManager();});
    connect(managerItems_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, &MainWindow::updatePhraseActions);
    connect(managerItems_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &MainWindow::updatePhraseActions);
    connect(add,&QPushButton::clicked,this,[this,busy,groupIndex]{
        if (busy()) return;
        const int i=groupIndex();openManagerAdd(i>=0?groups_.name(i):groups_.currentName());
    });
    auto edit=[this,busy]{if(!busy()&&managerSelection())managerPreview_->setFocus();};
    connect(editSelected_,&QPushButton::clicked,this,&MainWindow::saveManagerEditor);
    connect(managerItems_,&QListView::clicked,this,&MainWindow::selectManagerExisting);
    connect(managerItems_,&QListView::activated,this,&MainWindow::selectManagerExisting);
    connect(managerItems_,&QListView::doubleClicked,this,[edit](const QModelIndex&){edit();});
    auto *focusSearch=new QShortcut(QKeySequence::Find,manager_);
    focusSearch->setContext(Qt::WindowShortcut);
    connect(focusSearch,&QShortcut::activated,this,[this]{managerSearch_->setFocus();managerSearch_->selectAll();});
    auto *editKey=new QShortcut(QKeySequence(Qt::Key_F2),managerItems_);
    editKey->setContext(Qt::WidgetShortcut);connect(editKey,&QShortcut::activated,this,edit);
    auto *searchDown=new QShortcut(QKeySequence(Qt::Key_Down),managerSearch_);
    searchDown->setContext(Qt::WidgetShortcut);
    connect(searchDown,&QShortcut::activated,this,[this]{
        if(managerProxy_->rowCount()>0){managerItems_->setCurrentIndex(managerProxy_->index(0,0));managerItems_->setFocus();}
    });
    connect(newGroup,&QPushButton::clicked,this,[this]{if(!BatchEdit::isActive())createGroup(-1);});
    connect(groupMenu,&QPushButton::clicked,this,[this,busy,groupIndex,groupMenu]{
        if (busy()) return;
        const int index=groupIndex();
        QMenu menu(manager_);auto *rename=menu.addAction(QStringLiteral("修改分组"));
        auto *batchAdd=menu.addAction(QStringLiteral("批量添加短语"));auto *batchEdit=menu.addAction(QStringLiteral("批量编辑短语"));
        auto *importAssets=menu.addAction(QStringLiteral("全库导入 XLSX / JSON"));
        auto *exportAssets=menu.addAction(QStringLiteral("全库导出 XLSX / JSON"));
        importAssets->setEnabled(managerDrafts_.isEmpty()&&!Settings::writesFrozen());
        exportAssets->setEnabled(managerDrafts_.isEmpty());
        auto *up=menu.addAction(QStringLiteral("分组上移"));auto *down=menu.addAction(QStringLiteral("分组下移"));auto *del=menu.addAction(QStringLiteral("删除分组"));
        for(auto *a:{rename,batchAdd,batchEdit,up,down,del})a->setEnabled(index>=0&&index<groups_.count());
        up->setEnabled(index>0);down->setEnabled(index>=0&&index+1<groups_.count());del->setEnabled(index>=0&&groups_.count()>1);
        auto *chosen=menu.exec(groupMenu->mapToGlobal(QPoint(0,groupMenu->height())));
        if(!chosen)return;
        if(chosen==rename)editGroup(index);else if(chosen==batchAdd)BatchEdit::startAdd(this,index,manager_);else if(chosen==batchEdit)BatchEdit::start(this,index,manager_);
        else if(chosen==importAssets)importPhraseAssets();else if(chosen==exportAssets)exportPhraseAssets();
        else if(chosen==up)moveGroupChecked(index,index-1);else if(chosen==down)moveGroupChecked(index,index+1);else if(chosen==del)deleteGroup(index);
        refreshManager(true);
    });
    connect(favoriteSelected_,&QPushButton::clicked,this,[this,busy]{
        if (busy()) return;
        if(auto *item=managerSelection()){item->setData(PhraseRole::Favorite,!item->data(PhraseRole::Favorite).toBool());commitPhraseChanges();}
    });
    connect(moveSelected_, &QPushButton::clicked, this, &MainWindow::moveManagerSelection);
    connect(deleteSelected_,&QPushButton::clicked,this,[this,busy]{
        if (busy()) return;
        auto *item = managerSelection();
        if (!item) return;
        if(QMessageBox::question(manager_,QStringLiteral("删除短语"),QStringLiteral("确定删除选中的短语？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        discardPhrase(item);commitPhraseChanges();
    });
    connect(done,&QPushButton::clicked,manager_,&QDialog::reject);
    connect(manager_,&QDialog::finished,this,[this]{setPhraseManagement(false);});
}
void MainWindow::refreshManager(bool rebuildGroups,const QString &preferredGroup){
    if(!manager_||!managingPhrases_)return;
    const QPersistentModelIndex selection(managerProxy_->mapToSource(managerItems_->currentIndex()));
    if(rebuildGroups||managerGroupModel_->rowCount()!=groups_.count()+2){
        const int oldRow=managerGroups_->currentIndex().row();
        const QString oldName=!preferredGroup.isEmpty()?preferredGroup:(oldRow>=2?managerGroups_->currentIndex().data().toString():QString());
        const QSignalBlocker blocker(managerGroups_->selectionModel());
        QStringList names{QStringLiteral("全部"),QStringLiteral("收藏")};
        int row=oldRow>=0&&oldRow<2?oldRow:groups_.currentIndex()+2;
        for(int i=0;i<groups_.count();++i){names<<groups_.name(i);if(!oldName.isEmpty()&&groups_.name(i)==oldName)row=i+2;}
        managerGroupModel_->setStringList(names);
        managerGroups_->setCurrentIndex(managerGroupModel_->index(qBound(0,row,names.size()-1),0));
    }
    const int scope=managerGroups_->currentIndex().row();
    const QSignalBlocker blocker(managerItems_->selectionModel());
    managerProxy_->setScope(scope,scope>=2?groups_.name(scope-2):QString(),managerSearch_->text());
    QModelIndex current=managerProxy_->mapFromSource(selection);
    if(!current.isValid()&&managerProxy_->rowCount()>0)current=managerProxy_->index(0,0);
    managerItems_->setCurrentIndex(current);
    managerCount_->setText(QStringLiteral("短语（%1）").arg(managerProxy_->rowCount()));
    updatePhraseActions();
}
void MainWindow::setPhraseManagement(bool enabled){
    if(enabled)cancelPendingQuickOutput();
    if(enabled&&vaultMode_)return;
    if(managingPhrases_==enabled){if(enabled)bringEditorForward();return;}
    if(!enabled&&manager_&&manager_->isVisible()&&!canCloseManager()){const QSignalBlocker guard(manageButton_);manageButton_->setChecked(true);return;}
    managingPhrases_=enabled;
    const QSignalBlocker guard(manageButton_);manageButton_->setChecked(enabled);
    if(enabled){
        if(searchMode_)leaveSearchMode(false);
        BrowseHook::stop();hotkeys_.setPhraseHotkeysRegistered(false);
        groupPanel_->hide();
        ensureManager();managerProxy_->setSourceModel(list_->model());
        if(!managerDraftsRestored_){
            restoreManagerDrafts();
            if(managerNew_)loadManagerEditor();
        }
        refreshManager(true);
        restoreMainAfterManager_ = isVisible();
        hide();
        bringEditorForward();
        managerSearch_->setFocus();
    }else{
        if(manager_){manager_->hide();managerLoading_=true;managerProxy_->setSourceModel(nullptr);managerEditorIndex_=QPersistentModelIndex();managerSearch_->clear();managerLoading_=false;}
        if(!vaultMode_)hotkeys_.setPhraseHotkeysRegistered(true);
        if (restoreMainAfterManager_) {
            restoreMainAfterManager_ = false;
            if (!vaultMode_) showWithoutActivating();
        }
        if(isVisible()&&!vaultMode_){BrowseHook::start();groupPanel_->applyAlwaysVisible();}
    }
}
// Drafts are separate from the canonical phrase store. A failed write never changes
// the saved phrase, and recovery requires an exact match against the original item.
void MainWindow::persistManagerDrafts(){
    QJsonArray records=managerUnmatchedDrafts_;
    for(const auto &draft:managerDrafts_){
        if(!draft.index.isValid())continue;
        auto *item=list_->item(draft.index.row());
        if(!item)continue;
        QJsonObject o;
        o["row"]=draft.index.row();
        o["original_text"]=PhraseItem::text(item);
        o["original_group"]=PhraseItem::group(item);
        o["original_remark"]=PhraseItem::remark(item);
        o["original_alias"]=PhraseItem::searchAlias(item);
        o["original_hotkey"]=PhraseItem::hotkey(item);
        o["text"]=draft.text;o["remark"]=draft.remark;
        o["alias"]=draft.alias;o["hotkey"]=draft.hotkey;
        records.append(o);
    }
    // Keep a new phrase draft as well; it has no stable source-model index yet.
    if(managerNew_&&managerPreview_){
        QJsonObject o;o["new"]=true;o["group"]=managerNewGroup_;
        o["text"]=managerPreview_->toPlainText();o["remark"]=managerRemark_->toPlainText();
        o["alias"]=managerAlias_->text();o["hotkey"]=managerHotkey_->hotkey();
        if(!o.value("text").toString().isEmpty()||!o.value("remark").toString().isEmpty()
           ||!o.value("alias").toString().isEmpty()||!o.value("hotkey").toString().isEmpty())
            records.append(o);
    }
    const QString path=QDir(Paths::dataDir()).filePath("phrase-drafts.json");
    const bool saved = DataFile::writeJson(path, QJsonDocument(records));
    if (!saved) qWarning("Unable to persist phrase manager drafts");
    managerDraftStatus_->setText(saved
        ? QString()
        : QStringLiteral("草稿未写入磁盘。关闭应用前，请检查数据目录并重试。"));
    managerDraftStatus_->setVisible(!saved);
    managerRetryDraft_->setVisible(!saved);
}
void MainWindow::restoreManagerDrafts(){
    managerDraftsRestored_=true;
    const QString path=QDir(Paths::dataDir()).filePath("phrase-drafts.json");
    if(!QFile::exists(path))return;
    QJsonArray records;
    if(!DataFile::readArray(path,records))return;
    for(const auto &v:records){
        if(!v.isObject())continue;
        const QJsonObject o=v.toObject();
        if(o.value("new").toBool()){
            // Keep new-phrase drafts recoverable without automatically saving them.
            if(!managerNew_&&groups_.contains(o.value("group").toString())){
                managerNew_=true;managerNewGroup_=o.value("group").toString();
                managerRecoveredNewDraft_=o;
            }else managerUnmatchedDrafts_.append(o);
            continue;
        }
        const int row=o.value("row").toInt(-1);
        auto *item=row>=0&&row<list_->count()?list_->item(row):nullptr;
        if(!item||PhraseItem::text(item)!=o.value("original_text").toString()
           ||PhraseItem::group(item)!=o.value("original_group").toString()
           ||PhraseItem::remark(item)!=o.value("original_remark").toString()
           ||PhraseItem::searchAlias(item)!=o.value("original_alias").toString()
           ||PhraseItem::hotkey(item)!=o.value("original_hotkey").toString()){
            managerUnmatchedDrafts_.append(o);
            continue;
        }
        managerDrafts_.append({QPersistentModelIndex(list_->model()->index(row,0)),
            o.value("text").toString(),o.value("remark").toString(),
            o.value("alias").toString(),o.value("hotkey").toString()});
    }
}
void MainWindow::updateManagerDraft(){
    if(managerLoading_||!managingPhrases_)return;
    if(!managerNew_&&managerEditorIndex_.isValid()){
        auto *item=list_->item(managerEditorIndex_.row());
        if(!item)return;
        const auto text=managerPreview_->toPlainText(), remark=managerRemark_->toPlainText();
        const auto alias=managerAlias_->text(), key=managerHotkey_->hotkey();
        for(int i=managerDrafts_.size()-1;i>=0;--i)
            if(!managerDrafts_[i].index.isValid()||managerDrafts_[i].index==managerEditorIndex_)managerDrafts_.removeAt(i);
        if(text!=PhraseItem::text(item)||remark!=PhraseItem::remark(item)
           ||alias!=PhraseItem::searchAlias(item)||key!=PhraseItem::hotkey(item))
            managerDrafts_.append({managerEditorIndex_,text,remark,alias,key});
    }
    persistManagerDrafts();
    updatePhraseActions();
}
void MainWindow::loadManagerEditor(){
    managerLoading_=true;
    auto *item=managerEditorIndex_.isValid()?list_->item(managerEditorIndex_.row()):nullptr;
    QString text=item?PhraseItem::text(item):QString(),remark=item?PhraseItem::remark(item):QString();
    QString alias=item?PhraseItem::searchAlias(item):QString(),key=item?PhraseItem::hotkey(item):QString();
    if(item)for(const auto &draft:managerDrafts_)if(draft.index==managerEditorIndex_){
        text=draft.text;remark=draft.remark;alias=draft.alias;key=draft.hotkey;break;
    }
    if(managerNew_&&!managerRecoveredNewDraft_.isEmpty()){
        text=managerRecoveredNewDraft_.value("text").toString();
        remark=managerRecoveredNewDraft_.value("remark").toString();
        alias=managerRecoveredNewDraft_.value("alias").toString();
        key=managerRecoveredNewDraft_.value("hotkey").toString();
        managerRecoveredNewDraft_=QJsonObject();
    }
    managerPreview_->setPlainText(text);managerRemark_->setPlainText(remark);managerAlias_->setText(alias);
    managerHotkey_->setEnhancedMode(GlobalHotkey::enhancedMode());managerHotkey_->setHotkey(key);
    managerLoading_=false;
}
QList<QListWidgetItem *> MainWindow::managerSelectedPhrases() const {
    QList<QListWidgetItem *> items;
    for (const QModelIndex &selected : managerItems_->selectionModel()->selectedRows()) {
        const QModelIndex source = managerProxy_->mapToSource(selected);
        if (source.isValid()) items.append(list_->item(source.row()));
    }
    return items;
}

void MainWindow::moveManagerSelection() {
    if (managerNew_ || !managerDrafts_.isEmpty() || BatchEdit::isActive()) return;
    const auto selected = managerSelectedPhrases();
    if (selected.isEmpty()) return;

    QStringList targets;
    for (int i = 0; i < groups_.count(); ++i) {
        const QString group = groups_.name(i);
        if (std::any_of(selected.cbegin(), selected.cend(), [&group](const auto *item) {
                return PhraseItem::group(item) != group;
            })) targets.append(group);
    }
    if (targets.isEmpty()) return;
    bool accepted = false;
    const QString target = QInputDialog::getItem(
        manager_, QStringLiteral("移动 %1 条短语").arg(selected.size()),
        QStringLiteral("目标分组"), targets, 0, false, &accepted);
    if (!accepted || !groups_.contains(target)) return;

    struct Entry { QListWidgetItem *item; int row; QString group; };
    QList<Entry> moves;
    for (auto *item : selected) {
        const QString group = PhraseItem::group(item);
        if (group != target) moves.append({item, list_->row(item), group});
    }
    std::sort(moves.begin(), moves.end(), [](const Entry &left, const Entry &right) {
        return left.row < right.row;
    });
    {
        const QSignalBlocker selectionSignals(managerItems_->selectionModel());
        for (auto it = moves.crbegin(); it != moves.crend(); ++it) list_->takeItem(it->row);
        int insertion = rowAfterGroup(target);
        for (const Entry &entry : moves) {
            PhraseItem::setGroup(entry.item, target);
            list_->insertItem(insertion++, entry.item);
        }
        if (!PhraseStore::save(*list_, groups_)) {
            for (const Entry &entry : moves) list_->takeItem(list_->row(entry.item));
            for (const Entry &entry : moves) {
                PhraseItem::setGroup(entry.item, entry.group);
                list_->insertItem(entry.row, entry.item);
            }
            refreshManager();
            QMessageBox::warning(manager_, QStringLiteral("移动失败"),
                                 QStringLiteral("短语库未能写入磁盘，分组未更改。请检查数据目录后重试。"));
            return;
        }
    }
    commitPhraseChanges(true);
    refreshManager(true, target);
}

void MainWindow::updatePhraseActions(){
    if(!manager_||!managingPhrases_||managerLoading_)return;
    const QModelIndexList selectedRows = managerItems_->selectionModel()->selectedRows();
    const int selectedCount = selectedRows.size();
    const QPersistentModelIndex selected(selectedCount == 1 ? managerProxy_->mapToSource(selectedRows.first()) : QModelIndex());
    if(!managerNew_&&selected!=managerEditorIndex_){managerEditorIndex_=selected;loadManagerEditor();}
    const auto *item = !managerNew_ && selected.isValid() ? list_->item(selected.row()) : nullptr;
    bool dirty=managerNew_;
    for(const auto &draft:managerDrafts_)if(draft.index.isValid()&&draft.index==managerEditorIndex_){dirty=true;break;}
    const bool editing=item||managerNew_;
    if(!editing&&!managerPreview_->toPlainText().isEmpty())loadManagerEditor();
    managerEditor_->setEnabled(editing);
    managerEditorPages_->setCurrentIndex(editing?1:0);
    editSelected_->setEnabled(editing&&dirty&&!managerPreview_->toPlainText().isEmpty());
    managerRevert_->setEnabled(editing&&dirty);
    manager_->findChild<QPushButton*>("managerNewGroup")->setEnabled(!BatchEdit::isActive());
    int draftCount=0;for(const auto &draft:managerDrafts_)if(draft.index.isValid())++draftCount;
    const bool hasDrafts=draftCount>0;
    const QString selectionLabel = selectedCount > 1 ? QStringLiteral(" · 已选 %1 条").arg(selectedCount) : QString();
    managerCount_->setText(QStringLiteral("短语（%1）%2%3").arg(managerProxy_->rowCount())
                           .arg(selectionLabel, draftCount ? QStringLiteral(" · %1 待保存").arg(draftCount) : QString()));
    manager_->findChild<QPushButton*>("managerGroupActions")->setEnabled(!managerNew_&&!hasDrafts);
    managerAdd_->setEnabled(!managerNew_);
    favoriteSelected_->setEnabled(item && !dirty);
    deleteSelected_->setEnabled(item && !dirty);
    moveSelected_->setEnabled(!managerNew_ && selectedCount > 0 && !hasDrafts && groups_.count() > 1);
    moveSelected_->setText(selectedCount > 1 ? QStringLiteral("移动 %1 条").arg(selectedCount) : QStringLiteral("移动"));
    favoriteSelected_->setText(item&&item->data(PhraseRole::Favorite).toBool()?QStringLiteral("取消收藏"):QStringLiteral("收藏"));
    if(editing){
        managerEditorTitle_->setText(managerNew_?QStringLiteral("新建短语"):QStringLiteral("编辑短语"));
        managerInfo_->setText(managerNew_
            ? QStringLiteral("保存到：%1 · 可在左侧更换分组").arg(managerNewGroup_)
            : QStringLiteral("分组：%1%2").arg(PhraseItem::group(item),dirty?QStringLiteral(" · 未保存"):QString()));
    }else{
        QString title=QStringLiteral("选择一条短语");
        QString hint=QStringLiteral("从中间列表选择短语即可编辑。");
        if(selectedCount>1){
            title=QStringLiteral("已选中 %1 条短语").arg(selectedCount);
            hint=QStringLiteral("可批量移动；如需编辑正文，请只选一条。");
        }else if(managerProxy_->rowCount()==0){
            if(!managerSearch_->text().trimmed().isEmpty()){
                title=QStringLiteral("没有匹配的短语");
                hint=QStringLiteral("试试其他关键词，或清空搜索。");
            }else if(managerGroups_->currentIndex().row()==1){
                title=QStringLiteral("还没有收藏的短语");
                hint=QStringLiteral("切回「全部」或某个分组，选中短语后点「收藏」。");
            }else{
                title=QStringLiteral("这里还没有短语");
                hint=QStringLiteral("点左上角「新建短语」，添加第一条。");
            }
        }
        managerEmptyTitle_->setText(title);
        managerEmptyHint_->setText(hint);
    }
}
void MainWindow::selectManagerExisting(const QModelIndex &index){
    if(!managerNew_||managerSwitchingNew_||managerLoading_||!index.isValid())return;
    const QPersistentModelIndex target(managerProxy_->mapToSource(index));
    if(!target.isValid())return;
    managerSwitchingNew_=true;
    const bool dirty=!managerPreview_->toPlainText().isEmpty()||!managerRemark_->toPlainText().isEmpty()
        ||!managerAlias_->text().isEmpty()||!managerHotkey_->hotkey().isEmpty();
    auto choice=QMessageBox::Discard;
    if(dirty){
        QMessageBox prompt(QMessageBox::Question,QStringLiteral("未保存的新建短语"),
            QStringLiteral("切换到已有短语前，是否保存当前新建内容？"),
            QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,manager_);
        prompt.setDefaultButton(QMessageBox::Cancel);
        prompt.button(QMessageBox::Save)->setEnabled(editSelected_->isEnabled()&&!Settings::writesFrozen());
        prompt.button(QMessageBox::Discard)->setText(QStringLiteral("不保存"));
        choice=static_cast<QMessageBox::StandardButton>(prompt.exec());
    }
    if(choice==QMessageBox::Save)saveManagerEditor();
    else if(choice==QMessageBox::Discard){
        managerNew_=false;managerInsertAfter_=QPersistentModelIndex();managerEditorIndex_=QPersistentModelIndex();
        persistManagerDrafts();
    }
    if(!managerNew_&&target.isValid()){
        const auto ix=managerProxy_->mapFromSource(target);
        if(ix.isValid()){
            QSignalBlocker guard(managerItems_->selectionModel());
            managerItems_->selectionModel()->setCurrentIndex(ix,QItemSelectionModel::ClearAndSelect);
            managerEditorIndex_=target;loadManagerEditor();
        }
    }else if(managerNew_){
        // No existing item should appear selected while its editor is not open.
        QSignalBlocker guard(managerItems_->selectionModel());
        managerItems_->selectionModel()->clearSelection();
        managerItems_->selectionModel()->clearCurrentIndex();
    }
    managerSwitchingNew_=false;updatePhraseActions();
}
void MainWindow::saveManagerEditor(){
    if(!managingPhrases_||!editSelected_->isEnabled())return;
    const auto text=managerPreview_->toPlainText(),remark=managerRemark_->toPlainText();
    const auto alias=managerAlias_->text(),key=managerHotkey_->hotkey();
    if(text.isEmpty())return;
    auto *item=managerNew_?nullptr:managerSelection();
    if(!managerNew_&&!item)return;
    const auto *own=item?hotkeys_.phraseHotkeyAt(list_->row(item)):nullptr;
    if(!key.isEmpty()&&(!item||key!=PhraseItem::hotkey(item))&&!validateHotkey(key,GlobalHotkey::enhancedMode(),false,hotkeys_,managerHotkey_,own,(item?hotkeys_.uses({own}):hotkeys_.uses({}))))return;
    const bool creating=managerNew_;
    const auto oldText=item?PhraseItem::text(item):QString(),oldRemark=item?PhraseItem::remark(item):QString();
    const auto oldAlias=item?PhraseItem::searchAlias(item):QString(),oldKey=item?PhraseItem::hotkey(item):QString();
    if(creating){
        if(!groups_.contains(managerNewGroup_))return;
        item=PhraseItem::create(text,remark,managerNewGroup_,key);
        PhraseItem::setSearchAlias(item,alias);
        const int row=managerInsertAfter_.isValid()?managerInsertAfter_.row()+1:rowAfterGroup(managerNewGroup_);
        list_->insertItem(row,item);
    }else{
        PhraseItem::setText(item,text);PhraseItem::setRemark(item,remark);
        PhraseItem::setSearchAlias(item,alias);PhraseItem::setHotkey(item,key);PhraseItem::refreshDisplay(item);
    }
    if(!PhraseStore::save(*list_,groups_)){
        if(creating)delete item;
        else{
            PhraseItem::setText(item,oldText);PhraseItem::setRemark(item,oldRemark);
            PhraseItem::setSearchAlias(item,oldAlias);PhraseItem::setHotkey(item,oldKey);PhraseItem::refreshDisplay(item);
        }
        updatePhraseActions();
        QMessageBox::warning(manager_,QStringLiteral("保存失败"),QStringLiteral("短语库未能写入磁盘，修改仍保留在编辑区。请检查文件权限或磁盘空间后重试。"));
        return;
    }
    if(creating){managerNew_=false;managerInsertAfter_=QPersistentModelIndex();}
    else for(int i=managerDrafts_.size()-1;i>=0;--i)if(managerDrafts_[i].index==managerEditorIndex_)managerDrafts_.removeAt(i);
    const QPersistentModelIndex saved(list_->model()->index(list_->row(item),0));
    persistManagerDrafts();
    commitPhraseChanges(true);
    if(!managerProxy_->mapFromSource(saved).isValid()){managerSearch_->clear();managerGroups_->setCurrentIndex(managerGroupModel_->index(0,0));}
    managerItems_->setCurrentIndex(managerProxy_->mapFromSource(saved));managerEditorIndex_=saved;loadManagerEditor();updatePhraseActions();
}
void MainWindow::revertManagerEditor(){
    if(managerNew_){managerNew_=false;managerInsertAfter_=QPersistentModelIndex();managerEditorIndex_=QPersistentModelIndex();}
    else for(int i=managerDrafts_.size()-1;i>=0;--i)if(managerDrafts_[i].index==managerEditorIndex_)managerDrafts_.removeAt(i);
    managerEditorIndex_=QPersistentModelIndex(managerProxy_->mapToSource(managerItems_->currentIndex()));
    persistManagerDrafts();
    loadManagerEditor();updatePhraseActions();
}
bool MainWindow::canCloseManager(){
    bool dirty=managerNew_&&(!managerPreview_->toPlainText().isEmpty()||!managerRemark_->toPlainText().isEmpty()
                              ||!managerAlias_->text().isEmpty()||!managerHotkey_->hotkey().isEmpty());
    for(const auto &draft:managerDrafts_)if(draft.index.isValid()){dirty=true;break;}
    if(dirty&&QMessageBox::question(manager_,QStringLiteral("未保存的修改"),QStringLiteral("关闭并放弃尚未保存的修改？"),QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Discard)return false;
    managerNew_=false;managerDrafts_.clear();managerInsertAfter_=QPersistentModelIndex();managerEditorIndex_=QPersistentModelIndex();
    persistManagerDrafts();return true;
}
void MainWindow::openManagerEdit(QListWidgetItem *item){
    if(!item||vaultMode_)return;
    setPhraseManagement(true);
    if(!managingPhrases_||managerNew_)return;
    managerSearch_->clear();managerGroups_->setCurrentIndex(managerGroupModel_->index(0,0));
    managerItems_->setCurrentIndex(managerProxy_->mapFromSource(list_->model()->index(list_->row(item),0)));
    updatePhraseActions();managerPreview_->setFocus();
}
void MainWindow::openManagerAdd(const QString &group,int after){
    if(vaultMode_)return;
    setPhraseManagement(true);if(!managingPhrases_||managerNew_)return;
    managerNew_=true;managerNewGroup_=group;
    {QSignalBlocker guard(managerItems_->selectionModel());managerItems_->selectionModel()->clearSelection();managerItems_->selectionModel()->clearCurrentIndex();}
    managerInsertAfter_=after>=0?QPersistentModelIndex(list_->model()->index(after,0)):QPersistentModelIndex();
    managerEditorIndex_=QPersistentModelIndex();loadManagerEditor();updatePhraseActions();managerPreview_->setFocus();
}
void MainWindow::buildQuickLayout() {
    auto *root=new QVBoxLayout(this);
    root->setContentsMargins(14,12,14,14);root->setSpacing(10);
    auto *tabs=new QHBoxLayout;tabs->setSpacing(5);
    for(auto *button:{phraseButton_,vaultButton_}){
        button->setMinimumHeight(28);
        button->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);
        tabs->addWidget(button);
    }
    tabs->addStretch();
    phraseButton_->setAccessibleName(QStringLiteral("短语库页面"));
    vaultButton_->setAccessibleName(QStringLiteral("密码箱页面"));
    root->addLayout(tabs);
    phraseSurface_=new QWidget(this);
    phraseSurface_->setObjectName("quickPhraseSurface");
    auto *body=new QVBoxLayout(phraseSurface_);
    body->setContentsMargins(10,10,10,10);body->setSpacing(8);
    auto *toolbar=new QHBoxLayout;toolbar->setSpacing(5);
    search_->setMinimumWidth(200);search_->setMinimumHeight(32);
    toolbar->addWidget(search_,1);
    for (auto *button : {addButton_, frequentButton_}) {
        button->setMinimumHeight(30);
        button->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Preferred);
    }
    toolbar->addWidget(addButton_);
    toolbar->addWidget(frequentButton_);
    body->addLayout(toolbar);
    groupTabs_->setMinimumHeight(28);groupTabs_->setMinimumWidth(0);
    groupTabs_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    body->addWidget(groupTabs_);
    groupButton_->setToolTip(QStringLiteral("管理分组、全库 XLSX / JSON 导入导出"));
    groupButton_->setMinimumSize(88,28);groupButton_->setMaximumWidth(132);groupButton_->setAccessibleName(QStringLiteral("分组管理"));
    groupButton_->setToolTip(QStringLiteral("打开或收起分组侧栏、新建或修改分组、批量整理短语"));
    list_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    auto *guide=new QWidget(phraseSurface_);
    auto *guideLayout=new QVBoxLayout(guide);
    guideLayout->setContentsMargins(4,3,4,3);guideLayout->setSpacing(5);
    phraseGuide_=new QLabel(guide);
    phraseGuide_->setObjectName("phraseGuide");
    phraseGuide_->setTextFormat(Qt::PlainText);
    phraseGuide_->setWordWrap(true);
    phraseGuide_->setStyleSheet("QLabel{color:#546579;}");
    phraseGuideAction_=new QPushButton(guide);
    phraseGuideAction_->setObjectName("phraseGuideAction");
    phraseGuideAction_->setFocusPolicy(Qt::NoFocus);
    phraseGuideAction_->setStyleSheet("QPushButton{background:#1768b0;border-color:#1768b0;color:white;font-weight:600;}QPushButton:hover{background:#125991;}");
    guideLayout->addWidget(phraseGuide_);
    auto *guideButtons=new QHBoxLayout;
    guideButtons->addWidget(phraseGuideAction_);guideButtons->addStretch();
    guideLayout->addLayout(guideButtons);
    body->addWidget(guide);
    connect(phraseGuideAction_,&QPushButton::clicked,this,[this]{
        const QString action=phraseGuideAction_->property("guideAction").toString();
        if(action=="clear")search_->clear();
        else if(action=="all")setPhraseScope(1);
        else if(action=="add")openManagerAdd(groups_.currentName());
    });
    list_->setMinimumSize(0,80);body->addWidget(list_,1);
    updatePhraseGuide();
    auto *utility=new QHBoxLayout;utility->setSpacing(5);utility->addWidget(groupButton_);utility->addStretch();
    manageButton_->setMinimumHeight(30);manageButton_->setMinimumWidth(54);
    utility->addWidget(manageButton_);
    for(auto *button:{pinButton_,settingsButton_}){
        button->setMinimumSize(28,30);button->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Preferred);utility->addWidget(button);
    }
    body->addLayout(utility);


    root->addWidget(phraseSurface_,1);
    vaultScroll_=new QScrollArea(this);
    vaultScroll_->setFrameShape(QFrame::NoFrame);
    vaultScroll_->setWidgetResizable(true);
    vaultScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    root->addWidget(vaultScroll_,1);
    vaultScroll_->hide();
}

void MainWindow::applySize() {
    if(managerRemark_)managerRemark_->setFixedHeight(qMax(38,managerRemark_->fontMetrics().lineSpacing()*2+12));
    const int w=qMax(420,Settings::mainWidth());
    const int h=qMax(340,Settings::mainHeight());
    if(!phraseSurface_)return;
    const QSize phraseMinimum=phraseSurface_->minimumSizeHint();
    layout()->activate();
    const QSize required=layout()->minimumSize().expandedTo(phraseMinimum+QSize(28,64));
    const QSize desired(qMax(w,required.width()),qMax(h,required.height()));
    if(size()!=desired||minimumSize()!=desired||maximumSize()!=desired)setFixedSize(desired);
    groupPanel_->refreshButtonText();
    groupButton_->setText(QStringLiteral("分组管理"));
}

void MainWindow::applyScrollStep() {
    list_->verticalScrollBar()->setSingleStep(Settings::scrollStep());
}

void MainWindow::reapplyPhraseLayout() {
    const int index = groups_.currentIndex();
    list_->applyLayout(groups_.itemHeight(index), groups_.columns(index));
}

void MainWindow::applyAlwaysOnTop() {
    // Native Z-order changes do not hide the window, recreate its handle or steal focus.
    WindowStyle::setTopmost(winId(),Settings::alwaysOnTop());
    if(isVisible()&&!vaultMode_&&!managingPhrases_)groupPanel_->applyAlwaysVisible();
}

void MainWindow::syncGroupTabs(){
    if(!groupTabs_)return;
    const QSignalBlocker blocker(groupTabs_);
    while(groupTabs_->count())groupTabs_->removeTab(groupTabs_->count()-1);
    groupTabs_->addTab(QStringLiteral("全部"));
    groupTabs_->addTab(QStringLiteral("收藏"));
    for(int i=0;i<groups_.count();++i){
        const QString name=groups_.name(i);
        groupTabs_->addTab(QString(name).replace('&',"&&"));
        groupTabs_->setTabToolTip(i+2,name);
    }
    groupTabs_->setCurrentIndex(phraseScope_==1?0:phraseScope_==2?1:groups_.currentIndex()+2);
}
bool MainWindow::moveGroupChecked(int from,int to){
    if(Settings::writesFrozen()||from<0||to<0||from>=groups_.count()||to>=groups_.count()||from==to)return false;
    auto ordered=PhraseStore::toJson(*list_,groups_);
    const auto value=ordered.takeAt(from);ordered.insert(to,value);
    // Commit the proposed order before publishing it to either navigation view.
    if(!DataFile::writeJson(Paths::phrasesFile(),QJsonDocument(PhraseStore::fileContent(ordered)))){
        QMessageBox::warning(managingPhrases_&&manager_?static_cast<QWidget*>(manager_):this,
            QStringLiteral("分组排序失败"),QStringLiteral("短语库未能保存，已保留原分组顺序。请检查数据目录后重试。"));
        return false;
    }
    checkedGroupMove_=true;groups_.move(from,to);checkedGroupMove_=false;
    return true;
}
void MainWindow::selectGroupNavigationRow(int row){
    if(row==0)setPhraseScope(1);
    else if(row==1)setPhraseScope(2);
    else if(row>=2&&row-2<groups_.count()){
        if(groups_.currentIndex()==row-2)setPhraseScope(0);else groups_.setCurrentIndex(row-2);
    }
}
void MainWindow::setSidebarNavigationVisible(bool visible){
    if(groupTabs_)groupTabs_->setVisible(!visible);
}
void MainWindow::setPhraseScope(int scope){
    quickSearchMode_=false; // 用户手动切换“全部/收藏/分组”时，退出临时的全库搜索范围
    phraseScope_=scope;
    if(groupTabs_){
        const QSignalBlocker blocker(groupTabs_);
        groupTabs_->setCurrentIndex(scope==1?0:scope==2?1:groups_.currentIndex()+2);
    }
    if(groupPanel_)groupPanel_->syncSelection();
    list_->setDragEnabled(scope==0);
    refreshFilter();list_->selectFirstVisible();
}
void MainWindow::refreshFilter() {
    const QString scope=quickSearchMode_||phraseScope_==1?QStringLiteral("搜索全部短语"):
        phraseScope_==2?QStringLiteral("搜索收藏"):QStringLiteral("搜索「%1」").arg(groups_.currentName());
    search_->setPlaceholderText(scope);
    search_->setAccessibleName(scope);
    search_->setToolTip(scope);
    list_->applyFilter(groups_.currentName(), search_->text(), quickSearchMode_ || phraseScope_ != 0,
                       !quickSearchMode_ && phraseScope_ == 2);
    if(list_->currentItem()&&list_->currentItem()->isHidden())list_->selectFirstVisible();
    if(managingPhrases_)refreshManager();
    updatePhraseGuide();
}

void MainWindow::updatePhraseGuide(){
    if(!phraseGuide_||!phraseGuideAction_)return;
    auto *panel=phraseGuide_->parentWidget();
    const bool empty=list_->visibleItems().isEmpty();
    const bool tutorial=list_->count()==1&&
        PhraseItem::text(list_->item(0))==QStringLiteral("点一下短语，就会输入到光标处~");
    QString message,action,label;
    if(empty&&!search_->text().trimmed().isEmpty()){
        message=QStringLiteral("当前范围没有匹配的短语。试试更短的关键词，或切换到「全部」。");
        action="clear";label=QStringLiteral("清空搜索");
    }else if(empty&&phraseScope_==2){
        message=QStringLiteral("还没有收藏。右键短语即可收藏，常用内容更容易找到。");
        action="all";label=QStringLiteral("查看全部");
    }else if(empty){
        message=QStringLiteral("这里还没有短语。先新建一条，或通过分组操作批量导入。");
        action="add";label=QStringLiteral("新建短语");
    }else if(tutorial&&search_->text().trimmed().isEmpty()){
        message=QStringLiteral("开始使用：新建自己的短语 → 在其他应用定位光标 → 按 %1 搜索并回车插入。").arg(Settings::hotkey());
        action="add";label=QStringLiteral("新建第一条短语");
    }
    phraseGuide_->setText(message);
    phraseGuideAction_->setText(label);
    phraseGuideAction_->setProperty("guideAction",action);
    panel->setVisible(!message.isEmpty());
}

void MainWindow::commitPhraseChanges(bool alreadySaved) {
    phraseStatsTimer_->stop();
    if(!alreadySaved)PhraseStore::save(*list_, groups_);
    hotkeys_.rebuildPhraseHotkeys(*list_);
    if(managingPhrases_)hotkeys_.setPhraseHotkeysRegistered(false);
    refreshFilter();
}

// 分组内按列表顺序显示，插在这一行就是该分组的最后一条
int MainWindow::rowAfterGroup(const QString &group) const {
    for (int i = list_->count() - 1; i >= 0; --i) {
        if (PhraseItem::group(list_->item(i)) == group) return i + 1;
    }
    return list_->count();
}

void MainWindow::movePhraseToGroup(QListWidgetItem *item, const QString &group) {
    if (!item||!groups_.contains(group)||PhraseItem::group(item)==group||Settings::writesFrozen()) return;
    const auto oldGroup=PhraseItem::group(item);const int oldRow=list_->row(item);
    if(oldRow<0)return;
    list_->takeItem(oldRow);
    PhraseItem::setGroup(item,group);list_->insertItem(rowAfterGroup(group),item);
    if(!PhraseStore::save(*list_,groups_)){
        list_->takeItem(list_->row(item));PhraseItem::setGroup(item,oldGroup);list_->insertItem(oldRow,item);
        refreshFilter();QMessageBox::warning(this,QStringLiteral("移动失败"),QStringLiteral("写入失败，已恢复原分组。"));return;
    }
    commitPhraseChanges(true);
}
void MainWindow::importPhraseAssets(){
    if(managerNew_||!managerDrafts_.isEmpty()||BatchEdit::isActive()||Settings::writesFrozen())return;
    QWidget *owner=managingPhrases_&&manager_?static_cast<QWidget*>(manager_):this;
    const auto path=QFileDialog::getOpenFileName(owner,QStringLiteral("导入全库短语"),{},QStringLiteral("短语资产 (*.xlsx *.json);;Excel (*.xlsx);;语钥短语 JSON (*.json)"));
    if(path.isEmpty())return;
    QList<AssetTransfer::Row> rows;QList<AssetTransfer::GroupLayout> layouts;QString error;
    if(!AssetTransfer::read(path,rows,error,&layouts)){QMessageBox::warning(owner,QStringLiteral("导入失败"),error);return;}
    const auto before=PhraseStore::toJson(*list_,groups_);
    QStringList names;for(int i=0;i<groups_.count();++i)names<<groups_.name(i);
    const auto existing=AssetTransfer::snapshot(*list_);
    QDialog dialog(owner);dialog.setObjectName("assetImportPreview");dialog.setWindowTitle(QStringLiteral("全库导入预览"));dialog.resize(660,420);
    auto *layout=new QVBoxLayout(&dialog);
    auto *hint=new QLabel(QStringLiteral("按分组导入；新分组保留导入布局（包括空分组），已有分组布局不变。不会导入或覆盖快捷键、调用历史、设置及密码箱。\n仅在同分组同名唯一时允许更新；未提供的别名、收藏列保持原值。"),&dialog);hint->setWordWrap(true);layout->addWidget(hint);
    auto *merge=new QCheckBox(QStringLiteral("更新同分组唯一同名短语（含明确提供的元数据）"),&dialog);merge->setObjectName("assetImportMerge");layout->addWidget(merge);
    auto *summary=new QLabel(&dialog);summary->setWordWrap(true);summary->setTextFormat(Qt::PlainText);layout->addWidget(summary);
    auto *changeList=new QListWidget(&dialog);changeList->setObjectName("assetChangeList");
    layout->addWidget(changeList,1);
    auto *preview=new QPlainTextEdit(&dialog);preview->setObjectName("assetChangeDetail");preview->setReadOnly(true);layout->addWidget(preview,2);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&dialog);
    buttons->button(QDialogButtonBox::Save)->setText(QStringLiteral("确认导入"));buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));layout->addWidget(buttons);
    AssetTransfer::Plan plan;
    auto detail=[&](int row){
        if(row<0){preview->clear();return;}
        if(row>=plan.changes.size()){
            const auto i=row-plan.changes.size();
            if(i<plan.layouts.size()){
                const auto &g=plan.layouts.at(i);
                preview->setPlainText(QStringLiteral("新分组：%1\n行高：%2\n列数：%3").arg(g.name).arg(g.height).arg(g.columns));
            }else preview->clear();
            return;
        }
        const auto &c=plan.changes.at(row);
        QString value;
        if(c.index>=0&&c.index<existing.size()){
            const auto &old=existing.at(c.index);
            value=QStringLiteral("旧正文：\n")+old.body+QStringLiteral("\n\n新正文：\n")+c.row.body;
            if(c.row.hasAlias&&old.alias!=c.row.alias)value+=QStringLiteral("\n\n旧别名：%1\n新别名：%2").arg(old.alias,c.row.alias);
            if(c.row.hasFavorite&&old.favorite!=c.row.favorite)value+=QStringLiteral("\n收藏：%1 → %2").arg(old.favorite?QStringLiteral("是"):QStringLiteral("否"),c.row.favorite?QStringLiteral("是"):QStringLiteral("否"));
        }else{
            value=QStringLiteral("新增正文：\n")+c.row.body;
            if(c.row.hasAlias)value+=QStringLiteral("\n\n别名：%1").arg(c.row.alias);
            if(c.row.hasFavorite)value+=QStringLiteral("\n收藏：%1").arg(c.row.favorite?QStringLiteral("是"):QStringLiteral("否"));
        }
        preview->setPlainText(value);
    };
    connect(changeList,&QListWidget::currentRowChanged,&dialog,detail);
    auto refresh=[&]{
        plan=AssetTransfer::plan(existing,names,rows,merge->isChecked(),layouts);
        summary->setText(plan.error.isEmpty()?QStringLiteral("新增 %1 · 更新 %2 · 跳过 %3 · 新分组 %4").arg(plan.added).arg(plan.updated).arg(plan.skipped).arg(plan.groups.size()):plan.error);
        changeList->clear();
        for(const auto &c:plan.changes)changeList->addItem(QStringLiteral("%1 [%2] %3").arg(c.index<0?QStringLiteral("新增"):QStringLiteral("更新"),c.row.group,c.row.name));
        QStringList layoutLines;for(const auto &g:plan.layouts)layoutLines<<QStringLiteral("新分组 [%1] · 行高 %2 · %3 列").arg(g.name).arg(g.height).arg(g.columns);
        for(const auto &line:layoutLines)changeList->addItem(line);
        if(changeList->count())changeList->setCurrentRow(0);else preview->clear();
        buttons->button(QDialogButtonBox::Save)->setEnabled(plan.error.isEmpty()&&(!plan.changes.isEmpty()||!plan.groups.isEmpty()));
    };
    connect(merge,&QCheckBox::toggled,&dialog,refresh);connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    refresh();if(dialog.exec()!=QDialog::Accepted)return;
    if(before!=PhraseStore::toJson(*list_,groups_)){QMessageBox::warning(owner,QStringLiteral("导入取消"),QStringLiteral("短语库在预览期间发生变化，请重新预览。"));return;}
    OutputRunner::stop();
    if(!AssetTransfer::apply(*list_,groups_,plan,error)){refreshFilter();QMessageBox::warning(owner,QStringLiteral("导入失败"),error);return;}
    syncGroupTabs();groupPanel_->rebuild();commitPhraseChanges(true);refreshManager(true);
    QMessageBox::information(owner,QStringLiteral("导入完成"),summary->text()+QStringLiteral("\n快捷键和调用历史未导入；已有条目的相关属性保持原值。"));
}
void MainWindow::exportPhraseAssets(){
    if(managerNew_||!managerDrafts_.isEmpty()||BatchEdit::isActive())return;
    QWidget *owner=managingPhrases_&&manager_?static_cast<QWidget*>(manager_):this;
    if(QMessageBox::question(owner,QStringLiteral("导出短语资产"),QStringLiteral("导出包含所有分组、正文、别名、收藏、快捷键与调用次数。文件为明文，不含密码箱、设置或外部附件。继续？"),QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes)return;
    const auto path=QFileDialog::getSaveFileName(owner,QStringLiteral("导出全库短语"),QStringLiteral("LexKey-phrases.xlsx"),QStringLiteral("Excel (*.xlsx);;语钥短语 JSON (*.json)"));
    if(path.isEmpty())return;
    QString error;if(!AssetTransfer::write(path,*list_,groups_,error)){
        QMessageBox::warning(owner,QStringLiteral("导出失败"),error.isEmpty()?QStringLiteral("无法生成文件。"):error);return;
    }
    QMessageBox::information(owner,QStringLiteral("导出完成"),QStringLiteral("已导出 %1 条短语。请妥善保管文件。").arg(list_->count()));
}

void MainWindow::discardPhrase(QListWidgetItem *item) {

    delete item;
}

void MainWindow::appendPhrasesToGroup(const QString &group, const QStringList &texts) {
    if (!groups_.contains(group) || texts.isEmpty()) return;
    int row = rowAfterGroup(group);
    for (const QString &text : texts)
        list_->insertItem(row++, PhraseItem::create(text, QString(), group, QString()));
    commitPhraseChanges();
}

QString MainWindow::addPhraseToCurrentGroup(const QString &text) {
    const QString group = groups_.currentName();
    list_->insertItem(rowAfterGroup(group), PhraseItem::create(text, QString(), group, QString()));
    commitPhraseChanges();
    return group;
}

void MainWindow::onCurrentGroupChanged(int index) {
    if(checkedGroupMove_){ // same group identity, only its position changed
        syncGroupTabs();groupPanel_->syncSelection();return;
    }
    if (index >= 0 && index < groups_.count()) {
        Settings::setLastGroup(groups_.name(index));Settings::saveLater();
        if(groupTabs_){
            if(groupTabs_->count()!=groups_.count()+2)syncGroupTabs();
            setPhraseScope(0);
        }else refreshFilter();
        list_->applyLayout(groups_.itemHeight(index), groups_.columns(index));
        list_->setCurrentItem(nullptr); // 切到空分组时不能还选着上一个分组里已隐藏的条目
        list_->selectFirstVisible();
    }
    groupPanel_->refreshButtonText();groupButton_->setText(QStringLiteral("分组管理"));
    // 只挪面板的选中标记，不重建：点面板切分组就是从面板的 itemClicked 一路调过来的，
    // 当场删掉发信号的条目会让 Qt 踩空。分组增删改名排序时另外调 rebuild
    if (groupPanel_->isVisible() && groupPanel_->rowCount() == groups_.count()+2) groupPanel_->syncSelection();
}

void MainWindow::createGroup(int position) {
    QWidget *owner=managingPhrases_&&manager_&&manager_->isVisible()?static_cast<QWidget*>(manager_):this;
    QString name;
    int itemHeight = Settings::defaultItemHeight();
    int columns = 1;
    if (!GroupDialog::exec(owner, "新建分组", name, itemHeight, columns) || name.isEmpty()) return;
    if (groups_.contains(name)) {
        QMessageBox::warning(owner, "分组名重复", "该分组名已存在，请使用其他名称  ");
        return;
    }
    const int index = position < 0 ? groups_.count() : position;
    groups_.insert(index, {name, itemHeight, columns});
    if (!PhraseStore::save(*list_, groups_)) {
        groups_.remove(index);
        QMessageBox::warning(owner, QStringLiteral("新建分组失败"), QStringLiteral("短语库写入失败。请检查数据目录后重试。"));
        return;
    }
    if (managerNew_) {
        managerNewGroup_ = name;
        managerInsertAfter_ = QPersistentModelIndex();
        persistManagerDrafts();
    }
    groups_.setCurrentIndex(index);
    groupPanel_->rebuild();refreshManager(true,name);
}

void MainWindow::editGroup(int index) {
    QWidget *owner=managingPhrases_&&manager_&&manager_->isVisible()?static_cast<QWidget*>(manager_):this;
    const QString oldName = groups_.name(index);
    QString newName = oldName;
    int itemHeight = groups_.itemHeight(index);
    int columns = groups_.columns(index);
    if (!GroupDialog::exec(owner, "修改分组", newName, itemHeight, columns) || newName.isEmpty()) return;
    if (newName != oldName && groups_.contains(newName)) {
        QMessageBox::warning(owner, "分组名重复", "该分组名已存在，请使用其他名称  ");
        return;
    }
    groups_.rename(index, newName);
    syncGroupTabs();
    if(index==groups_.currentIndex()){Settings::setLastGroup(newName);Settings::saveLater();}
    groups_.setLayout(index, itemHeight, columns);
    if (index == groups_.currentIndex()) list_->applyLayout(itemHeight, columns);
    // 短语按分组名关联，改名要把所有短语一起改过去
    for (int i = 0; i < list_->count(); ++i) {
        if (PhraseItem::group(list_->item(i)) == oldName) PhraseItem::setGroup(list_->item(i), newName);
    }
    PhraseStore::save(*list_, groups_); // 分组和短语在同一个文件里，一次写完，不会出现改了一半的分组名
    refreshFilter();
    groupPanel_->refreshButtonText();groupButton_->setText(QStringLiteral("分组管理"));
    groupPanel_->rebuild();refreshManager(true,newName);
}

void MainWindow::deleteGroup(int index) {
    QWidget *owner=managingPhrases_&&manager_&&manager_->isVisible()?static_cast<QWidget*>(manager_):this;
    if (groups_.count() <= 1) {
        QMessageBox::warning(owner, "提示", "至少需要保留一个分组  ");
        return;
    }
    const QString name = groups_.name(index);
    if (QMessageBox::question(owner, "确认删除", "确定要删除分组吗？该分组下所有短语也会被删除  ") != QMessageBox::Yes) return;
    groups_.remove(index);
    syncGroupTabs();
    for (int i = list_->count() - 1; i >= 0; --i) {
        QListWidgetItem *item = list_->item(i);
        if (PhraseItem::group(item) != name) continue;
        discardPhrase(item);
    }
    commitPhraseChanges();
    groupPanel_->refreshButtonText();groupButton_->setText(QStringLiteral("分组管理"));
    groupPanel_->rebuild();
}

void MainWindow::showPhraseContextMenu(const QPoint &pos) {
    QListWidgetItem *item = list_->itemAt(pos);
    if (!item) return;
    // Anchor to the actual list viewport. Long names never dictate the popup width.
    const QPoint anchor=list_->viewport()->mapToGlobal(pos);
    const auto *screen=QGuiApplication::screenAt(anchor);
    const int nameWidth=screen?qMin(260,qMax(80,screen->availableGeometry().width()/3)):260;
    moveMenu_->clear();
    for (int i = 0; i < groups_.count(); ++i) {
        const QString name=groups_.name(i);
        if(name==PhraseItem::group(item))continue;
        const QString label=moveMenu_->fontMetrics().elidedText(name,Qt::ElideRight,nameWidth);
        auto *action=moveMenu_->addAction(QString(label).replace('&',"&&"));
        action->setData(name);
        if(label!=name)action->setToolTip(name.toHtmlEscaped());
    }
    moveMenu_->setEnabled(!moveMenu_->isEmpty());
    favoriteAction_->setText(item->data(PhraseRole::Favorite).toBool()?QStringLiteral("取消收藏"):QStringLiteral("收藏短语"));
    QAction *chosen = phraseMenu_.exec(anchor);
    if (chosen && chosen->parent() == moveMenu_) {
        movePhraseToGroup(item, chosen->data().toString());
    } else if (chosen == pickTextAction_) {
        // 弹在右键的位置；选中一段、松开鼠标就输出那一段
        SelectTextPopup::show(PhraseItem::text(item),anchor, [this](const QString &picked) {
            outputText(picked);
        });
    } else if (chosen == editAction_) {
        openManagerEdit(item);
    } else if (chosen == addAfterAction_) {
        openManagerAdd(PhraseItem::group(item),list_->row(item));
    } else if(chosen==favoriteAction_){
        item->setData(PhraseRole::Favorite,!item->data(PhraseRole::Favorite).toBool());
        commitPhraseChanges();
        if(item->isHidden()){list_->setCurrentItem(nullptr);list_->selectFirstVisible();}
    } else if (chosen == deleteAction_) {
        if(QMessageBox::question(this,QStringLiteral("删除短语"),QStringLiteral("确定删除选中的短语？"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        discardPhrase(item);
        commitPhraseChanges();
    }
}

void MainWindow::togglePinned() {
    Settings::setPinned(!Settings::pinned());
    Settings::save();
    updatePinButton();
}

void MainWindow::updatePinButton() {
    pinButton_->setIcon(QIcon(Paths::icon(Settings::pinned() ? "pin_on.svg" : "pin_off.svg")));
    pinButton_->setToolTip(Settings::pinned()?QStringLiteral("取消钉住窗口（`）"):QStringLiteral("钉住窗口（`）"));
    pinButton_->setAccessibleName(Settings::pinned()?QStringLiteral("取消钉住窗口"):QStringLiteral("钉住窗口"));
}

void MainWindow::showFrequentMenu(){
    if(vaultMode_||hasBlockingWindow())return;
    QMenu menu(this);menu.setStyleSheet(StyleSheets::kApp);
    const auto items=PhraseItem::frequentlyUsed(*list_);
    if (!items.isEmpty()) menu.addSection(QStringLiteral("按手动调用次数排序"));
    for(auto *item:items){
        QString label=PhraseItem::remark(item);
        if(label.isEmpty())label=PhraseItem::text(item).section('\n',0,0);
        if(label.size()>36)label=label.left(35)+QStringLiteral("…");
        auto *action=menu.addAction(label.replace('&',"&&")+QStringLiteral("  ·  调用 %1 次").arg(PhraseItem::invocationCount(item)));
        action->setData(QVariant::fromValue(QPersistentModelIndex(list_->model()->index(list_->row(item),0))));
    }
    if(items.isEmpty())menu.addAction(QStringLiteral("暂无调用记录"))->setEnabled(false);
    auto *action=menu.exec(frequentButton_->mapToGlobal(QPoint(0,frequentButton_->height())));
    if(action&&action->data().isValid()&&!vaultMode_){
        const auto index=action->data().value<QPersistentModelIndex>();
        if(index.isValid()&&index.model()==list_->model()&&index.row()<list_->count())
            outputPhrase(list_->item(index.row()),true);
    }
}
void MainWindow::outputPhrase(QListWidgetItem *item,bool explicitFrequent) {
    if(!item||vaultMode_||managingPhrases_||Settings::writesFrozen()||(!explicitFrequent&&item->isHidden()))return;
    recordPhraseInvocation(item);
    outputText(PhraseItem::text(item));
}

void MainWindow::recordPhraseInvocation(QListWidgetItem *item){
    if(!item||Settings::writesFrozen())return;
    PhraseItem::recordInvocation(item);
    if(!phraseStatsTimer_->isActive())phraseStatsTimer_->start();
}
void MainWindow::flushPendingPhraseStats(){
    if(phraseStatsTimer_&&phraseStatsTimer_->isActive()){
        phraseStatsTimer_->stop();
        PhraseStore::save(*list_,groups_);
    }
}
void MainWindow::outputText(const QString &text) {
    cancelPendingQuickOutput();
    if(vaultMode_||managingPhrases_)return;
    // 搜索模式下前台是 语钥 自己，不先把前台还回去就粘进搜索框了（右键“选取文字”就会走到这里）
    const bool fromSearch = searchMode_;
    const HWND expected = fromSearch ? static_cast<HWND>(foregroundBeforeSearch_) : nullptr;
    const auto expectedFocus=searchFocusBefore_;
    const auto expectedPid=searchPidBefore_;
    if (fromSearch) leaveSearchMode();
    if (!Settings::pinned()) closeToTray();
    if (fromSearch && (!expected || GetForegroundWindow() != expected)) {
        showCursorHint(QStringLiteral("未能恢复原输入窗口，未发送内容。请重新定位光标后再试。"),4200);
        return;
    }
    if(fromSearch)OutputRunner::start(text,reinterpret_cast<quintptr>(expected),expectedFocus,expectedPid);
    else OutputRunner::start(text);
}

void MainWindow::closeToTray() {
    cancelPendingQuickOutput();
    if (quickPaletteActive_) cancelQuickSearchPalette(false);
    if (managingPhrases_ && manager_) {
        manager_->reject();
        if (managingPhrases_) return;
    }
    if (QWidget *popup = QApplication::activePopupWidget()) popup->close();
    if (searchMode_) leaveSearchMode(true);
    VaultDialog::dismiss(true);
    hide();
}
bool MainWindow::prepareToExit(){
    cancelPendingQuickOutput();
    if (quickPaletteActive_) cancelQuickSearchPalette(false);
    if(BatchEdit::isActive()) return false;
    if(managingPhrases_ && manager_){
        manager_->reject();
        if(managingPhrases_) return false;
    }
    if(vaultMode_) VaultDialog::lock();
    return true;
}
void MainWindow::closeEvent(QCloseEvent *event){
    event->ignore();
    const bool hasTray=QSystemTrayIcon::isSystemTrayAvailable();
    if (!Settings::askBeforeClose()) {
        if (Settings::closeToTray() && hasTray) closeToTray();
        else emit exitRequested();
        return;
    }
    QMessageBox prompt(QMessageBox::Question, QStringLiteral("关闭语钥"),
        hasTray?QStringLiteral("彻底退出语钥，还是收起到系统托盘？")
               :QStringLiteral("当前没有可用的系统托盘。要彻底退出语钥吗？"),
        QMessageBox::NoButton,this);
    prompt.setObjectName("closeChoiceDialog");
    prompt.setStyleSheet(StyleSheets::kApp);
    auto *tray=hasTray?prompt.addButton(QStringLiteral("收起到托盘"),QMessageBox::AcceptRole):nullptr;
    if(tray)tray->setObjectName("closeChoiceTray");
    auto *quit=prompt.addButton(QStringLiteral("彻底退出"),QMessageBox::DestructiveRole);
    quit->setObjectName("closeChoiceQuit");
    auto *cancel=prompt.addButton(QStringLiteral("取消"),QMessageBox::RejectRole);
    cancel->setObjectName("closeChoiceCancel");
    prompt.setEscapeButton(cancel);
    prompt.setDefaultButton(tray?tray:cancel);
    auto *remember=new QCheckBox(QStringLiteral("不再提醒我，记住这次选择"),&prompt);
    remember->setObjectName("closeChoiceRemember");
    remember->setToolTip(QStringLiteral("可在设置 → 常规 → 窗口行为恢复关闭提示"));
    prompt.setInformativeText(QStringLiteral("记住选择后，可在「设置 → 常规 → 窗口行为」重新开启关闭窗口时的询问。"));
    prompt.setCheckBox(remember);
    prompt.exec();
    auto *chosen=prompt.clickedButton();
    const bool toTray=tray && chosen==tray;
    if(!toTray && chosen!=quit)return;
    if(toTray){
        closeToTray();
        if(isVisible())return;
    }
    if(remember->isChecked()){
        Settings::setCloseToTray(toTray);
        Settings::setAskBeforeClose(false);
        Settings::save();
    }
    if(!toTray)emit exitRequested();
}

void MainWindow::summon() {
    WindowStyle::moveOnScreen(this,Settings::windowPos(WindowSlot::Main));
    showWithoutActivating();
}

bool MainWindow::bringEditorForward() {
    if (!managingPhrases_ && !BatchEdit::isActive()) return false;
    QWidget *editor = QApplication::activeModalWidget();
    if (!editor && managingPhrases_) editor = manager_;
    if (editor) {
        if (editor->isMinimized()) editor->showNormal();
        else if (!editor->isVisible()) editor->show();
        editor->raise();
        editor->activateWindow();
    }
    return true;
}

namespace {
class FloatingBall final:public QPushButton {
public:
    explicit FloatingBall(const QIcon &icon):QPushButton(nullptr),icon_(icon){
        setObjectName("lexkeyFloatingBall");
        setWindowTitle(QStringLiteral("语钥悬浮球"));
        setAccessibleName(QStringLiteral("打开语钥"));
        setToolTip(QStringLiteral("点击呼出语钥；拖动调整位置，靠近左右屏幕边缘松手可收纳。"));
        setWindowFlags(Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_ShowWithoutActivating);setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);setCursor(Qt::PointingHandCursor);
        collapseTimer_.setSingleShot(true);collapseTimer_.setInterval(250);
        connect(&collapseTimer_,&QTimer::timeout,this,[this]{if(!pressed_&&!underMouse()&&edge_)renderAt(area_,fullPos_,true);});
        auto watch=[this](QScreen *screen){
            connect(screen,&QScreen::availableGeometryChanged,this,[this]{if(isVisible()&&!pressed_)restorePlacement();});
        };
        for(auto *screen:QGuiApplication::screens())watch(screen);
        connect(qApp,&QGuiApplication::screenAdded,this,[this,watch](QScreen *screen){watch(screen);if(isVisible()&&!pressed_)restorePlacement();});
        connect(qApp,&QGuiApplication::screenRemoved,this,[this]{QTimer::singleShot(0,this,[this]{if(isVisible()&&!pressed_)restorePlacement();});});
    }
    void restorePlacement(){
        collapseTimer_.stop();pressed_=dragged_=false;setDown(false);suppressHover_=false;
        const auto saved=Settings::floatingBallPlacement();
        auto *screen=QGuiApplication::primaryScreen();
        QPoint desired;
        edge_=0;
        if(!saved.isEmpty()){
            desired=QPoint(saved.value("x").toInt(),saved.value("y").toInt());
            if(auto *s=QGuiApplication::screenAt(desired+QPoint(23,23)))screen=s;
            else edge_=0;
            if(QGuiApplication::screenAt(desired+QPoint(23,23)))edge_=qBound(-1,saved.value("edge").toInt(),1);
        }
        if(!screen)return;
        const QRect area=screen->availableGeometry();
        if(saved.isEmpty())desired=QPoint(area.right()-57,area.center().y()-23);
        renderAt(area,desired,edge_!=0);
    }
protected:
    void mousePressEvent(QMouseEvent *e) override{
        if(e->button()!=Qt::LeftButton){QPushButton::mousePressEvent(e);return;}
        collapseTimer_.stop();pressed_=true;dragged_=false;
        pressGlobal_=e->globalPosition().toPoint();
        offset_=e->position().toPoint();
        if(collapsed_){offset_.setX(edge_>0?46-width()+offset_.x():offset_.x());}
        setDown(true);e->accept();
    }
    void mouseMoveEvent(QMouseEvent *e) override{
        if(!pressed_||!(e->buttons()&Qt::LeftButton)){QPushButton::mouseMoveEvent(e);return;}
        const auto global=e->globalPosition().toPoint();
        if(!dragged_&&(global-pressGlobal_).manhattanLength()<QApplication::startDragDistance()){e->accept();return;}
        dragged_=true;setDown(false);edge_=0;suppressHover_=false;setCursor(Qt::ClosedHandCursor);
        auto *screen=QGuiApplication::screenAt(global);
        renderAt(screen?screen->availableGeometry():area_,global-offset_,false);
        e->accept();
    }
    void mouseReleaseEvent(QMouseEvent *e) override{
        if(e->button()!=Qt::LeftButton||!pressed_){QPushButton::mouseReleaseEvent(e);return;}
        const bool wasDrag=dragged_;
        pressed_=dragged_=false;setDown(false);setCursor(Qt::PointingHandCursor);
        if(wasDrag){
            const int left=fullPos_.x()-area_.left(),right=area_.right()+1-fullPos_.x()-46;
            edge_=qMin(left,right)<=28?(left<=right?-1:1):0;
            suppressHover_=edge_!=0;
            renderAt(area_,fullPos_,edge_!=0);
            Settings::setFloatingBallPlacement(fullPos_,edge_);
        }else if(rect().contains(e->position().toPoint()))click();
        e->accept();
    }
    void enterEvent(QEnterEvent *e) override{
        collapseTimer_.stop();
        if(edge_&&collapsed_&&!pressed_&&!suppressHover_)renderAt(area_,fullPos_,false);
        QPushButton::enterEvent(e);
    }
    void leaveEvent(QEvent *e) override{
        suppressHover_=false;
        if(edge_&&!pressed_)collapseTimer_.start();
        QPushButton::leaveEvent(e);
    }
    void hideEvent(QHideEvent *e) override{
        collapseTimer_.stop();pressed_=dragged_=false;setDown(false);setCursor(Qt::PointingHandCursor);
        QPushButton::hideEvent(e);
    }
private:
    void renderAt(const QRect &area,QPoint pos,bool collapse){
        if(!area.isValid())return;
        area_=area;collapsed_=collapse&&edge_;
        const int maxX=qMax(area.left(),area.right()-45),maxY=qMax(area.top(),area.bottom()-45);
        pos.setX(edge_<0?area.left():edge_>0?maxX:qBound(area.left(),pos.x(),maxX));
        pos.setY(qBound(area.top(),pos.y(),maxY));fullPos_=pos;
        const int w=collapsed_?16:46;
        setFixedSize(w,46);setIcon(collapsed_?QIcon():icon_);setIconSize(QSize(28,28));
        setText(collapsed_?(edge_<0?QStringLiteral("›"):QStringLiteral("‹")):QString());
        setStyleSheet(collapsed_
          ?"QPushButton{background:#1768b0;color:white;border:1px solid white;border-radius:7px;font-size:20px;font-weight:bold;padding:0px;}QPushButton:hover{background:#084c8d;}"
          :"QPushButton{background:#1768b0;border:2px solid #ffffff;border-radius:23px;}QPushButton:hover{background:#084c8d;}");
        move(edge_>0?area.right()-w+1:pos.x(),pos.y());
    }
    QIcon icon_;QTimer collapseTimer_;QRect area_;QPoint fullPos_,pressGlobal_,offset_;
    int edge_=0;bool pressed_=false,dragged_=false,collapsed_=false,suppressHover_=false;
};
}
void MainWindow::applyFloatingBall(){
    if(!Settings::floatingBall()){if(floatingBall_)floatingBall_->hide();return;}
    if(!floatingBall_){
        floatingBall_=new FloatingBall(windowIcon());
        connect(floatingBall_,&QPushButton::clicked,this,&MainWindow::summonByUser);
    }
    if(!floatingBall_->isVisible()){
        static_cast<FloatingBall*>(floatingBall_)->restorePlacement();
        floatingBall_->show();
    }
}
void MainWindow::summonByUser() {
    if (quickPaletteActive_) cancelQuickSearchPalette(false);
    if (bringEditorForward() || VaultDialog::active()) return;
    for(const auto &window:auxiliaryWindows_)if(window&&window->isVisible()){
        if(window->isMinimized())window->showNormal();
        window->raise();window->activateWindow();return;
    }
    summon();
    if (Settings::searchOnSummon()) enterSearchMode();
}

void MainWindow::showWithoutActivating() {
    if(vaultMode_||managingPhrases_)return;
    if(searchMode_)leaveSearchMode(false);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    WindowStyle::addNoActivate(winId());
    if (!isVisible()) show();
    WindowStyle::addNoActivate(winId());
    WindowStyle::showNoActivate(winId(), Settings::alwaysOnTop());
    // 主窗口已显示只是被盖住时不会再有 Show 事件；常显的面板是独立顶层窗口，得在这里一起提上来
    if (Settings::groupPanelAlwaysVisible()) groupPanel_->show();
    BrowseHook::start();
}

void MainWindow::quickSearchFromHotkey() {
    cancelPendingQuickOutput();
    if (quickPaletteActive_ && quickPalette_) {
        quickPalette_->raise();
        quickPalette_->activateWindow();
        quickPalette_->searchEdit()->setFocus(Qt::ShortcutFocusReason);
        quickPalette_->searchEdit()->setCursorPosition(quickPalette_->searchEdit()->text().size());
        return;
    }
    if (bringEditorForward() || VaultDialog::active() || vaultMode_) return;
    for (const auto &window : auxiliaryWindows_) if (window && window->isVisible()) {
        if (window->isMinimized()) window->showNormal();
        window->raise(); window->activateWindow();
        return;
    }
    if (hasBlockingWindow()) return;

    ensureQuickSearchPalette();
    quickPaletteWasMainSearchMode_ = searchMode_;
    quickPaletteForegroundBefore_ = searchMode_
        ? foregroundBeforeSearch_ : GetForegroundWindow();
    quickFocusBefore_=0;quickPidBefore_=0;
    if(searchMode_){quickFocusBefore_=searchFocusBefore_;quickPidBefore_=searchPidBefore_;}
    else{
        GUITHREADINFO info={};info.cbSize=sizeof(info);
        const DWORD thread=GetWindowThreadProcessId(static_cast<HWND>(quickPaletteForegroundBefore_),&quickPidBefore_);
        if(thread&&GetGUIThreadInfo(thread,&info))quickFocusBefore_=reinterpret_cast<quintptr>(info.hwndFocus);
    }
    quickPalettePreviousSearchText_ = search_->text();
    quickPalettePreviousSelection_ = list_->currentItem()
        ? QPersistentModelIndex(list_->model()->index(list_->row(list_->currentItem()), 0))
        : QPersistentModelIndex();

    // 独立面板接管输入焦点；不要再把原来的复杂主窗口唤到前台。
    if (searchMode_) {
        searchMode_ = false;
        foregroundBeforeSearch_ = nullptr;
        WindowStyle::setNoActivate(winId(), true);
        WindowStyle::addNoActivate(winId());
    }
    BrowseHook::stop();

    quickPaletteActive_ = true;
    quickSearchMode_ = true;
    if (groupTabs_) {
        const QSignalBlocker blocker(groupTabs_);
        groupTabs_->setCurrentIndex(0); // 快捷面板始终跨全部分组
    }
    search_->clear();
    refreshFilter();
    list_->selectFirstVisible();

    quickPalette_->searchEdit()->clear();
    refreshQuickSearchPalette();
    quickPalette_->showCentered();
}

void MainWindow::toggleFromHotkey() {
    if (bringEditorForward() || VaultDialog::active()) return;
    for(const auto &window:auxiliaryWindows_)if(window&&window->isVisible()){summonByUser();return;}
    // 置顶时窗口显示着就必然在最前
    if (isVisible() && (Settings::alwaysOnTop() || WindowStyle::isFrontmost(this))) closeToTray();
    else summonByUser();
}

bool MainWindow::isSearchMode() const {
    return searchMode_;
}

void MainWindow::enterSearchMode() {
    cancelPendingQuickOutput();
    if(vaultMode_||managingPhrases_||hasBlockingWindow())return;
    if(searchMode_){search_->setFocus();return;}
    searchMode_ = true; // 搜索期间仍可用分组面板，切分组后搜索词继续过滤新分组
    foregroundBeforeSearch_ = GetForegroundWindow();
    searchFocusBefore_=0;searchPidBefore_=0;
    GUITHREADINFO info={};info.cbSize=sizeof(info);
    const DWORD thread=GetWindowThreadProcessId(static_cast<HWND>(foregroundBeforeSearch_),&searchPidBefore_);
    if(thread&&GetGUIThreadInfo(thread,&info))searchFocusBefore_=reinterpret_cast<quintptr>(info.hwndFocus);
    BrowseHook::stop();
    WindowStyle::setNoActivate(winId(), false);
    if (!isVisible()) show();
    raise();
    activateWindow();
    search_->setFocus(Qt::ShortcutFocusReason);
    search_->selectAll();
}

void MainWindow::leaveSearchMode(bool restorePreviousFocus) {
    const bool wasQuickSearch = quickSearchMode_;
    quickSearchMode_ = false;
    searchMode_ = false;
    if (wasQuickSearch) {
        search_->clear();
        refreshFilter();
        syncGroupTabs(); // 恢复快捷搜索前用户正在使用的筛选页
    }
    search_->clearFocus();
    WindowStyle::setNoActivate(winId(), true);
    WindowStyle::addNoActivate(winId());
    if (isVisible()) BrowseHook::start();
    else BrowseHook::stop();
    HWND previous = static_cast<HWND>(foregroundBeforeSearch_);
    if (restorePreviousFocus && previous && IsWindow(previous)) {
        DWORD owner=0;GetWindowThreadProcessId(previous,&owner);
        if(owner!=GetCurrentProcessId())SetForegroundWindow(previous);
    }
    foregroundBeforeSearch_ = nullptr;
    groupPanel_->applyAlwaysVisible(); // 主窗口状态变过，按常显开关把面板摆回来
}

void MainWindow::addAuxiliaryWindow(QWidget *window) {
    auxiliaryWindows_.append(window);
}

void MainWindow::registerSettingsWindow(QWidget *window) {
    settingsWindow_ = window;
    addAuxiliaryWindow(window);
}

bool MainWindow::hasBlockingWindow() const {
    return hasBlockingWindowExcept(nullptr);
}

bool MainWindow::hasBlockingWindowExcept(const QWidget *allowedWindow) const {
    if (vaultMode_) return true;
    if (TrayMenu::isOpen() || BatchEdit::isActive()) return true;
    if (QApplication::activeModalWidget() || QApplication::activePopupWidget()) return true;
    for (const QPointer<QWidget> &window : auxiliaryWindows_) {
        if (window && window.data() != allowedWindow && window->isVisible()) return true;
    }
    return false;
}

void MainWindow::setAllWindowsEnabled(bool enabled) {
    setEnabled(enabled);
    for (const QPointer<QWidget> &window : auxiliaryWindows_) {
        if (window) window->setEnabled(enabled);
    }
}

void MainWindow::moveEvent(QMoveEvent *event) {
    QWidget::moveEvent(event);
    if (!Settings::writesFrozen()) {
        Settings::setWindowPos(WindowSlot::Main, pos());
        Settings::saveLater();
    }
    // 面板是贴着主窗口外沿的独立窗口，主窗口被拖走时它不能留在原地
    if (!groupPanel_) return;
    if (!vaultMode_ && !managingPhrases_ && Settings::groupPanelAlwaysVisible() && isVisible()) groupPanel_->show();
    else groupPanel_->hide();
}

void MainWindow::hideEvent(QHideEvent *event) {
    QWidget::hideEvent(event);
    if(vaultMode_)VaultDialog::dismiss(true);
    BrowseHook::stop();
    QToolTip::hideText();
    if (groupPanel_) groupPanel_->hide();
}

void MainWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // 刚显示时位置大小还没定下来，等事件循环转一圈再摆面板
    QTimer::singleShot(0, this, [this]() {
        if(!vaultMode_)groupPanel_->applyAlwaysVisible();
    });
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == search_ && event->type() == QEvent::FocusOut && searchMode_) {
        QTimer::singleShot(0, this, [this]() {
            if (searchMode_ && !search_->hasFocus() && !isActiveWindow()) leaveSearchMode(false);
        });
    }
    if (event->type() == QEvent::KeyPress && handleKeyPress(static_cast<QKeyEvent *>(event))) return true;
    return QWidget::eventFilter(watched, event);
}

// 主窗口真正获得焦点时（主要是搜索模式）的按键处理。平时窗口不抢焦点，按键走 BrowseHook。
bool MainWindow::handleKeyPress(QKeyEvent *event) {
    if (quickPaletteActive_ || vaultMode_ || managingPhrases_) return false;
    const int key = event->key();
    const bool isEnter = key == Qt::Key_Return || key == Qt::Key_Enter;
    // 只看 searchMode_，不能再加 search_->hasFocus()：搜索框被 winId() 变成原生子窗口后，系统键盘焦点在它的 HWND 上时
    // Qt 按 HWND 把按键直接派给它，QApplication::focusWidget() 却未必是它，hasFocus() 为假就会掉进下面的浏览分支，Tab/Esc/回车被当成非搜索模式处理
    if (searchMode_) {
        if (!isActiveWindow() || QApplication::activePopupWidget()) return false; // 右键菜单、刚打开的修改窗口之类的按键别截
        if (key == Qt::Key_Escape) {
            if (!search_->text().isEmpty()) search_->clear();
            leaveSearchMode();
            return true;
        }
        if (key == Qt::Key_Tab) {
            leaveSearchMode();
            return true;
        }
        if (isEnter) {
            QListWidgetItem *item = list_->currentItem();
            if (item&&!item->isHidden()) outputPhrase(item);
            else leaveSearchMode();
            return true;
        }
        if (key == Qt::Key_Up || key == Qt::Key_Down) {
            navigator_->moveVertical(key == Qt::Key_Up ? -1 : 1);
            return true;
        }
        // ←→ 也拿来切短语/翻组，不在搜索框里挪光标
        if (key == Qt::Key_Left || key == Qt::Key_Right) return false;
        return false;
    }

    if (!isActiveWindow()) return false;
    switch (key) {
    case Qt::Key_Tab:
        if (search_->hasFocus()) list_->setFocus();
        else search_->setFocus();
        return true;
    case Qt::Key_Escape:
        closeToTray();
        return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
        if (search_->hasFocus()) list_->setFocus();
        navigator_->moveHorizontal(key == Qt::Key_Left ? -1 : 1);
        return true;
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (search_->hasFocus()) list_->setFocus();
        navigator_->moveVertical(key == Qt::Key_Up ? -1 : 1);
        return true;
    default:
        break;
    }
    if (isEnter) {
        if (search_->hasFocus()) {
            list_->setFocus();
            return true;
        }
        if (QListWidgetItem *item = list_->currentItem();item&&!item->isHidden()) {
            outputPhrase(item);
            return true;
        }
    }
    if (search_->hasFocus()) return false;

    int number = -1;
    if (key >= Qt::Key_1 && key <= Qt::Key_9) number = key - Qt::Key_0;
    else if (key == Qt::Key_0) number = 10;
    else if (key >= Qt::Key_A && key <= Qt::Key_Z) number = key - Qt::Key_A + 11;
    if (number < 0) return false;
    if (QListWidgetItem *item = list_->visibleItemAt(number)) {
        outputPhrase(item);
        return true;
    }
    return false;
}

namespace {

HHOOK g_hook = nullptr;

bool isKeyDown(int vk) {
    return GetAsyncKeyState(vk) & 0x8000;
}

// 返回 true 表示按键已处理、要吞掉
bool handleKey(const KBDLLHOOKSTRUCT *info) {
    const DWORD vk = info->vkCode;
    MainWindow *window = MainWindow::instance();
    if (!window || window->isManagingPhrases() || window->isSearchMode() || !window->isVisible() || window->hasBlockingWindow()) return false;

    const bool ctrl = isKeyDown(VK_CONTROL);
    const bool shift = isKeyDown(VK_SHIFT);
    const bool alt = isKeyDown(VK_MENU);
    const bool win = isKeyDown(VK_LWIN) || isKeyDown(VK_RWIN);
    const bool hasSystemModifier = ctrl || alt || win;
    const bool ctrlOnly = ctrl && !shift && !alt && !win; // 设置里三个“允许按下 Ctrl+…”认的就是这种组合
    const bool pinned = Settings::pinned();

    // 用户自己设的全局快捷键优先：比如呼出快捷键设成 Ctrl+`，不放行的话窗口显示时会被下面当成反引号切换钉住吞掉，
    // 窗口就关不掉了（RegisterHotKey 和快捷键钩子都排在这个钩子后面，这里吞掉的键它们收不到）。
    // 方向键、回车这一族的快捷键不在此列，它们本来就设计成主窗口显示时让给键盘浏览（增强模式下等第二段时除外）
    if (window->hotkeys().yieldsToHotkey(vk, info->flags & LLKHF_EXTENDED, info->time)) return false;

    const bool isArrow = vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN;
    if (isArrow && pinned && Settings::arrowKeyPassthroughWhenPinned() && !(ctrlOnly && Settings::arrowKeyCtrlWhenPinned())) return false;

    PhraseNavigator *navigator = window->navigator();
    PhraseList *list = window->phraseList();
    switch (vk) {
    case VK_TAB:
        window->enterSearchMode();
        return true;
    case VK_OEM_3: // 反引号：切换钉住。主窗口显示时这个键会被吞掉，打不出反引号
        window->togglePinned();
        return true;
    case VK_ESCAPE:
        window->closeToTray();
        return true;
    case VK_RETURN:
        if (pinned && Settings::enterKeyPassthroughWhenPinned() && !(ctrlOnly && Settings::enterKeyCtrlWhenPinned())) return false;
        if (QListWidgetItem *item = list->currentItem();item&&!item->isHidden()) {
            window->outputPhrase(item);
            return true;
        }
        return false;
    case VK_LEFT:
        navigator->moveHorizontal(-1);
        return true;
    case VK_RIGHT:
        navigator->moveHorizontal(1);
        return true;
    case VK_UP:
        navigator->moveVertical(-1);
        return true;
    case VK_DOWN:
        navigator->moveVertical(1);
        return true;
    case VK_HOME:
        navigator->selectEdge(1);
        return true;
    case VK_END:
        navigator->selectEdge(-1);
        return true;
    default:
        break;
    }

    int number = -1;
    if (vk >= '1' && vk <= '9') number = vk - '0';
    else if (vk == '0') number = 10;
    else if (vk >= 'A' && vk <= 'Z') number = vk - 'A' + 11;
    if (number < 0) return false;

    // 钉住且角标键放行时，开了“允许 Ctrl+角标”就只剩 Ctrl+角标这一种输出方式；平时角标键不能带修饰键
    const bool badgePassthrough = pinned && Settings::badgeKeyPassthroughWhenPinned();
    const bool ctrlBadge = ctrlOnly && badgePassthrough && Settings::badgeKeyCtrlWhenPinned();
    if (hasSystemModifier && !ctrlBadge) return false;
    if (badgePassthrough && !ctrlBadge) return false;
    if (QListWidgetItem *item = list->visibleItemAt(number)) {
        window->outputPhrase(item);
        return true;
    }
    return false;
}

LRESULT CALLBACK hookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto *info = reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam);
        if (!KeyInjector::isOwnInjection(info->flags, info->dwExtraInfo) && handleKey(info)) {
            HotkeyHook::noteSwallowedKeyDown(info->vkCode, info->flags & LLKHF_EXTENDED, info->time); // 快捷键钩子看不到这次按下
            return 1;
        }
    }
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

} // namespace

namespace BrowseHook {

void start() {
    MainWindow *window = MainWindow::instance();
    if (g_hook || (window && (window->isSearchMode()||window->isManagingPhrases()))) return;
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, hookProc, GetModuleHandleW(nullptr), 0);
}

void stop() {
    if (!g_hook) return;
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
}

void reinstallIfActive() {
    if (!g_hook) return;
    stop();
    start();
}

} // namespace BrowseHook
