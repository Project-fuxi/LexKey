#pragma once

#include <QList>
#include <QJsonArray>
#include <QJsonObject>
#include <QPersistentModelIndex>
#include <QMenu>
#include <QPointer>
#include <QWidget>

class GroupButton;
class GroupModel;
class GroupPanel;
class HotkeyRegistry;

class PhraseList;
class PhraseNavigator;
class QuickSearchPalette;
class QLineEdit;
class QLabel;
class QStackedWidget;
class QListView;
class QStringListModel;
class ManagerPhraseProxy;
class QDialog;
class QPlainTextEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTabBar;
class QTimer;
class HotkeyEdit;

// 主窗口。默认不抢前台焦点（WS_EX_NOACTIVATE + SW_SHOWNOACTIVATE），点短语就能直接粘进前台程序；
// 代价是收不到正常的键盘事件，键盘浏览靠低级键盘钩子（见 BrowseHook）。
// 搜索框是唯一例外：进入搜索模式时摘掉 NOACTIVATE、卸掉钩子、真正激活窗口，退出时反向恢复。
// 以后再加需要真正打字的控件也得走这一套。
class MainWindow : public QWidget {
    Q_OBJECT

  public:
    MainWindow(GroupModel &groups, HotkeyRegistry &hotkeys);
    ~MainWindow() override;

    static MainWindow *instance();

    PhraseList *phraseList() const;
    GroupModel &groups() const;
    GroupPanel *groupPanel() const;
    PhraseNavigator *navigator() const;
    QLineEdit *searchBox() const;
    HotkeyRegistry &hotkeys() const;

    // 移到记住的位置并显示（不激活）
    void summon();
    // 用户主动呼出（快捷键、托盘、再次启动 exe）：summon 之后按设置直接进入搜索
    void summonByUser();
    void applyFloatingBall();
    void showWithoutActivating();
    // 快捷搜索快捷键：直接打开跨分组搜索并把焦点交给搜索框。
    void quickSearchFromHotkey();
    // 保留传统显示/隐藏行为，供需要切换面板的内部调用。
    void toggleFromHotkey();
    void summonVault();
    // 关闭可能开着的右键菜单，再收起到托盘
    void closeToTray();
    bool prepareToExit();
    void cancelPendingQuickOutput();
    void outputPhrase(QListWidgetItem *item,bool explicitFrequent=false);
    // 输出一段文字（不一定是整条短语）；没钉住就先收起窗口
    void outputText(const QString &text);
    void togglePinned();

    bool isSearchMode() const;
    bool isQuickSearchPaletteVisible() const;
    QLineEdit *quickSearchPaletteSearchBox() const;
    QListWidget *quickSearchPaletteResults() const;
    QDialog *quickSearchPaletteDialog() const;
    void dismissQuickSearchPalette(bool restoreFocus = true);
    bool isManagingPhrases() const {return managingPhrases_;}
    void enterSearchMode();
    void leaveSearchMode(bool restorePreviousFocus = true);

    // 设置、添加、修改窗口：它们开着时键盘钩子要放行按键，批量编辑时要一起锁住。添加/修改窗口在构造时已经加进来了
    void addAuxiliaryWindow(QWidget *window);
    void registerSettingsWindow(QWidget *window);
    // 有模态框、弹出菜单、原生托盘菜单、辅助窗口开着，或者正在模拟按键/批量编辑时，键盘钩子放行一切按键
    bool hasBlockingWindow() const;
    void setAllWindowsEnabled(bool enabled);

    // 增删改短语之后统一收尾：落盘、重建短语快捷键、重新过滤
    void commitPhraseChanges(bool alreadySaved=false);
    // 在当前分组末尾加一条只有正文的短语，返回分组名
    QString addPhraseToCurrentGroup(const QString &text);
    // 改短语的分组，并挪到目标分组的末尾
    void movePhraseToGroup(QListWidgetItem *item, const QString &group);
    void importPhraseAssets();
    void exportPhraseAssets();
    // 删掉一条短语（修改窗口要是正开着它，先让它放手），不落盘，调用方自己 commitPhraseChanges
    void discardPhrase(QListWidgetItem *item);
    // 批量添加短语：按顺序加在分组末尾，只有正文
    void appendPhrasesToGroup(const QString &group, const QStringList &texts);
    void refreshFilter();
    int phraseScope() const { return phraseScope_; }
    void selectGroupNavigationRow(int row);
    bool moveGroupChecked(int from,int to);
    void setSidebarNavigationVisible(bool visible);
    void recordPhraseInvocation(QListWidgetItem *item);
    void flushPendingPhraseStats();

    // 设置窗口应用设置时用
    void applySize();
    void applyScrollStep();
    void reapplyPhraseLayout();
    void applyAlwaysOnTop();

  signals:
    void settingsRequested();
    void exitRequested();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;

  private:
    void createIconButtons();
    void buildQuickLayout();
    void updatePhraseGuide();
    QWidget *phraseSurface_ = nullptr;
    class QScrollArea *vaultScroll_ = nullptr;
    void connectGroupSignals();
    void onCurrentGroupChanged(int index);
    void showPhraseContextMenu(const QPoint &pos);
    void createGroup(int position);
    void editGroup(int index);
    void deleteGroup(int index);
    void updatePinButton();
    bool handleKeyPress(QKeyEvent *event);
    int rowAfterGroup(const QString &group) const;

    static MainWindow *instance_;

    GroupModel &groups_;
    HotkeyRegistry &hotkeys_;
    PhraseList *list_ = nullptr;
    QLabel *phraseGuide_ = nullptr;
    QPushButton *phraseGuideAction_ = nullptr;
    PhraseNavigator *navigator_ = nullptr;
    GroupButton *groupButton_ = nullptr;
    GroupPanel *groupPanel_ = nullptr;
    QLineEdit *search_ = nullptr;
    QPushButton *settingsButton_ = nullptr;
    QPushButton *addButton_ = nullptr;
    QPushButton *pinButton_ = nullptr;
    QPushButton *vaultButton_ = nullptr;
    QPushButton *phraseButton_ = nullptr;
    QTabBar *groupTabs_ = nullptr;
    QPushButton *frequentButton_ = nullptr;
    QPushButton *manageButton_ = nullptr;
    QDialog *manager_ = nullptr;
    QListView *managerGroups_ = nullptr;
    QListView *managerItems_ = nullptr;
    QStringListModel *managerGroupModel_ = nullptr;
    ManagerPhraseProxy *managerProxy_ = nullptr;
    QLineEdit *managerSearch_ = nullptr;
    QPlainTextEdit *managerPreview_ = nullptr;
    QPlainTextEdit *managerRemark_ = nullptr;
    QLineEdit *managerAlias_ = nullptr;
    HotkeyEdit *managerHotkey_ = nullptr;
    QPushButton *managerRevert_ = nullptr;
    QPushButton *managerAdd_ = nullptr;
    QWidget *managerEditor_ = nullptr;
    QPersistentModelIndex managerEditorIndex_;
    struct ManagerDraft { QPersistentModelIndex index; QString text, remark, alias, hotkey; };
    QList<ManagerDraft> managerDrafts_;
    QJsonArray managerUnmatchedDrafts_;
    QJsonObject managerRecoveredNewDraft_;
    bool managerDraftsRestored_ = false;
    void persistManagerDrafts();
    void restoreManagerDrafts();
    bool managerLoading_ = false;
    bool managerSwitchingNew_ = false;
    QPushButton *floatingBall_ = nullptr;
    void selectManagerExisting(const QModelIndex &index);
    bool managerNew_ = false;
    QString managerNewGroup_;
    QPersistentModelIndex managerInsertAfter_;
    void updateManagerDraft();
    void loadManagerEditor();
    void saveManagerEditor();
    void revertManagerEditor();
    bool canCloseManager();
    void openManagerEdit(QListWidgetItem *item);
    void openManagerAdd(const QString &group,int after=-1);
    QLabel *managerInfo_ = nullptr;
    QLabel *managerEditorTitle_ = nullptr;
    QLabel *managerEmptyTitle_ = nullptr;
    QLabel *managerEmptyHint_ = nullptr;
    QStackedWidget *managerEditorPages_ = nullptr;
    QLabel *managerDraftStatus_ = nullptr;
    QPushButton *managerRetryDraft_ = nullptr;
    QLabel *managerCount_ = nullptr;
    QPushButton *editSelected_ = nullptr;
    QPushButton *favoriteSelected_ = nullptr;
    QPushButton *deleteSelected_ = nullptr;
    QPushButton *moveSelected_ = nullptr;
    void ensureManager();
    void refreshManager(bool rebuildGroups=false,const QString &preferredGroup=QString());
    QListWidgetItem *managerSelection() const;

    bool managingPhrases_ = false;
    void setPhraseManagement(bool enabled);
    void updatePhraseActions();
    QList<QListWidgetItem *> managerSelectedPhrases() const;
    void moveManagerSelection();
    QTimer *phraseStatsTimer_ = nullptr;
    void showFrequentMenu();
    void syncGroupTabs();
    int phraseScope_ = 0;
    bool checkedGroupMove_ = false;
    void setPhraseScope(int scope);
    void ensureQuickSearchPalette();
    void refreshQuickSearchPalette();
    void updateQuickSearchPreview();
    void acceptQuickSearchPalette();
    void cancelQuickSearchPalette(bool restoreFocus);
    QAction *favoriteAction_ = nullptr;
    QPointer<QWidget> vaultPage_;
    bool vaultMode_ = false;
    void leaveVaultPage();




    QMenu phraseMenu_;
    QAction *editAction_ = nullptr;
    QAction *addAfterAction_ = nullptr;
    QAction *pickTextAction_ = nullptr;
    QMenu *moveMenu_ = nullptr;
    QAction *deleteAction_ = nullptr;
    bool bringEditorForward();
    bool restoreMainAfterManager_ = false;
    bool hasBlockingWindowExcept(const QWidget *allowedWindow) const;
    QList<QPointer<QWidget>> auxiliaryWindows_;
    QPointer<QWidget> settingsWindow_;

    bool searchMode_ = false;
    bool quickSearchMode_ = false; // 快捷面板打开期间临时跨全部分组过滤
    QuickSearchPalette *quickPalette_ = nullptr;
    bool quickPaletteActive_ = false;
    QPointer<QTimer> pendingQuickOutput_;
    bool quickPaletteWasMainSearchMode_ = false;
    QString quickPalettePreviousSearchText_;
    QPersistentModelIndex quickPalettePreviousSelection_;
    void *quickPaletteForegroundBefore_ = nullptr; // HWND
    void *foregroundBeforeSearch_ = nullptr; // HWND
    quintptr searchFocusBefore_=0, quickFocusBefore_=0;
    unsigned long searchPidBefore_=0, quickPidBefore_=0;
};

// 主窗口显示时用低级键盘钩子做键盘浏览（主窗口不抢焦点，收不到正常按键）：
// 角标键输出对应短语，↑↓←→ 浏览，Enter 输出选中项，Esc 收起，` 切换钉住，Tab 进入搜索。
// 钉住窗口时角标键/回车/方向键可以按设置放行给前台程序。
namespace BrowseHook {

// 搜索模式下不装
void start();
void stop();
// 用户快捷键钩子重装后跟着重装，重新排回它前面（低级钩子后装的先执行）。本来没装就保持不装。
void reinstallIfActive();

} // namespace BrowseHook
