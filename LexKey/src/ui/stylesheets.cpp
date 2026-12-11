#include "ui/stylesheets.h"

namespace StyleSheets {

const char *const kApp = R"(
/* Shared control rules. Font and palette inheritance stay in Qt. */
QWidget { color: #182334; }
QPushButton { min-height: 26px; padding: 3px 10px; border: 1px solid #d8dee8; border-radius: 6px; background: #ffffff; }
QPushButton:hover { background: #f4f7fb; border-color: #c7d0dc; }
QPushButton:pressed { background: #e9eff7; }
QPushButton:disabled { color: #9aa3af; background: #f6f7f9; border-color: #e6e9ee; }
QLineEdit, HotkeyEdit, QPlainTextEdit, QTextEdit { padding: 5px 8px; border: 1px solid #d8dee8; border-radius: 7px; background: #ffffff; selection-background-color: #cfe4fb; }
QLineEdit { placeholder-text-color: #5d6b7a; }
QLineEdit:focus, HotkeyEdit:focus, QPlainTextEdit:focus, QTextEdit:focus { border-color: #4388c8; }
QMenu { border: 1px solid #d8dee8; border-radius: 7px; padding: 4px; background: #ffffff; }
QMenu::item { padding: 7px 14px; border-radius: 5px; }
QMenu::item:selected { background: #eaf3fc; color: #145b99; }
QLabel { background: transparent; }
QCheckBox { spacing: 7px; }
QCheckBox::indicator { width: 17px; height: 17px; border: 1px solid #74859b; border-radius: 4px; background: white; }
QCheckBox::indicator:checked { background: #0757a1; border-color: #03427f; image: url(:/icons/check-white.svg); }
QCheckBox::indicator:checked:hover { background: #034985; }
QCheckBox::indicator:unchecked:hover { border-color: #0757a1; background: #eaf3fc; }
QCheckBox::indicator:disabled { background: #e3e7ec; border-color: #a9b2bf; }
QCheckBox::indicator:checked:disabled { background: #839ab4; border-color: #839ab4; image: url(:/icons/check-white.svg); }
QScrollBar:vertical { width: 10px; margin: 2px; background: transparent; }
QScrollBar::handle:vertical { min-height: 28px; border-radius: 4px; background: #c8d0da; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }
QPushButton#iconButton { border: 1px solid transparent; padding: 0px; background: transparent; }
QPushButton#iconButton:hover { background: #e5eaf0; }
QPushButton#iconButton:focus { border-color: #1768b0; }
QPushButton#phrasePageTab,QPushButton#vaultPageTab {
    background: transparent; border: none; border-bottom: 2px solid transparent;
    border-radius: 0px; padding: 3px 7px;
}
QPushButton#phrasePageTab:hover:!checked,QPushButton#vaultPageTab:hover:!checked { background: #e5eaf0; }
QPushButton#phrasePageTab:checked,QPushButton#vaultPageTab:checked {
    border-bottom-color: #1768b0; color: #145b99; font-weight: 600;
}
QPushButton#phraseAction,QPushButton#phraseFrequent,QPushButton#phraseManage {
    background: transparent; border: 1px solid transparent; padding: 3px 6px;
}
QPushButton#phraseAction:hover,QPushButton#phraseFrequent:hover,QPushButton#phraseManage:hover {
    background: #e5eaf0;
}
QWidget#quickPhraseSurface QPushButton#phraseAction { color: #145b99; background: #eaf3fc; border-color: #c5daee; font-weight: 600; }
QWidget#quickPhraseSurface QPushButton#phraseAction:hover { background: #dcecfb; }
QPushButton#phraseManage:checked,QPushButton[scopeButton="true"]:checked { background: #dceaf7; color: #145b99; }
QPushButton#groupButton { padding: 1px 4px 1px 20px; text-align: left; }
QTabBar#phraseGroupTabs::tab { padding: 4px 7px; margin-right: 1px; border: none; border-bottom: 2px solid transparent; }
QTabBar#phraseGroupTabs::tab:selected { background: #e0eaf6; border-bottom-color: #1768b0; color: #145b99; }
QTabBar#phraseGroupTabs::tab:hover:!selected { background: #e5eaf0; }
QListWidget, QDialog#phraseManagerWindow QListView {
    border: 1px solid #d9dfe5; padding: 0px;
}
QListWidget::item,QDialog#phraseManagerWindow QListView::item {
    border: none; padding: 3px 5px; margin: 0px;
}
QListWidget::item:hover:!selected,QDialog#phraseManagerWindow QListView::item:hover:!selected { background: #eff3f7; }
QListWidget::item:selected,QDialog#phraseManagerWindow QListView::item:selected { background: #e0edf9; color: #145b99; }
QWidget#quickPhraseSurface { background: #f7f9fc; border: 1px solid #e2e7ee; border-radius: 10px; }
QWidget#quickPhraseSurface QListWidget { border: 1px solid #e2e7ee; border-radius: 8px; background: #ffffff; outline: none; }
QWidget#quickPhraseSurface QListWidget::item { padding: 7px 9px; border-bottom: 1px solid #f0f2f5; }
QWidget#quickPhraseSurface QListWidget::item:selected { background: #eaf3fc; color: #145b99; }
QWidget#quickPhraseSurface QLineEdit { min-height: 30px; }
QWidget#quickPhraseSurface QPushButton#phraseManage { min-height: 30px; border-color: #d8dee8; background: #ffffff; }
QWidget#quickPhraseSurface QPushButton#phraseManage:checked { background: #eaf3fc; border-color: #9fc4e7; color: #145b99; }
QDialog#phraseManagerWindow { background: #f8fafc; }
QDialog#phraseManagerWindow QLabel#managerTitle { color: #17283d; font-size: 21px; font-weight: 700; }
QDialog#phraseGroupDialog,QDialog#batchEditDialog,QDialog#batchAddDialog { background: #f7f9fc; }
QDialog#phraseGroupDialog QGroupBox { background: #ffffff; border: 1px solid #d8e2ee; border-radius: 8px; margin-top: 0.8em; }
QDialog#phraseGroupDialog QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 5px; color: #415572; background: #f7f9fc; }
QDialog#phraseGroupDialog QSpinBox {
    min-height: 24px; padding: 3px 31px; border: 1px solid #d8dee8; border-radius: 7px; background: #ffffff;
}
QDialog#phraseGroupDialog QSpinBox:focus { border-color: #4388c8; }
QDialog#phraseGroupDialog QSpinBox QLineEdit { border: none; padding: 0; background: transparent; }
QDialog#phraseGroupDialog QSpinBox::up-button { subcontrol-origin: border; subcontrol-position: center right; width: 28px; height: 28px; border-left: 1px solid #e2e8f0; }
QDialog#phraseGroupDialog QSpinBox::down-button { subcontrol-origin: border; subcontrol-position: center left; width: 28px; height: 28px; border-right: 1px solid #e2e8f0; }
QDialog#phraseGroupDialog QSpinBox::up-button:hover,QDialog#phraseGroupDialog QSpinBox::down-button:hover { background: #eaf2fb; }
QDialog#phraseGroupDialog QSpinBox::up-arrow { image: url(:/icons/step-up.svg); width: 14px; height: 14px; }
QDialog#phraseGroupDialog QSpinBox::down-arrow { image: url(:/icons/step-down.svg); width: 14px; height: 14px; }
QDialog#phraseGroupDialog QSpinBox::up-arrow:off,QDialog#phraseGroupDialog QSpinBox::down-arrow:off { width: 10px; height: 10px; }
QDialog#batchEditDialog QListWidget,QDialog#batchAddDialog QListWidget { background: #ffffff; border: 1px solid #d8e2ee; border-radius: 7px; outline: none; }
QDialog#batchEditDialog QListWidget::item,QDialog#batchAddDialog QListWidget::item { padding: 5px 8px; }
QDialog#batchEditDialog QListWidget::item:selected,QDialog#batchAddDialog QListWidget::item:selected { background: #e7f1fb; color: #145b99; }
QDialog#batchEditDialog QLabel#managerTitle,QDialog#batchAddDialog QLabel#managerTitle { color: #17283d; font-size: 20px; font-weight: 700; }
QLabel#batchMeta,QLabel#batchPhraseCount,QWidget#batchEmpty QLabel { color: #53667c; }
QWidget#batchEmpty { background: #ffffff; border: 1px solid #d8e2ee; border-radius: 8px; }
QPushButton#batchImportConfirm:enabled,QPushButton#batchReplaceConfirm:enabled,QPushButton#phraseGroupSave:enabled,QPushButton#batchPhraseSave:enabled { background: #1768b0; border-color: #1768b0; color: #ffffff; }
QDialog#phraseManagerWindow QLabel#managerSubtitle { color: #66768a; font-size: 12px; }
QLabel#managerEditorTitle,QLabel#managerEmptyTitle { color: #17283d; font-weight: 600; }
QLabel#managerEditorInfo,QLabel#managerEmptyHint { color: #53667c; }
QFrame#managerEditorEmpty { border: 1px solid #e0e6ef; border-radius: 8px; background: #ffffff; }
QDialog#phraseManagerWindow QPushButton#managerAdd { background: #1768b0; border-color: #1768b0; color: white; font-weight: 600; }
QDialog#phraseManagerWindow QPushButton#managerAdd:hover { background: #125991; }
QDialog#phraseManagerWindow QListView { border: 1px solid #e0e6ef; border-radius: 8px; background: #ffffff; outline: none; }
QDialog#phraseManagerWindow QListView::item { padding: 7px 9px; }
QDialog#phraseManagerWindow QListView::item:selected { background: #e7f1fb; color: #145b99; }
QDialog#phraseManagerWindow QSplitter::handle { background: #edf1f6; width: 6px; }
QDialog#phraseManagerWindow QLineEdit,QDialog#phraseManagerWindow QPlainTextEdit,QWidget#quickPhraseSurface QLineEdit,QWidget#vaultPage QLineEdit,QDialog#vaultManager QLineEdit { border: 1px solid #d8dee8; border-radius: 7px; background: #ffffff; }
QDialog#phraseManagerWindow QLineEdit:focus,QDialog#phraseManagerWindow QPlainTextEdit:focus,QWidget#quickPhraseSurface QLineEdit:focus,QWidget#vaultPage QLineEdit:focus,QDialog#vaultManager QLineEdit:focus { border-color: #4388c8; }
QDialog#phraseManagerWindow QPushButton#managerEdit,QWidget#vaultPage QPushButton#vaultPrimary,QDialog#vaultManager QPushButton#vaultPrimary {
    background: #1768b0; color: white; border: 1px solid #1768b0; border-radius: 6px;
}
QDialog#phraseManagerWindow QPushButton#managerEdit:disabled,QWidget#vaultPage QPushButton#vaultPrimary:disabled,QDialog#vaultManager QPushButton#vaultPrimary:disabled {
    background: #e5e8ec; color: #646b72; border-color: #d5d9dd;
}
QDialog#vaultManager { background: #f8fafc; } QDialog#vaultManager QListWidget,QWidget#vaultPage QListWidget#vaultQuickList { border: 1px solid #e0e6ef; border-radius: 8px; background: #ffffff; } QDialog#vaultManager QSplitter::handle { background: #edf1f6; width: 6px; } QWidget#vaultPage QLabel#vaultStatus,QWidget#vaultPage QLabel#vaultTarget { padding: 2px 0px; }
QWidget#vaultPage QLabel#vaultEmpty { border: 1px solid #e0e6ef; border-radius: 8px; background: #ffffff; color: #46556a; padding: 12px; }
QWidget#vaultPage QLabel#vaultTarget { color: #46556a; }
QWidget#vaultPage QPushButton#vaultLock { padding: 3px 9px; }
QWidget#vaultEntryRow { background: transparent; }
QWidget#vaultPage QPushButton#vaultEntryName { border: none; text-align: left; background: transparent; padding: 0px 4px; }
QWidget#vaultPage QPushButton#vaultFavorite { border: 1px solid #e1e5e9; background: #ffffff; color: #66768a; padding: 0px; font-weight: 700; font-size: 19px; }
QWidget#vaultPage QPushButton#vaultFavorite:checked { border-color: #d59b27; background: #ffe39a; color: #905000; }
QWidget#vaultPage QPushButton#vaultFavorite:hover { border-color: #bd8423; background: #fff0c7; }
QWidget#vaultPage QPushButton#vaultDanger,QDialog#vaultManager QPushButton#vaultDanger { color: #a32635; }
)";

const char *const kGroupPanel = R"(
/* 顶层窗口的圆角由 DWM 切（GroupPanelWindow::prepareNativeFrame），这里画圆角四角会露出桌面；分组四周的留白靠分组自己的 2px 外边距 */
QListWidget#groupPanel{
    border-radius: 0px;
    border: none;
    padding: 0px;
}
QListWidget#groupPanel::item{
    color: #323130;
}
QListWidget#groupPanel::item:selected{
    color: #005a9e;
}
)";

const char *const kSettings = R"(
/* Native settings controls; section headings and navigation. */
QWidget#settingsWindow { background: #f7f9fc; color: #253244; }
QWidget#settingsWindow QTabWidget::pane { border: 1px solid #e0e6ef; border-radius: 9px; background: #f8fafc; }
QWidget#settingsWindow QTabBar::tab { min-width: 76px; padding: 10px 16px; margin-right: 3px; border: none; border-bottom: 3px solid transparent; background: transparent; color: #66768a; }
QWidget#settingsWindow QTabBar::tab:selected { border-bottom-color: #1768b0; color: #145b99; font-weight: 600; }
QWidget#settingsWindow QTabBar::tab:hover:!selected { background: #eaf0f7; border-radius: 5px; }
QWidget#settingsWindow QWidget#settingsPage { background: #f8fafc; }
QWidget#settingsWindow QGroupBox { background: #ffffff; border: 1px solid #e0e6ef; border-radius: 9px; margin-top: 1.3em; padding-top: 3px; }
QWidget#settingsWindow QGroupBox::title { subcontrol-origin: margin; left: 14px; padding: 0px 6px; color: #253d59; font-weight: 600; background: #f8fafc; }
QWidget#settingsWindow QLabel#settingsFontPreview { background: #f7f9fc; border: 1px solid #e0e6ef; border-radius: 6px; padding: 10px; }
QWidget#settingsWindow QLabel#settingsHint { color: #4b5c70; }
QWidget#settingsWindow QLineEdit,QWidget#settingsWindow QComboBox { padding: 3px 10px; }
QWidget#settingsWindow QSpinBox { padding: 3px 6px; }
QWidget#settingsWindow QSpinBox::up-button { subcontrol-origin: border; subcontrol-position: center right; width: 26px; border: none; border-left: 1px solid #dde6ef; background: #f4f7fa; }
QWidget#settingsWindow QSpinBox::down-button { subcontrol-origin: border; subcontrol-position: center left; width: 26px; border: none; border-right: 1px solid #dde6ef; background: #f4f7fa; }
QWidget#settingsWindow QSpinBox::up-button:hover,QWidget#settingsWindow QSpinBox::down-button:hover { background: #e4eef8; }
QWidget#settingsWindow QSpinBox::up-button:pressed,QWidget#settingsWindow QSpinBox::down-button:pressed { background: #d6e7f7; }
QWidget#settingsWindow QSpinBox::up-arrow { image: url(:/icons/step-up.svg); width: 14px; height: 14px; }
QWidget#settingsWindow QSpinBox::down-arrow { image: url(:/icons/step-down.svg); width: 14px; height: 14px; }
QWidget#settingsWindow QSpinBox::up-arrow:disabled,QWidget#settingsWindow QSpinBox::down-arrow:disabled,
QWidget#settingsWindow QSpinBox::up-arrow:off,QWidget#settingsWindow QSpinBox::down-arrow:off { width: 10px; height: 10px; }
QWidget#settingsWindow QSpinBox QLineEdit,QWidget#settingsWindow QComboBox QLineEdit { border: none; padding: 0px; background: transparent; }
QWidget#settingsWindow QComboBox:focus,QWidget#settingsWindow QSpinBox:focus { border-color: #4388c8; }
QWidget#settingsWindow QComboBox QAbstractItemView { border: 1px solid #d8dee8; background: #ffffff; selection-background-color: #eaf3fc; selection-color: #145b99; }
QWidget#settingsWindow QPushButton { min-height: 28px; padding: 4px 12px; border: 1px solid #d8dee8; border-radius: 6px; background: #ffffff; }
QWidget#settingsWindow QPushButton:hover { background: #edf3f9; }
QWidget#settingsWindow QPushButton#settingsApplyButton { background: #1768b0; color: #ffffff; border-color: #1768b0; }
QWidget#settingsWindow QPushButton#settingsApplyButton:disabled { background: #e8edf3; color: #8592a1; border-color: #e0e6ef; }
)";

} // namespace StyleSheets
