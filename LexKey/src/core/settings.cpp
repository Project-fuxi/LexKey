#include "core/settings.h"

#include "core/files.h"
#include "core/version.h"

#include <QApplication>
#include <QTranslator>
#include <QHash>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QScreen>
#include <QTimer>

namespace {

// Localized Qt standard controls even when an external Qt translation catalog is absent.
class ChineseControls final : public QTranslator {
public:
    using QTranslator::QTranslator;
    bool isEmpty() const override{return false;}
    QString translate(const char *context,const char *source,const char *,int) const override{
        const QString c=QString::fromUtf8(context);
        if(c!="QPlatformTheme"&&c!="QDialogButtonBox"&&c!="QMessageBox"&&c!="QFileDialog"&&c!="QWidgetTextControl"&&c!="QLineEdit"&&c!="QInputDialog"&&c!="QFontDialog"&&c!="QColorDialog"&&c!="QShortcut")return {};
        static const QHash<QString,QString> words={
            {"OK","确定"},{"Ok","确定"},{"Yes","是"},{"&Yes","是"},{"No","否"},{"&No","否"},{"Cancel","取消"},
            {"Save","保存"},{"&Save","保存"},{"Save All","全部保存"},{"Yes to All","全部是"},{"No to All","全部否"},
            {"Open","打开"},{"&Open","打开"},{"Close","关闭"},{"&Close","关闭"},{"Discard","放弃"},
            {"Apply","应用"},{"Reset","重置"},{"Restore Defaults","恢复默认值"},{"Help","帮助"},{"Retry","重试"},
            {"Ignore","忽略"},{"Abort","中止"},{"Back","返回"},{"Next","下一步"},{"Finish","完成"},
            {"Show Details...","显示详情..."},{"Hide Details...","隐藏详情..."},{"Copy","复制"},{"&Copy","复制"},
            {"Cut","剪切"},{"&Cut","剪切"},{"Paste","粘贴"},{"&Paste","粘贴"},{"Undo","撤销"},{"&Undo","撤销"},
            {"Redo","重做"},{"&Redo","重做"},{"Delete","删除"},{"Select All","全选"},{"Select &All","全选"},
            {"File name:","文件名："},{"Files of type:","文件类型："},{"Look in:","查找位置："},{"Save in:","保存位置："},
            {"File &name:","文件名："},{"Files of &type:","文件类型："},{"Look &in:","查找位置："},
            {"New Folder","新建文件夹"},{"Create New Folder","新建文件夹"},{"List View","列表视图"},{"Detail View","详细信息"},
            {"Parent Directory","上一级目录"},{"All Files (*)","所有文件 (*)"},{"All Files (*.*)","所有文件 (*.*)"},
            {"Name","名称"},{"Size","大小"},{"Type","类型"},{"Date Modified","修改日期"},{"Directory","目录"},
            {"Open File","打开文件"},{"Save As","另存为"},{"Choose Directory","选择目录"},{"Show hidden files","显示隐藏文件"},
            {"Font","字体"},{"Font style","字形"},{"Size:","大小："},{"Sample","示例"},{"Effects","效果"},
            {"Regular","常规"},{"Bold","粗体"},{"Italic","斜体"},{"Underline","下划线"},{"Strikeout","删除线"},
            {"Writing System","书写系统"},{"Color","颜色"},{"Basic colors","基本颜色"},{"Custom colors","自定义颜色"},
            {"Add to Custom Colors","添加到自定义颜色"}
        };
        const QString key=QString::fromUtf8(source);
        if(words.contains(key))return words.value(key);
        const auto plain=QString(key).remove('&');
        return words.value(plain);
    }
};
void installChineseControls(){
    auto *app=QCoreApplication::instance();
    if(app){auto *tr=new ChineseControls(app);app->installTranslator(tr);}
}
Q_COREAPP_STARTUP_FUNCTION(installChineseControls)

QJsonObject g_values;
bool g_writesFrozen = false;
QTimer *g_saveTimer = nullptr;
const int kSaveLaterDelayMs = 500;

bool boolValue(const char *key, bool fallback) {
    return g_values.value(key).toBool(fallback);
}

int intValue(const char *key, int fallback) {
    return g_values.value(key).toInt(fallback);
}

void setValue(const char *key, const QJsonValue &value) {
    g_values[key] = value;
}

// 2.1.0 以前的 config.json 用拼音和几个含义不清的键名，2.1.0 起改成现在的名字
struct RenamedKey {
    const char *oldKey;
    const char *newKey;
};
const RenamedKey kRenamedKeys[] = {
    {"hotkey", SettingsKey::Hotkey},
    {"zhiding", SettingsKey::AlwaysOnTop},
    {"delay", SettingsKey::OutputDelay},
    {"width", SettingsKey::MainWidth},
    {"height", SettingsKey::MainHeight},
    {"gundong", SettingsKey::ScrollStep},
    {"fenzu_yanshi", SettingsKey::GroupPanelDelay},
    {"fenzu_shouxuan_diyitiao", SettingsKey::SelectFirstOnGroupSwitch},
    {"fenzu_changxian", SettingsKey::GroupPanelAlwaysVisible},
    {"anquanqu_xiangsu", SettingsKey::ScrollSafePixels},
    {"fenzu_anquanqu_xiangsu", SettingsKey::GroupPanelSafePixels},
    {"jiaobiao", SettingsKey::BadgeTopLeft},
    {"ziqidong", SettingsKey::AutoStart},
    {"guanliyuan", SettingsKey::RunAsAdmin},
    {"tudingflag", SettingsKey::Pinned},
    {"qidong_jiancha_gengxin", SettingsKey::CheckUpdatesOnStartup},
    {"hulve_banben", SettingsKey::IgnoredVersion},
    {"shezhichuangkou_w", SettingsKey::SettingsWindowWidth},
    {"shezhichuangkou_h", SettingsKey::SettingsWindowHeight},
    {"chuangkou_x", "main_window_x"},
    {"chuangkou_y", "main_window_y"},
    {"shezhichuangkou_x", "settings_window_x"},
    {"shezhichuangkou_y", "settings_window_y"},
    {"tianjiachuangkou_x", "add_phrase_window_x"},
    {"tianjiachuangkou_y", "add_phrase_window_y"},
    {"xiugaichuangkou_x", "edit_phrase_window_x"},
    {"xiugaichuangkou_y", "edit_phrase_window_y"},
};

// 更早的版本里含义不同的键，不能直接改名，见 Settings::upgrade
const char *const kLegacyAutoStartAsAdmin = "ziqidong_guanliyuan";
const char *const kLegacyBadgeKeyInputPhrase = "badge_key_input_phrase_when_pinned";
const char *const kLegacyEnterKeyInputPhrase = "enter_key_input_phrase_when_pinned";
const char *const kLegacyScrollSafeRows = "anquanqu_hangshu";

QJsonObject defaults() {
    using namespace SettingsKey;
    const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
    const int centerX = screen.x()+qMax(0,(screen.width()-420)/2);
    const int centerY = screen.y()+qMax(0,(screen.height()-500)/2);
    const int besideX = screen.x()+qMax(0,qMin(screen.width()-620,centerX-screen.x()+440));
    const int settingsWidth=qBound(620,screen.width()-64,1477);
    const int settingsHeight=qBound(576,screen.height()-64,881);
    QJsonObject c;
    c[Hotkey] = "Ctrl+Alt+Space";
    c[AlwaysOnTop] = true;
    c[CloseToTray] = true;
    c[AskBeforeClose] = false;
    c[OutputDelay] = 200;
    c[DirectTextInput] = false;
    c[MainWidth] = 420;
    c[MainHeight] = 500;
    c[DefaultItemHeight] = 32;
    c[ItemPaddingHorizontal] = 16;
    c[ItemPaddingVertical] = 4;
    c[ScrollStep] = 10;
    c[GroupPanelDelay] = 1500;
    c[SelectFirstOnGroupSwitch] = true;
    c[GroupPanelAlwaysVisible] = false;
    c[GroupPanelHoverSwitch] = false;
    c[ScrollSafePixels] = 60;
    c[GroupPanelSafePixels] = 50; // 比一个分组略多一点
    c[BadgeTopLeft] = false;
    c[BadgeKeyPassthrough] = true;
    c[EnterKeyPassthrough] = true;
    c[ArrowKeyPassthrough] = true;
    c[BadgeKeyCtrl] = false; // Ctrl+角标会顶掉前台程序的 Ctrl+C、Ctrl+V 之类，默认不开
    c[EnterKeyCtrl] = false;
    c[ArrowKeyCtrl] = false;
    c[AutoStart] = false;
    c[RunAsAdmin] = false;
    c[Pinned] = true;
    auto setPos = [&c](WindowSlot slot, int x, int y) {
        const QString prefix = Settings::windowKeyPrefix(slot);
        c[prefix + "_x"] = x;
        c[prefix + "_y"] = y;
    };
    setPos(WindowSlot::Main, centerX, centerY);
    setPos(WindowSlot::Settings,screen.x()+qMax(0,(screen.width()-settingsWidth)/2),screen.y()+qMax(0,(screen.height()-settingsHeight)/2));
    setPos(WindowSlot::AddPhrase, besideX, centerY);
    setPos(WindowSlot::EditPhrase, besideX, centerY);
    c[SettingsWindowWidth] = settingsWidth;
    c[SettingsWindowHeight] = settingsHeight;
    c[CheckUpdatesOnStartup] = false;
    c[IgnoredVersion] = "";
    c[ToolTipDelay] = 0;
    c[CaptureHotkey] = ""; // 默认不启用，免得占掉别的程序的快捷键
    c[SearchOnSummon] = false;
    c[FloatingBall] = false;
    c[ManagerShowBody] = false;
    c[StopOutputOnSwitch] = true; // 短语里用 <press Alt+Tab> 之类故意切窗口的人自己去设置里关掉
    c[EnhancedHotkey] = false;
    c[UiFontFamily] = "";
    c[UiFontSize] = 13;
    c["ui_typography_revision"] = 1;
    c[Version] = kAppVersion;
    return c;
}

} // namespace

void Settings::load() {
    if (DataFile::readObject(Paths::settingsFile(), g_values)) {
        const auto previous=g_values;
        upgrade(g_values);
        if(previous!=g_values)save();
        return;
    }
    g_values = defaults();
    save();
}

void Settings::upgrade(QJsonObject &c) {
    using namespace SettingsKey;
    for (const RenamedKey &renamed : kRenamedKeys) {
        if (!c.contains(renamed.oldKey)) continue;
        // 不能写 c[new] = c[old]：QJsonValueRef 记的是下标，插入新键会让指向老键的那个错位
        if (!c.contains(renamed.newKey)) c.insert(renamed.newKey, c.value(renamed.oldKey));
        c.remove(renamed.oldKey);
    }

    auto fill = [&c](const char *key, const QJsonValue &value) {
        if (!c.contains(key)) c[key] = value;
    };
    fill(CloseToTray, false);
    fill(AskBeforeClose, true);
    fill(OutputDelay, 200);
    fill(DirectTextInput, false);
    fill(DefaultItemHeight, 32);
    fill(ItemPaddingHorizontal, 16);
    fill(ItemPaddingVertical, 4);
    fill(ScrollStep, 10);
    // 旧开关是“钉住时输入短语”，新开关是“钉住时不输入短语”，含义相反所以要取反；老字段不存在时新开关默认勾选
    fill(BadgeKeyPassthrough, !c[kLegacyBadgeKeyInputPhrase].toBool(false));
    fill(EnterKeyPassthrough, !c[kLegacyEnterKeyInputPhrase].toBool(false));
    fill(ArrowKeyPassthrough, true);
    fill(BadgeKeyCtrl, false);
    fill(EnterKeyCtrl, false);
    fill(ArrowKeyCtrl, false);
    c.remove(kLegacyBadgeKeyInputPhrase);
    c.remove(kLegacyEnterKeyInputPhrase);
    // 2.0.0 以前“以管理员权限开机自启”是一个开关，现在拆成了独立的“以管理员权限启动”
    fill(RunAsAdmin, c[kLegacyAutoStartAsAdmin].toBool(false));
    c.remove(kLegacyAutoStartAsAdmin);
    fill(SettingsWindowWidth, 620);
    fill(SettingsWindowHeight, 576);
    fill(GroupPanelDelay, 1500);
    fill(SelectFirstOnGroupSwitch, true);
    fill(GroupPanelAlwaysVisible, false);
    fill(GroupPanelHoverSwitch, false);
    // 2.0.2 及以前安全区按行数算，短语项高度一变就跟着变，现在改成固定像素。老默认的 1 行换成新默认，改过的按默认项高折算
    if (!c.contains(ScrollSafePixels) && c.value(kLegacyScrollSafeRows).isDouble() && c[kLegacyScrollSafeRows].toInt() != 1)
        c[ScrollSafePixels] = c[kLegacyScrollSafeRows].toInt() * c[DefaultItemHeight].toInt(40);
    fill(ScrollSafePixels, 60);
    c.remove(kLegacyScrollSafeRows);
    fill(GroupPanelSafePixels, 50);
    fill(CheckUpdatesOnStartup, false);
    fill(IgnoredVersion, "");
    fill(ToolTipDelay, 0);
    fill(CaptureHotkey, "");
    fill(SearchOnSummon, false);
    fill(FloatingBall, false);
    fill(ManagerShowBody, false);
    fill(StopOutputOnSwitch, true);
    fill(EnhancedHotkey, false);
    fill(UiFontFamily, "");
    if (!c.contains("ui_typography_revision")) {
        // Only migrate the previous default, not custom families or sizes.
        if (c.value(UiFontFamily).toString().trimmed().isEmpty() && c.value(UiFontSize).toInt(10) == 10)
            c[UiFontSize] = 11;
        c["ui_typography_revision"] = 1;
    }
    fill(UiFontSize, 11);
    c[Version] = kAppVersion; // 上面已经升级成当前格式了
}

bool Settings::save() {
    if (g_saveTimer) g_saveTimer->stop(); // 整份都写了，排着的延迟保存不用再写
    if (g_writesFrozen) return false;
    return DataFile::writeJson(Paths::settingsFile(), QJsonDocument(g_values));
}

void Settings::saveLater() {
    if (!g_saveTimer) {
        g_saveTimer = new QTimer(qApp);
        g_saveTimer->setSingleShot(true);
        g_saveTimer->setInterval(kSaveLaterDelayMs);
        QObject::connect(g_saveTimer, &QTimer::timeout, []() {
            save();
        });
    }
    g_saveTimer->start(); // 再次调用会重新计时，拖动期间只在停手后写一次
}

void Settings::flushPendingSave() {
    if (g_saveTimer && g_saveTimer->isActive()) save();
}

const QJsonObject &Settings::json() {
    return g_values;
}

void Settings::freezeWrites() {
    g_writesFrozen = true;
}

bool Settings::writesFrozen() {
    return g_writesFrozen;
}

QString Settings::windowKeyPrefix(WindowSlot slot) {
    switch (slot) {
    case WindowSlot::Main:
        return "main_window";
    case WindowSlot::Settings:
        return "settings_window";
    case WindowSlot::AddPhrase:
        return "add_phrase_window";
    case WindowSlot::EditPhrase:
        return "edit_phrase_window";
    }
    return QString();
}

QPoint Settings::windowPos(WindowSlot slot) {
    const QString prefix = windowKeyPrefix(slot);
    return QPoint(g_values.value(prefix + "_x").toInt(), g_values.value(prefix + "_y").toInt());
}

void Settings::setWindowPos(WindowSlot slot, const QPoint &pos) {
    const QString prefix = windowKeyPrefix(slot);
    g_values[prefix + "_x"] = pos.x();
    g_values[prefix + "_y"] = pos.y();
}

QString Settings::lastGroup(){return g_values.value("last_phrase_group").toString();}
void Settings::setLastGroup(const QString &value){setValue("last_phrase_group",value);}
QString Settings::hotkey() {
    return g_values.value(SettingsKey::Hotkey).toString();
}
void Settings::setHotkey(const QString &value) {
    setValue(SettingsKey::Hotkey, value);
}
bool Settings::askBeforeClose(){ return boolValue(SettingsKey::AskBeforeClose,true); }
void Settings::setAskBeforeClose(bool value){ setValue(SettingsKey::AskBeforeClose,value); }
bool Settings::closeToTray(){ return boolValue(SettingsKey::CloseToTray,false); }
void Settings::setCloseToTray(bool value){ setValue(SettingsKey::CloseToTray,value); }
bool Settings::alwaysOnTop() {
    return boolValue(SettingsKey::AlwaysOnTop, true);
}
void Settings::setAlwaysOnTop(bool value) {
    setValue(SettingsKey::AlwaysOnTop, value);
}
bool Settings::directTextInput() {
    return boolValue(SettingsKey::DirectTextInput, false);
}
void Settings::setDirectTextInput(bool value) {
    setValue(SettingsKey::DirectTextInput, value);
}
int Settings::outputDelayMs() {
    return intValue(SettingsKey::OutputDelay, 200);
}
void Settings::setOutputDelayMs(int value) {
    setValue(SettingsKey::OutputDelay, value);
}
int Settings::mainWidth() {
    return qBound(420,intValue(SettingsKey::MainWidth,420),2000);
}
void Settings::setMainWidth(int value) {
    setValue(SettingsKey::MainWidth,qBound(420,value,2000));
}
int Settings::mainHeight() {
    return qBound(340,intValue(SettingsKey::MainHeight,500),2000);
}
void Settings::setMainHeight(int value) {
    setValue(SettingsKey::MainHeight,qBound(340,value,2000));
}
int Settings::defaultItemHeight() {
    return intValue(SettingsKey::DefaultItemHeight, 32);
}
void Settings::setDefaultItemHeight(int value) {
    setValue(SettingsKey::DefaultItemHeight, value);
}
int Settings::itemPaddingHorizontal() {
    return intValue(SettingsKey::ItemPaddingHorizontal, 16);
}
void Settings::setItemPaddingHorizontal(int value) {
    setValue(SettingsKey::ItemPaddingHorizontal, value);
}
int Settings::itemPaddingVertical() {
    return intValue(SettingsKey::ItemPaddingVertical, 4);
}
void Settings::setItemPaddingVertical(int value) {
    setValue(SettingsKey::ItemPaddingVertical, value);
}
int Settings::scrollStep() {
    return intValue(SettingsKey::ScrollStep, 10);
}
void Settings::setScrollStep(int value) {
    setValue(SettingsKey::ScrollStep, value);
}
int Settings::groupPanelDelayMs() {
    return intValue(SettingsKey::GroupPanelDelay, 1500);
}
void Settings::setGroupPanelDelayMs(int value) {
    setValue(SettingsKey::GroupPanelDelay, value);
}
bool Settings::selectFirstOnGroupSwitch() {
    return boolValue(SettingsKey::SelectFirstOnGroupSwitch, true);
}
void Settings::setSelectFirstOnGroupSwitch(bool value) {
    setValue(SettingsKey::SelectFirstOnGroupSwitch, value);
}
bool Settings::groupPanelAlwaysVisible() {
    return boolValue(SettingsKey::GroupPanelAlwaysVisible, false);
}
void Settings::setGroupPanelAlwaysVisible(bool value) {
    setValue(SettingsKey::GroupPanelAlwaysVisible, value);
}
bool Settings::groupPanelHoverSwitch() {
    return boolValue(SettingsKey::GroupPanelHoverSwitch, false);
}
void Settings::setGroupPanelHoverSwitch(bool value) {
    setValue(SettingsKey::GroupPanelHoverSwitch, value);
}
int Settings::scrollSafePixels() {
    return intValue(SettingsKey::ScrollSafePixels, 60);
}
void Settings::setScrollSafePixels(int value) {
    setValue(SettingsKey::ScrollSafePixels, value);
}
int Settings::groupPanelSafePixels() {
    return intValue(SettingsKey::GroupPanelSafePixels, 50);
}
void Settings::setGroupPanelSafePixels(int value) {
    setValue(SettingsKey::GroupPanelSafePixels, value);
}
bool Settings::badgeTopLeft() {
    return boolValue(SettingsKey::BadgeTopLeft, false);
}
void Settings::setBadgeTopLeft(bool value) {
    setValue(SettingsKey::BadgeTopLeft, value);
}
bool Settings::badgeKeyPassthroughWhenPinned() {
    return boolValue(SettingsKey::BadgeKeyPassthrough, true);
}
void Settings::setBadgeKeyPassthroughWhenPinned(bool value) {
    setValue(SettingsKey::BadgeKeyPassthrough, value);
}
bool Settings::enterKeyPassthroughWhenPinned() {
    return boolValue(SettingsKey::EnterKeyPassthrough, true);
}
void Settings::setEnterKeyPassthroughWhenPinned(bool value) {
    setValue(SettingsKey::EnterKeyPassthrough, value);
}
bool Settings::arrowKeyPassthroughWhenPinned() {
    return boolValue(SettingsKey::ArrowKeyPassthrough, true);
}
void Settings::setArrowKeyPassthroughWhenPinned(bool value) {
    setValue(SettingsKey::ArrowKeyPassthrough, value);
}
bool Settings::badgeKeyCtrlWhenPinned() {
    return boolValue(SettingsKey::BadgeKeyCtrl, false);
}
void Settings::setBadgeKeyCtrlWhenPinned(bool value) {
    setValue(SettingsKey::BadgeKeyCtrl, value);
}
bool Settings::enterKeyCtrlWhenPinned() {
    return boolValue(SettingsKey::EnterKeyCtrl, false);
}
void Settings::setEnterKeyCtrlWhenPinned(bool value) {
    setValue(SettingsKey::EnterKeyCtrl, value);
}
bool Settings::arrowKeyCtrlWhenPinned() {
    return boolValue(SettingsKey::ArrowKeyCtrl, false);
}
void Settings::setArrowKeyCtrlWhenPinned(bool value) {
    setValue(SettingsKey::ArrowKeyCtrl, value);
}
bool Settings::autoStart() {
    return boolValue(SettingsKey::AutoStart, false);
}
void Settings::setAutoStart(bool value) {
    setValue(SettingsKey::AutoStart, value);
}
bool Settings::runAsAdmin() {
    return boolValue(SettingsKey::RunAsAdmin, false);
}
void Settings::setRunAsAdmin(bool value) {
    setValue(SettingsKey::RunAsAdmin, value);
}
bool Settings::pinned() {
    return boolValue(SettingsKey::Pinned, true);
}
void Settings::setPinned(bool value) {
    setValue(SettingsKey::Pinned, value);
}
bool Settings::checkUpdatesOnStartup() {
    return boolValue(SettingsKey::CheckUpdatesOnStartup, false);
}
void Settings::setCheckUpdatesOnStartup(bool value) {
    setValue(SettingsKey::CheckUpdatesOnStartup, value);
}
QString Settings::ignoredVersion() {
    return g_values.value(SettingsKey::IgnoredVersion).toString();
}
void Settings::setIgnoredVersion(const QString &value) {
    setValue(SettingsKey::IgnoredVersion, value);
}

QSize Settings::settingsWindowSize() {
    return QSize(intValue(SettingsKey::SettingsWindowWidth, 620), intValue(SettingsKey::SettingsWindowHeight, 576));
}

void Settings::setSettingsWindowSize(const QSize &value) {
    setValue(SettingsKey::SettingsWindowWidth, value.width());
    setValue(SettingsKey::SettingsWindowHeight, value.height());
}

QString Settings::captureHotkey() {
    return g_values.value(SettingsKey::CaptureHotkey).toString();
}
void Settings::setCaptureHotkey(const QString &value) {
    setValue(SettingsKey::CaptureHotkey, value);
}
bool Settings::floatingBall(){return boolValue(SettingsKey::FloatingBall,false);}
void Settings::setFloatingBall(bool value){setValue(SettingsKey::FloatingBall,value);}
QJsonObject Settings::floatingBallPlacement(){return g_values.value("floating_ball_placement").toObject();}
void Settings::setFloatingBallPlacement(const QPoint &pos,int edge){
    if(writesFrozen())return;
    g_values["floating_ball_placement"]=QJsonObject{{"x",pos.x()},{"y",pos.y()},{"edge",qBound(-1,edge,1)}};
    saveLater();
}
bool Settings::managerShowBody(){return boolValue(SettingsKey::ManagerShowBody,false);}
void Settings::setManagerShowBody(bool value){setValue(SettingsKey::ManagerShowBody,value);}
bool Settings::searchOnSummon() {
    return boolValue(SettingsKey::SearchOnSummon, false);
}
void Settings::setSearchOnSummon(bool value) {
    setValue(SettingsKey::SearchOnSummon, value);
}
bool Settings::stopOutputOnWindowSwitch() {
    return boolValue(SettingsKey::StopOutputOnSwitch, true);
}
void Settings::setStopOutputOnWindowSwitch(bool value) {
    setValue(SettingsKey::StopOutputOnSwitch, value);
}
int Settings::toolTipDelayMs() {
    return intValue(SettingsKey::ToolTipDelay, 0);
}
void Settings::setToolTipDelayMs(int value) {
    setValue(SettingsKey::ToolTipDelay, value);
}
bool Settings::enhancedHotkey() {
    return boolValue(SettingsKey::EnhancedHotkey, false);
}
void Settings::setEnhancedHotkey(bool value) {
    setValue(SettingsKey::EnhancedHotkey, value);
}
QString Settings::uiFontFamily() {
    const QString saved=g_values.value(SettingsKey::UiFontFamily).toString().trimmed();
    const auto families=QFontDatabase::families();
    if(!saved.isEmpty()&&families.contains(saved,Qt::CaseInsensitive))return saved;
    const QString preferred=QStringLiteral("Microsoft YaHei UI");
    for(const QString &family:families)
        if(family.compare(preferred,Qt::CaseInsensitive)==0)return family;
    return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
}
void Settings::setUiFontFamily(const QString &value) {
    setValue(SettingsKey::UiFontFamily,value.trimmed());
}
int Settings::uiFontSize() {
    return qBound(9,intValue(SettingsKey::UiFontSize,11),18);
}
void Settings::setUiFontSize(int value) {
    setValue(SettingsKey::UiFontSize,qBound(9,value,18));
}
void Settings::applyUiFont() {
    QFont font(uiFontFamily(),uiFontSize(),QFont::Medium);
    font.setStyle(QFont::StyleNormal);
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setHintingPreference(QFont::PreferFullHinting);
    QApplication::setFont(font);
}

bool Settings::readRunAsAdminFromFile() {
    QFile file(Paths::settingsFile());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return false; // 第一次运行，还没有配置文件
    return QJsonDocument::fromJson(file.readAll()).object().value(SettingsKey::RunAsAdmin).toBool(false);
}
