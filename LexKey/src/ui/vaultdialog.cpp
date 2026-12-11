#include "ui/vaultdialog.h"
#include "ui/stylesheets.h"
#include "core/vault.h"
#include "core/files.h"
#include "output/keyinjector.h"
#include "output/outputrunner.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QStackedWidget>
#include <QPixmap>
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#include <memory>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QShortcut>
#include <QStyledItemDelegate>
#include "ui/mainwindow.h"
#include <QMessageBox>
#include <QAbstractButton>
#include <QPushButton>
#include <QLabel>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QTemporaryDir>
#include <QPointer>
#include <QSignalBlocker>
#include <QUuid>
#include <QFileDialog>
#include <QRandomGenerator>
#include <QEvent>
#include <QApplication>
#include <QCheckBox>
#include <QScopedValueRollback>
#include <windows.h>
#include <wincrypt.h>

namespace {
class Dialog;
Dialog *current=nullptr;
QByteArray sessionMaster;
QByteArray sessionSeal;
QJsonArray sessionEntries;
constexpr int kIdleLockMs=5*60*1000;

QByteArray readBounded(const QString &path,qint64 maxBytes) {
    QFile file(path);
    if(maxBytes<=0||!file.open(QIODevice::ReadOnly)||file.size()>maxBytes)return {};
    const auto bytes=file.read(maxBytes+1);
    return file.error()==QFile::NoError&&bytes.size()<=maxBytes?bytes:QByteArray{};
}
QByteArray readSealedVault(const QString &path) {
    return readBounded(path,4*1024*1024+128);
}
QByteArray sealFingerprint(const QByteArray &bytes) {
    return bytes.isEmpty()?QByteArray{}:QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);
}
QString sessionProfile;
QPointer<QTimer> sessionExpiry;
bool rememberedSuppressed = false;
quint64 sessionGeneration=0;

QString vaultPath() { return Paths::dataDir() + QStringLiteral("/vault.qsv"); }
QString preferencesPath() { return Paths::dataDir() + QStringLiteral("/vault-preferences.json"); }
QString rememberedPath() { return Paths::dataDir() + QStringLiteral("/vault-login.dpapi"); }
QJsonObject preferences(bool *valid=nullptr) {
    const QFileInfo file(preferencesPath());
    if(!file.exists()&&!file.isSymLink()){if(valid)*valid=true;return {};}
    const auto bytes=file.isSymLink()?QByteArray{}:readBounded(preferencesPath(),64*1024);
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(bytes,&error);
    bool ok=!file.isSymLink()&&error.error==QJsonParseError::NoError&&doc.isObject();
    const auto values=doc.object();
    for(const auto *key:{"lock_on_switch","lock_on_close","lock_on_idle","auto_login"}){
        if(values.contains(QLatin1String(key))&&!values.value(QLatin1String(key)).isBool())ok=false;
    }
    if(valid)*valid=ok;
    if(ok)return values;
    // Never silently downgrade a damaged security policy or move the original aside.
    return {{"lock_on_switch",true},{"lock_on_close",true},{"lock_on_idle",true},{"auto_login",false}};
}
void clearSession() {
    ++sessionGeneration;
    if (sessionExpiry) sessionExpiry->stop();
    Vault::wipe(sessionMaster);
    sessionProfile.clear();
    sessionSeal.clear();
    sessionEntries=QJsonArray();
}
void cacheSession(const QByteArray &password,const QByteArray &seal,const QJsonArray &entries,int remainingMs) {
    clearSession();
    sessionProfile = vaultPath();
    sessionMaster = QByteArray(password.constData(), password.size());
    sessionSeal=seal;
    sessionEntries=entries;
    if (remainingMs<0) return;
    if (!sessionExpiry) {
        sessionExpiry = new QTimer(qApp);
        sessionExpiry->setSingleShot(true);
        QObject::connect(sessionExpiry, &QTimer::timeout, qApp, [] {
            clearSession();
            rememberedSuppressed = true;
        });
    }
    sessionExpiry->start(remainingMs);
}
bool forgetRemembered() {
    // Distinguish an absent credential from an inaccessible file. Do not follow
    // reparse points or change attributes to force deletion.
    const auto path=QDir::toNativeSeparators(rememberedPath());
    if(DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())))return true;
    const DWORD error=GetLastError();
    return error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND;
}
bool revokeRememberedBeforeVaultChange(){
    clearSession();
    rememberedSuppressed=true;
    return forgetRemembered();
}
bool storeRemembered(QByteArray &password) {
    if(password.isEmpty()||password.size()>4096)return false;
    DATA_BLOB input{DWORD(password.size()), reinterpret_cast<BYTE *>(password.data())};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"LexKey Vault", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    QString error;
    const QByteArray encrypted(reinterpret_cast<const char *>(output.pbData), qsizetype(output.cbData));
    LocalFree(output.pbData);
    return DataFile::writeAtomically(rememberedPath(), encrypted, error);
}
QByteArray readRemembered() {
    QByteArray encrypted=readBounded(rememberedPath(),8192);
    if(encrypted.isEmpty())return {};
    DATA_BLOB input{DWORD(encrypted.size()), reinterpret_cast<BYTE *>(encrypted.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};
    QByteArray password;
    if(output.pbData&&output.cbData>0&&output.cbData<=4096)
        password=QByteArray(reinterpret_cast<const char *>(output.pbData),qsizetype(output.cbData));
    if(output.pbData){SecureZeroMemory(output.pbData,output.cbData);LocalFree(output.pbData);}
    return password;
}
struct Target {
    HWND hwnd=nullptr, focus=nullptr;
    DWORD pid=0,thread=0;
    explicit Target(quintptr value){
        hwnd=reinterpret_cast<HWND>(value);
        thread=GetWindowThreadProcessId(hwnd,&pid);
        GUITHREADINFO g={};g.cbSize=sizeof(g);
        if(!hwnd||!thread||!pid||pid==GetCurrentProcessId()||!GetGUIThreadInfo(thread,&g)||!g.hwndFocus){hwnd=nullptr;return;}
        focus=g.hwndFocus;
    }
    bool matches() const {
        DWORD actual=0;
        if(!hwnd||GetForegroundWindow()!=hwnd||GetWindowThreadProcessId(hwnd,&actual)!=thread||actual!=pid) return false;
        GUITHREADINFO g={};g.cbSize=sizeof(g);
        return GetGUIThreadInfo(thread,&g)&&g.hwndFocus==focus;
    }
    QString title() const {
        wchar_t buf[256]={};
        if(!hwnd) return QStringLiteral("无有效输入目标");
        GetWindowTextW(hwnd,buf,256);return QString::fromWCharArray(buf);
    }
};
class QuickRowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
protected:
    void initStyleOption(QStyleOptionViewItem *option,const QModelIndex &index) const override {
        QStyledItemDelegate::initStyleOption(option,index);option->text.clear();
    }
};
class Dialog : public QDialog {
public:
    explicit Dialog(QWidget *parent,const Target &target,const QString &file=Paths::dataDir()+"/vault.qsv"):QDialog(parent),target_(target),path_(file){
        setWindowTitle(QStringLiteral("语钥 · 密码箱"));
        setObjectName("vaultPage");
        resize(460,560);
        auto *layout=new QVBoxLayout(this);
        layout->setContentsMargins(0,2,0,4);layout->setSpacing(8);
        auto *header=new QHBoxLayout;
        header->setSpacing(8);
        status_=new QLabel(this);status_->setObjectName("vaultStatus");
        status_->setWordWrap(true);status_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        header->addWidget(status_,1,Qt::AlignVCenter);
        rotateButton_=new QPushButton(QStringLiteral("修改主密码"),this);
        rotateButton_->setObjectName("vaultChangeMaster");
        rotateButton_->setAutoDefault(false);
        header->addWidget(rotateButton_,0,Qt::AlignVCenter);
        connect(rotateButton_,&QPushButton::clicked,this,[this]{changeMaster();});
        lockButton_=new QPushButton(QStringLiteral("锁定"),this);
        lockButton_->setObjectName("vaultLock");
        lockButton_->setToolTip(QStringLiteral("立即锁定密码箱"));
        lockButton_->setAccessibleName(QStringLiteral("立即锁定密码箱"));
        lockButton_->setAutoDefault(false);lockButton_->setDefault(false);
        header->addWidget(lockButton_,0,Qt::AlignVCenter);
        layout->addLayout(header);
        password_=new QLineEdit(this);password_->setEchoMode(QLineEdit::Password);password_->setMaxLength(512);
        password_->setPlaceholderText(QStringLiteral("输入主密码"));layout->addWidget(password_);
        passwordRules_ = new QLabel(QStringLiteral("新主密码至少 9 个字符，须包含字母、数字和特殊符号（例如 _）。空格不算特殊符号。"), this);
        passwordRules_->setWordWrap(true);
        layout->addWidget(passwordRules_);
        confirm_=new QLineEdit(this);confirm_->setEchoMode(QLineEdit::Password);confirm_->setMaxLength(512);
        confirm_->setPlaceholderText(QStringLiteral("再次输入主密码"));layout->addWidget(confirm_);
        remember_ = new QCheckBox(QStringLiteral("在此 Windows 账户记住我"), this);
        autoLogin_ = new QCheckBox(QStringLiteral("打开密码箱时自动解锁"), this);
        layout->addWidget(remember_);
        layout->addWidget(autoLogin_);
        remember_->setToolTip(QStringLiteral("在当前 Windows 账户下加密保存登录凭据；不是明文保存，也不能抵御同账户恶意进程。"));
        autoLogin_->setToolTip(QStringLiteral("已记住登录凭据时，打开密码箱自动尝试解锁。"));
        connect(remember_, &QCheckBox::toggled, autoLogin_, &QCheckBox::setEnabled);
        connect(remember_, &QCheckBox::toggled, this, [this](bool checked) {
            if (!checked) autoLogin_->setChecked(false);
        });
        unlock_=new QPushButton(this);unlock_->setObjectName("vaultPrimary");layout->addWidget(unlock_);
        restoreEmpty_=new QPushButton(QStringLiteral("恢复加密备份"),this);layout->addWidget(restoreEmpty_);
        connect(restoreEmpty_,&QPushButton::clicked,this,[this]{restoreVault();});
        panel_=new QWidget(this);auto *body=new QVBoxLayout(panel_);body->setContentsMargins(0,0,0,0);body->setSpacing(7);
        search_=new QLineEdit(panel_);search_->setPlaceholderText(QStringLiteral("搜索条目"));search_->setAccessibleName(QStringLiteral("搜索密码箱条目"));
        auto *searchRow=new QHBoxLayout;searchRow->addWidget(search_,1);
        favorites_=new QPushButton(QStringLiteral("收藏"),panel_);favorites_->setCheckable(true);favorites_->setProperty("scopeButton",true);
        searchRow->addWidget(favorites_);body->addLayout(searchRow);
        results_=new QStackedWidget(panel_);body->addWidget(results_,1);
        list_=new QListWidget(results_);list_->setMinimumHeight(84);results_->addWidget(list_);
        empty_=new QLabel(results_);empty_->setObjectName("vaultEmpty");
        empty_->setWordWrap(true);empty_->setAlignment(Qt::AlignCenter);
        results_->addWidget(empty_);
        list_->setObjectName("vaultQuickList");
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setUniformItemSizes(true);list_->setItemDelegate(new QuickRowDelegate(list_));
        connect(search_,&QLineEdit::textChanged,this,[this]{applyQuickFilter();});
        connect(favorites_,&QPushButton::toggled,this,[this]{applyQuickFilter();});
        manager_=new QDialog(this,Qt::Window);manager_->setObjectName("vaultManager");
        manager_->setWindowTitle(QStringLiteral("密码管理"));
        manager_->setMinimumSize(620,380);manager_->resize(820,520);
        auto *managerLayout=new QVBoxLayout(manager_);managerLayout->setContentsMargins(18,18,18,18);managerLayout->setSpacing(12);
        auto *splitter=new QSplitter(Qt::Horizontal,manager_);
        auto *navigation=new QWidget(splitter);auto *navLayout=new QVBoxLayout(navigation);navLayout->setContentsMargins(0,0,0,0);
        navLayout->addWidget(new QLabel(QStringLiteral("条目"),navigation));
        managerList_=new QListWidget(navigation);managerList_->setObjectName("vaultManagerList");
        managerList_->setMinimumWidth(160);managerList_->setUniformItemSizes(true);navLayout->addWidget(managerList_,1);
        auto *formPage=new QWidget(splitter);
        auto *management=new QVBoxLayout(formPage);management->setContentsMargins(8,0,0,0);management->setSpacing(10);
        management->addWidget(new QLabel(QStringLiteral("条目详情"),formPage));
        splitter->addWidget(navigation);splitter->addWidget(formPage);splitter->setSizes({210,470});
        managerLayout->addWidget(splitter,1);
        managerStatus_=new QLabel(manager_);managerStatus_->setWordWrap(true);managerLayout->addWidget(managerStatus_);
        auto *closeManager=new QPushButton(QStringLiteral("关闭"),manager_);
        closeManager->setAutoDefault(false);managerLayout->addWidget(closeManager,0,Qt::AlignRight);
        connect(closeManager,&QPushButton::clicked,manager_,&QDialog::reject);
        connect(manager_,&QDialog::finished,this,[this]{setManaging(false);});
        connect(managerList_,&QListWidget::currentRowChanged,this,[this](int row){
            if(!managing_||!unlocked_)return;
            if(list_->currentRow()!=row)list_->setCurrentRow(row);
            else load(row);
        });
        auto *form=new QFormLayout;form->setHorizontalSpacing(10);form->setVerticalSpacing(6);form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        name_=new QLineEdit(panel_);name_->setMaxLength(200);
        account_=new QLineEdit(panel_);account_->setMaxLength(2048);account_->setEchoMode(QLineEdit::Password);
        secret_=new QLineEdit(panel_);secret_->setMaxLength(8192);secret_->setEchoMode(QLineEdit::Password);
        form->addRow(QStringLiteral("名称"),name_);form->addRow(QStringLiteral("账号（可选）"),account_);form->addRow(QStringLiteral("密码 / API Key"),secret_);management->addLayout(form);
        auto *editRow=new QHBoxLayout;
        editSave_=new QPushButton(QStringLiteral("保存修改"),panel_);
        editDelete_=new QPushButton(QStringLiteral("删除"),panel_);
        editSave_->setObjectName("vaultPrimary");editDelete_->setObjectName("vaultDanger");
        editRow->addWidget(editDelete_);editRow->addStretch();editRow->addWidget(editSave_);
        management->addLayout(editRow);
        auto *targetLabel=new QLabel(target_.hwnd
            ? QStringLiteral("输入到：")+target_.title()
            : QStringLiteral("从输入框呼出语钥，可直接填入账号或密码。"),panel_);
        targetLabel->setObjectName("vaultTarget");targetLabel->setWordWrap(true);body->addWidget(targetLabel);
        auto *footer=new QHBoxLayout;
        auto *newEntry=new QPushButton(QStringLiteral("＋ 新建"),panel_);
        newEntry->setObjectName("vaultAddEntry");
        manageButton_=new QPushButton(QStringLiteral("管理"),panel_);manageButton_->setObjectName("vaultManage");
        footer->addWidget(newEntry);footer->addStretch();footer->addWidget(manageButton_);
        connect(newEntry,&QPushButton::clicked,this,[this]{addEntry();});
        connect(manageButton_,&QPushButton::clicked,this,[this]{setManaging(!managing_);});
        body->addLayout(footer);
        auto *tools=new QGridLayout;tools->setHorizontalSpacing(8);tools->setVerticalSpacing(6);
        auto *generate=new QPushButton(QStringLiteral("生成密码"),panel_);
        generate->setToolTip(QStringLiteral("生成24字符随机密码，点击保存修改后才写入密码箱。"));
        auto *backup=new QPushButton(QStringLiteral("加密备份"),panel_);
        backup->setToolTip(QStringLiteral("导出独立加密密码箱文件，不含短语库。"));
        auto *restore=new QPushButton(QStringLiteral("恢复备份"),panel_);
        restore->setToolTip(QStringLiteral("验证备份主密码后恢复密码箱，恢复前请保留当前备份。"));
        connect(restore,&QPushButton::clicked,this,[this]{restoreVault();});
        tools->addWidget(generate,0,0);tools->addWidget(backup,0,1);tools->addWidget(restore,1,1);management->addLayout(tools);
        connect(generate,&QPushButton::clicked,this,[this]{if(unlocked_)secret_->setText(generateSecret());});
        connect(backup,&QPushButton::clicked,this,[this]{backupVault();});

        management->addStretch();manager_->hide();
        layout->addWidget(panel_,1);
        layout->addStretch(0);
        search_->setClearButtonEnabled(true);
        auto *down=new QShortcut(QKeySequence(Qt::Key_Down),search_);down->setContext(Qt::WidgetShortcut);
        connect(down,&QShortcut::activated,this,[this]{if(!unlocked_)return;for(int i=0;i<list_->count();++i)if(!list_->item(i)->isHidden()){list_->setCurrentRow(i);list_->setFocus();break;}});
        auto *editEntry=new QShortcut(QKeySequence(Qt::Key_F2),list_);editEntry->setContext(Qt::WidgetShortcut);
        connect(editEntry,&QShortcut::activated,this,[this]{if(unlocked_&&list_->currentRow()>=0){setManaging(true);name_->setFocus();}});
        list_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(list_,&QListWidget::customContextMenuRequested,this,[this](const QPoint &pos){
            auto *item=list_->itemAt(pos);if(!item||!unlocked_)return;
            list_->setCurrentItem(item);
            QMenu menu(list_);auto *action=menu.addAction(QStringLiteral("编辑条目"));
            if(menu.exec(list_->viewport()->mapToGlobal(pos))==action&&unlocked_){setManaging(true);name_->setFocus();}
        });
        timer_.setSingleShot(true);timer_.setInterval(kIdleLockMs);
        connect(&timer_,&QTimer::timeout,this,[this]{manualLock();});
        connect(unlock_,&QPushButton::clicked,this,[this]{unlock();});
        connect(password_,&QLineEdit::returnPressed,this,[this]{unlock();});
        connect(confirm_,&QLineEdit::returnPressed,this,[this]{unlock();});
        connect(list_,&QListWidget::currentRowChanged,this,[this](int row){
            load(row);
            if(managing_){const QSignalBlocker guard(managerList_);managerList_->setCurrentRow(row);}
        });
        connect(editSave_,&QPushButton::clicked,this,[this]{if(list_->currentRow()>=0)saveEntry();});
        connect(editDelete_,&QPushButton::clicked,this,[this]{removeEntry();});
        connect(lockButton_,&QPushButton::clicked,this,[this]{manualLock();});

        qApp->installEventFilter(this);lockNow();
    }
    ~Dialog() override {qApp->removeEventFilter(this);clear();wipeString(pending);if(current==this)current=nullptr;}
    QString pending;
    static int runFixture(){
        QTemporaryDir dir;
        if(!dir.isValid())return 10;
        const auto file=dir.filePath("fixture.qsv");
        const QString fixture=QStringLiteral("Abc12345_");
        Dialog a(nullptr,Target(0),file);
        a.setStyleSheet(StyleSheets::kApp);a.resize(460,330);a.show();QApplication::processEvents();
        if(a.status_->height()>100||a.password_->y()<=a.status_->geometry().bottom())return 114;
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            if(!a.grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("r21-vault-locked.png")))return 115;
        }
        a.hide();
        {
            const auto legacyPath=dir.filePath("legacy.qsv");
            const QByteArray legacySecret("oldmasterwithoutdigit");
            QByteArray sealed;
            if(!Vault::encrypt(legacySecret,QByteArray("[]"),sealed))return 149;
            QString error;
            if(!DataFile::writeAtomically(legacyPath,sealed,error))return 150;
            Dialog legacy(nullptr,Target(0),legacyPath);
            legacy.password_->setText(QString::fromUtf8(legacySecret));legacy.unlock_->click();
            if(!legacy.unlocked_)return 151;
        }
        for(const auto &bad:{QStringLiteral("Abc123_!"),QStringLiteral("abcdefgh_"),QStringLiteral("12345678_"),QStringLiteral("Abc123456"),QStringLiteral("Abc12345 ")}){
            a.password_->setText(bad);a.confirm_->setText(bad);a.unlock_->click();
            if(a.unlocked_||QFileInfo::exists(file))return 148;
        }
        a.password_->setText(fixture);a.confirm_->setText(fixture);a.unlock_->click();
        if(!a.unlocked_||!QFileInfo::exists(file))return 11;
        // A vault-local wheel/IME interaction renews idle time; unrelated windows must not.
        a.timer_.start(1000);
        QEvent wheel(QEvent::Wheel);
        a.eventFilter(a.name_,&wheel);
        if(a.timer_.remainingTime()<200000)return 141;
        a.timer_.start(1000);
        QWidget unrelated;
        QEvent key(QEvent::KeyPress);
        a.eventFilter(&unrelated,&key);
        if(a.timer_.remainingTime()>2000)return 142;
        QEvent ime(QEvent::InputMethod);
        a.eventFilter(a.secret_,&ime);
        if(a.timer_.remainingTime()<200000)return 143;
        a.name_->setText("fixture-A");a.account_->setText("sample-A");a.secret_->setText("sample-B");
        a.saveEntry();
        if(a.entries_.size()!=1||a.list_->count()!=1)return 12;
        if(a.managing_||!a.manager_->isHidden()||!a.list_->itemWidget(a.list_->item(0)))return 70;
        if(a.list_->item(0)->sizeHint().height()<a.list_->itemWidget(a.list_->item(0))->sizeHint().height())return 140;
        a.manageButton_->click();if(!a.managing_||a.manager_->isHidden()||!a.manager_->isWindow()||a.managerList_->count()!=1)return 71;
        a.managerList_->setCurrentRow(0);if(a.list_->currentRow()!=0||a.name_->text()!="fixture-A")return 137;
        bool optionalAccount=false;for(auto *l:a.manager_->findChildren<QLabel*>())if(l->text()==QStringLiteral("账号（可选）"))optionalAccount=true;
        if(!optionalAccount)return 137;
        QPushButton *generate=nullptr;for(auto *p:a.manager_->findChildren<QPushButton*>())if(p->text()==QStringLiteral("生成密码"))generate=p;
        if(!generate)return 137;
        generate->click();if(a.secret_->text().size()!=24||a.entries_.at(0).toObject().value("secret").toString()!="sample-B")return 137;
        a.secret_->setText("sample-B");
        a.manageButton_->click();if(a.managing_||!a.manager_->isHidden())return 72;
        a.favorites_->setChecked(true);if(!a.list_->item(0)->isHidden())return 79;
        a.favorites_->setChecked(false);
        auto *star=a.list_->itemWidget(a.list_->item(0))->findChild<QPushButton*>("vaultFavorite");
        if(!star||!star->isCheckable()||star->isChecked())return 80;
        star->click();
        if(!star->isChecked()||!a.entries_.at(0).toObject().value("favorite").toBool())return 80;
        a.favorites_->setChecked(true);if(a.list_->item(0)->isHidden())return 81;
        a.favorites_->setChecked(false);
        if(qEnvironmentVariableIsSet("LEXKEY_SYNTHETIC_PREVIEW")){
            a.setStyleSheet(StyleSheets::kApp);a.resize(460,560);a.show();
            QApplication::processEvents();
            if(a.minimumSizeHint().height()>560||a.minimumSizeHint().width()>460)return 61;
            if(!a.grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("r8-vault-preview.png")))return 62;
            a.setManaging(true);a.resize(460,560);QApplication::processEvents();
            if(a.minimumSizeHint().height()>560||a.minimumSizeHint().width()>460)return 73;
            if(!a.manager_->grab().save(QDir(QCoreApplication::applicationDirPath()).filePath("r25-vault-manager.png")))return 74;
            a.setManaging(false);a.hide();
        }
        a.search_->setText("no-match");
        if(!a.list_->item(0)->isHidden())return 13;
        a.search_->clear();
        if(a.list_->item(0)->isHidden())return 14;
        QPointer<QWidget> oldRow=a.list_->itemWidget(a.list_->item(0));
        a.search_->setText("fixture");
        a.favorites_->setChecked(true);
        a.setManaging(true);
        a.lockNow();
        if(a.manager_->isVisible()||a.managerList_->count()!=0||a.managing_)return 138;
        if(a.unlocked_||a.timer_.isActive()||!a.passwordBytes_.isEmpty()||!a.entries_.isEmpty()||
           a.list_->count()!=0||!a.name_->text().isEmpty()||!a.account_->text().isEmpty()||
           !a.secret_->text().isEmpty()||!a.password_->text().isEmpty()||!a.confirm_->text().isEmpty()||
           !a.search_->text().isEmpty()||a.favorites_->isChecked())return 15;
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        if(oldRow)return 112;
        Dialog b(nullptr,Target(0),file);
        b.password_->setText("wrong-fixture");b.unlock_->click();
        if(b.unlocked_)return 16;
        b.password_->setText(fixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->count()!=1)return 17;
        b.list_->setCurrentRow(0);
        if(b.name_->text()!="fixture-A"||!b.entries_.at(0).toObject().value("favorite").toBool())return 18;
        b.name_->setText("fixture-B");b.saveEntry();
        if(b.list_->count()!=1||b.list_->item(0)->text()!="fixture-B")return 19;
        b.lockNow();b.password_->setText(fixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->item(0)->text()!="fixture-B"||!b.entries_.at(0).toObject().value("favorite").toBool())return 20;
        const auto newFixture=QStringLiteral("Def67890!");
        if(b.rotateMaster("wrong",newFixture,newFixture)||b.rotateMaster(fixture,"short","short"))return 25;
        if(b.rotateMaster(fixture,"NoSymbol1","NoSymbol1")||
           b.rotateMaster(fixture,newFixture,QStringLiteral("Abc12345_")))return 152;
        const auto backup=dir.filePath("fixture-backup.qsv");
        if(!b.backupTo(backup)||b.backupTo(backup))return 26;
        if(!b.rotateMaster(fixture,newFixture,newFixture))return 27;
        b.lockNow();b.password_->setText(fixture);b.unlock_->click();
        if(b.unlocked_)return 28;
        b.password_->setText(newFixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->count()!=1)return 29;
        Dialog backupDialog(nullptr,Target(0),backup);
        backupDialog.password_->setText(fixture);backupDialog.unlock_->click();
        if(!backupDialog.unlocked_||backupDialog.list_->count()!=1)return 30;
        backupDialog.lockNow();
        if(generateSecret().size()!=24)return 31;
        b.list_->setCurrentRow(0);
        QTimer::singleShot(0, []{
            if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))if(auto *button=box->button(QMessageBox::No))button->click();
        });
        b.removeEntry();if(b.list_->count()!=1)return 21;
        QTimer::singleShot(0, []{
            if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))if(auto *button=box->button(QMessageBox::Yes))button->click();
        });
        b.removeEntry();if(b.list_->count()!=0)return 22;
        b.lockNow();b.password_->setText(newFixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->count()!=0)return 23;
        b.name_->setText("lock-fixture");b.saveEntry();
        if(b.list_->count()!=1)return 32;
        b.list_->setCurrentRow(0);
        QTimer::singleShot(0,&b,[&b]{b.lockNow();});
        b.removeEntry();
        if(b.unlocked_)return 33;
        b.password_->setText(newFixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->count()!=1)return 34;
        QFile before(file);if(!before.open(QIODevice::ReadOnly))return 35;
        const QByteArray old=before.readAll();before.close();
        if(b.restoreFrom(backup,"wrong-fixture"))return 36;
        if(!before.open(QIODevice::ReadOnly)||before.readAll()!=old)return 37;
        before.close();
        if(!b.restoreFrom(backup,fixture)||b.unlocked_)return 38;
        const auto rollbacks=QDir(dir.path()).entryList({"fixture.qsv.before-restore-*.qsv"},QDir::Files);
        if(rollbacks.size()!=1)return 44;
        QFile rollback(dir.filePath(rollbacks.first()));
        if(!rollback.open(QIODevice::ReadOnly)||rollback.readAll()!=old)return 45;
        b.password_->setText(fixture);b.unlock_->click();
        if(!b.unlocked_||b.list_->count()!=1||b.list_->item(0)->text()!="fixture-B")return 39;
        Dialog empty(nullptr,Target(0),dir.filePath("restored.qsv"));
        if(!empty.restoreFrom(backup,fixture)||empty.unlocked_)return 40;
        empty.password_->setText(fixture);empty.unlock_->click();
        if(!empty.unlocked_||empty.list_->count()!=1)return 41;
        b.externalLock();
        if(b.unlocked_||b.list_->count()!=0)return 24;
        // Two synthetic dialogs deliberately share one vault to model external replacement.
        const auto conflictPath=dir.filePath("conflict.qsv");
        Dialog older(nullptr,Target(0),conflictPath);
        older.password_->setText(fixture);older.confirm_->setText(fixture);older.unlock_->click();
        if(!older.unlocked_)return 170;
        Dialog newer(nullptr,Target(0),conflictPath);
        newer.password_->setText(fixture);newer.unlock_->click();
        if(!newer.unlocked_)return 171;
        QJsonArray external{QJsonObject{{"name","external"},{"account","synthetic"},{"secret","synthetic"}}};
        if(!newer.persist(external))return 172;
        const auto replacement=readSealedVault(conflictPath);
        if(replacement.isEmpty()||older.persist(QJsonArray())||older.backupTo(dir.filePath("stale.qsv"))||
           older.restoreFrom(backup,fixture)||readSealedVault(conflictPath)!=replacement)return 173;
        Dialog unopened(nullptr,Target(0),conflictPath);
        unopened.passwordBytes_=fixture.toUtf8();
        if(unopened.persist(QJsonArray())||readSealedVault(conflictPath)!=replacement)return 174;
        unopened.lockNow();
        older.lockNow();older.password_->setText(fixture);older.unlock_->click();
        if(!older.unlocked_||older.entries_!=external)return 175;
        // Bounded-read tests use only synthetic local fixture files.
        const auto tooBig=dir.filePath("oversize.qsv");
        QFile large(tooBig);if(!large.open(QIODevice::WriteOnly)||!large.resize(4*1024*1024+129))return 176;
        large.close();
        if(!readSealedVault(tooBig).isEmpty()||older.restoreFrom(tooBig,fixture)||readSealedVault(conflictPath)!=replacement)return 177;
        QFile edge(dir.filePath("bound.bin"));if(!edge.open(QIODevice::WriteOnly)||edge.write("1234",4)!=4)return 178;
        edge.close();
        if(readBounded(edge.fileName(),4)!="1234"||!readBounded(edge.fileName(),3).isEmpty()||!readBounded(edge.fileName(),0).isEmpty())return 179;
        return 0;
    }
    void lockNow(){
        ++resumeAttempt_;
        password_->setEnabled(true);unlock_->setEnabled(true);
        clear();
        if(childModal_)childModal_->done(QDialog::Rejected);
        setManaging(false);panel_->hide();lockButton_->setEnabled(false);lockButton_->hide();rotateButton_->hide();
        setProperty("vaultLocked",true);layout()->setAlignment(Qt::AlignTop);
        if(auto *v=qobject_cast<QVBoxLayout*>(layout()))v->setStretch(v->count()-1,1);
        const bool exists=QFileInfo::exists(path_);
        confirm_->setVisible(!exists);restoreEmpty_->setVisible(!exists);password_->show();unlock_->show();
        passwordRules_->show();
        const bool realProfile = path_ == vaultPath();
        remember_->setVisible(realProfile);
        autoLogin_->setVisible(realProfile);
        bool validPolicy=false;const auto policy=preferences(&validPolicy);
        const bool remembered = realProfile && QFileInfo::exists(rememberedPath());
        remember_->setChecked(remembered);
        remember_->setEnabled(validPolicy);
        autoLogin_->setEnabled(remembered&&validPolicy);
        autoLogin_->setChecked(remembered && policy.value("auto_login").toBool());
        unlock_->setText(exists?QStringLiteral("解锁"):QStringLiteral("创建密码箱"));
        showStatus(exists ? QStringLiteral("密码箱已锁定")
                          : QStringLiteral("创建密码箱。请妥善保管主密码。"));
    }
    static int runSessionFixture() {
        QTemporaryDir dir;
        if (!dir.isValid() || !Paths::selectDataDir(dir.path())) return 190;
        rememberedSuppressed = false;
        const QString password = QStringLiteral("Fixture12_");
        Dialog first(nullptr, Target(0));
        first.password_->setText(password);
        first.confirm_->setText(password);
        first.unlock_->click();
        if (!first.unlocked_ || first.timer_.isActive() || QFileInfo::exists(rememberedPath())) return 191;
        first.setStyleSheet(StyleSheets::kApp);
        first.resize(400,460); first.show(); QApplication::processEvents();
        if(first.results_->currentWidget()!=first.empty_ || !first.empty_->text().contains(QStringLiteral("新建")))return 197;
        if(first.status_->text()!=QStringLiteral("已解锁") || first.status_->geometry().right()>=first.lockButton_->geometry().left()
            || qAbs(first.status_->geometry().center().y()-first.lockButton_->geometry().center().y())>3)return 198;
        const auto capture=qEnvironmentVariable("LEXKEY_QA_VAULT_SCREENSHOT");
        if(!capture.isEmpty()&&!first.grab().save(capture))return 199;
        auto *add=first.findChild<QPushButton*>("vaultAddEntry");
        if(!add||first.manager_->findChild<QPushButton*>("vaultChangeMaster")||!first.rotateButton_->isVisible())return 200;
        bool openedCreate=false;
        QTimer::singleShot(0,&first,[&]{
            auto *modal=first.childModal_.data();
            openedCreate=modal&&modal->objectName()=="vaultNewEntryDialog"&&!first.manager_->isVisible();
            if(modal)modal->reject();
        });
        add->click();
        if(!openedCreate||!first.entries_.isEmpty())return 201;
        QTimer::singleShot(0,&first,[&]{
            auto *modal=first.childModal_.data();
            if(!modal)return;
            auto *field=modal->findChild<QLineEdit*>("vaultNewEntryName");
            auto *buttons=modal->findChild<QDialogButtonBox*>();
            if(!field||!buttons){modal->reject();return;}
            field->setText(QStringLiteral("QA-only entry"));
            buttons->button(QDialogButtonBox::Save)->click();
            if(modal->isVisible())modal->reject();
        });
        add->click();
        if(first.entries_.size()!=1||first.manager_->isVisible()||first.results_->currentWidget()!=first.list_)return 202;
        first.search_->setText("no match");
        if(first.results_->currentWidget()!=first.empty_)return 203;
        first.search_->clear();
        first.manageButton_->click();
        if(!first.manager_->isVisible()||first.childModal_||!first.editSave_->isEnabled())return 204;
        first.setManaging(false);
        first.hide();
        first.rememberForSession(false, true);
        first.lockNow();
        Dialog second(nullptr, Target(0));
        second.resumeUnlock();
        if (!second.unlocked_) return 192;
        second.rememberForSession(true, false);
        second.lockNow();
        Dialog third(nullptr, Target(0));
        third.resumeUnlock();
        if (!third.unlocked_) return 193;
        third.manualLock();
        Dialog fourth(nullptr, Target(0));
        fourth.resumeUnlock();
        if (fourth.unlocked_) return 194;
        fourth.password_->setText(password);
        fourth.remember_->setChecked(true);
        fourth.autoLogin_->setChecked(true);
        fourth.unlock_->click();
        if (!fourth.unlocked_ || !QFileInfo::exists(rememberedPath())) return 195;
        QFile protectedFile(rememberedPath());
        if (!protectedFile.open(QIODevice::ReadOnly) || protectedFile.readAll().contains(password.toUtf8()))
            return 196;
        protectedFile.close();
        const auto rememberedOriginal=readBounded(rememberedPath(),8192);
        if(rememberedOriginal.isEmpty())return 209;
        QByteArray oversized(4097,'x');
        if(storeRemembered(oversized)||readBounded(rememberedPath(),8192)!=rememberedOriginal)return 210;
        // Independently construct a DPAPI-protected oversized synthetic plaintext,
        // exercising the read-side limit even when ciphertext is valid.
        DATA_BLOB oversizedInput{DWORD(oversized.size()),reinterpret_cast<BYTE*>(oversized.data())},oversizedOutput{};
        if(!CryptProtectData(&oversizedInput,L"LexKey fixture",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&oversizedOutput))return 211;
        const QByteArray oversizedBlob(reinterpret_cast<const char*>(oversizedOutput.pbData),qsizetype(oversizedOutput.cbData));
        LocalFree(oversizedOutput.pbData);Vault::wipe(oversized);
        QString boundError;
        if(oversizedBlob.size()>8192||!DataFile::writeAtomically(rememberedPath(),oversizedBlob,boundError))return 212;
        if(!readRemembered().isEmpty()||!DataFile::writeAtomically(rememberedPath(),rememberedOriginal,boundError))return 213;
        fourth.lockNow();
        clearSession();
        Dialog automatic(nullptr, Target(0));
        automatic.resumeUnlock();
        if (!automatic.unlocked_) return 197;
#ifdef LEXKEY_ENABLE_FIXTURES
        // Primary synthetic vault and real DPAPI credential: deny delete sharing.
        const auto oldSeal=readSealedVault(vaultPath());
        const auto oldPolicy=readBounded(preferencesPath(),64*1024);
        const auto backupPath=dir.filePath("revocation-backup.qsv");
        const QString nextPassword=QStringLiteral("Fixture34_");
        if(oldSeal.isEmpty()||oldPolicy.isEmpty()||!automatic.backupTo(backupPath))return 251;
        const auto credentialPath=QDir::toNativeSeparators(rememberedPath());
        HANDLE held=CreateFileW(reinterpret_cast<LPCWSTR>(credentialPath.utf16()),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(held==INVALID_HANDLE_VALUE)return 252;
        const bool rotateDenied=!automatic.rotateMaster(password,nextPassword,nextPassword);
        const bool restoreDenied=!automatic.restoreFrom(backupPath,password);
        CloseHandle(held);
        if(!rotateDenied||!restoreDenied||readSealedVault(vaultPath())!=oldSeal||
           readBounded(rememberedPath(),8192)!=rememberedOriginal||!automatic.unlocked_||
           automatic.passwordBytes_!=password.toUtf8()||!rememberedSuppressed)return 253;
        // Once the file is released, both operations must revoke before commit.
        if(!automatic.rotateMaster(password,nextPassword,nextPassword)||QFileInfo::exists(rememberedPath())||
           readSealedVault(vaultPath())==oldSeal)return 254;
        if(!storeRemembered(automatic.passwordBytes_)||!QFileInfo::exists(rememberedPath()))return 255;
        if(!automatic.restoreFrom(backupPath,password)||automatic.unlocked_||
           QFileInfo::exists(rememberedPath())||readSealedVault(vaultPath())!=oldSeal)return 256;
        QString revocationError;
        if(!DataFile::writeAtomically(rememberedPath(),rememberedOriginal,revocationError)||
           !DataFile::writeAtomically(preferencesPath(),oldPolicy,revocationError))return 257;
        rememberedSuppressed=false;automatic.resumeUnlock();
        if(!automatic.unlocked_)return 258;
#endif
        // Malformed settings must neither silently disable locks nor auto-unlock.
        const auto originalPolicy=readBounded(preferencesPath(),64*1024);
        const QList<QByteArray> badPolicies{QByteArray("{"),QByteArray("[]"),
            QByteArray("{\"lock_on_idle\":\"yes\",\"auto_login\":true}"),QByteArray(65537,'x')};
        for(const auto &bad:badPolicies){
            QString error;
            if(!DataFile::writeAtomically(preferencesPath(),bad,error))return 220;
            bool valid=false;const auto policy=preferences(&valid);
            if(valid||!policy.value("lock_on_idle").toBool()||!policy.value("lock_on_close").toBool()||
               !policy.value("lock_on_switch").toBool()||policy.value("auto_login").toBool())return 221;
            clearSession();rememberedSuppressed=false;
            Dialog damaged(nullptr,Target(0));damaged.resumeUnlock();
            if(damaged.unlocked_)return 222;
            damaged.unlock_->click();
            if(damaged.unlocked_)return 223;
            damaged.password_->setText(password);damaged.unlock_->click();
            if(!damaged.unlocked_||!damaged.timer_.isActive())return 224;
            damaged.rememberForSession(false,true);
            if(!sessionMaster.isEmpty())return 225;
            damaged.lockNow();
            if(VaultDialog::saveSecuritySettings({}, {},false))return 226;
            QFile unchanged(preferencesPath());
            if(!unchanged.open(QIODevice::ReadOnly)||unchanged.readAll()!=bad)return 227;
        }
        {QString error;if(!DataFile::writeAtomically(preferencesPath(),originalPolicy,error))return 228;}
        rememberedSuppressed=false;
        const QJsonObject settings{{"lock_on_switch", true}, {"lock_on_close", true}, {"lock_on_idle", true}, {"auto_login", true}};
        if (!DataFile::writeJson(preferencesPath(), QJsonDocument(settings))) return 198;
        automatic.rememberForSession(false, true);
        automatic.lockNow();
        Dialog protectedVault(nullptr, Target(0));
        protectedVault.resumeUnlock();
        if (protectedVault.unlocked_ || !sessionMaster.isEmpty()) return 199;
        protectedVault.password_->setText(password);
        protectedVault.unlock_->click();
        if (!protectedVault.unlocked_ || !protectedVault.timer_.isActive()) return 200;
        protectedVault.rememberForSession(true, false);
        if (!sessionMaster.isEmpty() || !rememberedSuppressed) return 201;
        protectedVault.manualLock();
        if (!forgetRemembered()) return 202;

        // A short remaining idle interval must survive navigation, not restart.
        if(!DataFile::writeJson(preferencesPath(),QJsonDocument(QJsonObject{{"lock_on_idle",true}})))return 205;
        Dialog timed(nullptr,Target(0));
        timed.password_->setText(password);timed.unlock_->click();
        if(!timed.unlocked_)return 206;
        timed.timer_.start(1900);
        timed.rememberForSession(false,true);
        timed.lockNow();
        Dialog returned(nullptr,Target(0));
        returned.resumeUnlockAsync();
        if(!returned.unlocked_||returned.timer_.remainingTime()<=0||returned.timer_.remainingTime()>2100||
           returned.entries_.size()!=1)return 207;

        // A replacement or corrupted file cannot inherit the previous session.
        returned.rememberForSession(false,true);
        returned.lockNow();
        QString err;
        if(!DataFile::writeAtomically(vaultPath(),QByteArray("changed-by-fixture"),err))return 208;
        Dialog replacement(nullptr,Target(0));
        replacement.resumeUnlockAsync();
        if(replacement.unlocked_||!sessionMaster.isEmpty()||!sessionEntries.isEmpty())return 209;
        Paths::selectDataDir(QString());
        return 0;
    }

    void applyIdleSetting(bool enabled){
        if(!enabled)timer_.stop();
        else if(unlocked_&&!timer_.isActive())timer_.start(kIdleLockMs);
    }
 
    void manualLock() {
        clearSession();
        rememberedSuppressed = true;
        lockNow();
    }

    void rememberForSession(bool closing, bool switched) {
        const auto options = preferences();
        if (unlocked_ && path_ == vaultPath()
            && !(closing && options.value("lock_on_close").toBool())
            && !(switched && options.value("lock_on_switch").toBool())) {
            const bool timed=options.value("lock_on_idle").toBool();
            const int remaining=timed?(timer_.isActive()?timer_.remainingTime():kIdleLockMs):-1;
            if(!openedSeal_.isEmpty()&&remaining!=0)
                cacheSession(passwordBytes_,openedSeal_,entries_,remaining);
            else {clearSession();rememberedSuppressed=true;}
        } else if ((closing && options.value("lock_on_close").toBool())
                   || (switched && options.value("lock_on_switch").toBool())) {
            clearSession();
            rememberedSuppressed = true;
        }
    }

    // Reuse an authenticated in-process session, never a stale copy of a changed file.
    bool resumeSession() {
        if(sessionMaster.isEmpty())return false;
        bool validPolicy=false;preferences(&validPolicy);
        if(!validPolicy){clearSession();rememberedSuppressed=true;return false;}
        const int remaining=sessionExpiry&&sessionExpiry->isActive()?sessionExpiry->remainingTime():-1;
        if(sessionProfile!=path_||path_!=vaultPath()||remaining==0||
           sessionSeal.isEmpty()||sealFingerprint(readSealedVault(path_))!=sessionSeal){
            clearSession();rememberedSuppressed=true;return false;
        }
        passwordBytes_.swap(sessionMaster);
        entries_.swap(sessionEntries);
        openedSeal_.swap(sessionSeal);
        clearSession();
        finishUnlock(false);
        if(timer_.isActive()&&remaining>0)timer_.start(remaining);
        return true;
    }

    void resumeUnlock() {
        if(path_!=vaultPath()||resumeSession()||!QFileInfo::exists(path_))return;
        if(rememberedSuppressed||!preferences().value("auto_login").toBool())return;
        auto secret=readRemembered();
        if(secret.isEmpty())return;
        unlockWith(std::move(secret),false);
        if(!unlocked_)rememberedSuppressed=true;
    }

    void resumeUnlockAsync(){
        if(path_!=vaultPath()||resumeSession()||!QFileInfo::exists(path_))return;
        struct ResumeData {
            QByteArray password,plain,seal;
            bool valid=false;
            ~ResumeData(){Vault::wipe(password);Vault::wipe(plain);}
        };
        auto data=std::make_shared<ResumeData>();
        if(!rememberedSuppressed&&preferences().value("auto_login").toBool())
            data->password=readRemembered();
        if(data->password.isEmpty())return;
        showStatus(QStringLiteral("正在解锁…"));
        password_->setEnabled(false);unlock_->setEnabled(false);
        const auto generation=sessionGeneration;
        const auto attempt=++resumeAttempt_;
        auto *watcher=new QFutureWatcher<std::shared_ptr<ResumeData>>(this);
        connect(watcher,&QFutureWatcherBase::finished,this,[this,watcher,generation,attempt]{
            const auto data=watcher->result();
            watcher->deleteLater();
            if(attempt!=resumeAttempt_)return;
            password_->setEnabled(true);unlock_->setEnabled(true);
            bool validPolicy=false;const auto policy=preferences(&validPolicy);
            if(generation!=sessionGeneration||path_!=vaultPath()||!validPolicy||!policy.value("auto_login").toBool()){
                showStatus(QStringLiteral("密码箱已锁定"));return;
            }
            clearSession();
            if(!data->valid||data->seal.isEmpty()||sealFingerprint(readSealedVault(path_))!=data->seal||!loadDecryptedEntries(data->plain)){
                rememberedSuppressed=true;
                showStatus(QStringLiteral("未能恢复解锁，请输入主密码。"));return;
            }
            passwordBytes_.swap(data->password);
            openedSeal_.swap(data->seal);
            finishUnlock(false);
        });
        const auto path=path_;
        auto promise=std::make_shared<QPromise<std::shared_ptr<ResumeData>>>();
        promise->start(); watcher->setFuture(promise->future());
        QThreadPool::globalInstance()->start([data,path,promise]{
            const auto sealed=readSealedVault(path);
            data->valid=!sealed.isEmpty()&&Vault::decrypt(data->password,sealed,data->plain);
            if(data->valid)data->seal=sealFingerprint(sealed);
            promise->addResult(data);promise->finish();
        });
    }

    void externalLock(){
        wipeString(pending);lockNow();
        reject();
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        auto *w=qobject_cast<QWidget*>(object);
        // Count real interactions in the vault (including wheel, touch and IME input),
        // but never extend the unlocked lifetime for unrelated application activity.
        const bool insideVault=w&&(w==this||isAncestorOf(w)||w==manager_||manager_->isAncestorOf(w)
                                    ||(childModal_&&(w==childModal_||childModal_->isAncestorOf(w))));
        const auto kind=event->type();
        const bool activeInput=kind==QEvent::KeyPress||kind==QEvent::MouseButtonPress
                               ||kind==QEvent::Wheel||kind==QEvent::TouchBegin
                               ||kind==QEvent::TabletPress||kind==QEvent::InputMethod;
        if(unlocked_&&insideVault&&activeInput&&timer_.isActive())timer_.start(kIdleLockMs);
        return QDialog::eventFilter(object,event);
    }
private:
    static void wipeString(QString &s){if(!s.isEmpty()) SecureZeroMemory(s.data(),size_t(s.size())*sizeof(QChar));s.clear();}
    void clear(){
        unlocked_=false;timer_.stop();Vault::wipe(passwordBytes_);entries_=QJsonArray();openedSeal_.clear();
        // Reset the UI without re-entering filtering or loading credential fields.
        const QSignalBlocker favoriteSignals(favorites_),searchSignals(search_),listSignals(list_);
        favorites_->setChecked(false);search_->setText(QString());list_->clear();
        {const QSignalBlocker guard(managerList_);managerList_->clear();}
        for(auto *field:{name_,account_,secret_,password_,confirm_}){
            const QSignalBlocker fieldSignals(field);
            field->setText(QString()); // setText clears the line edit's undo history.
        }
    }
    static bool validNewMaster(const QString &value){
        const auto codepoints=value.toUcs4();
        if(codepoints.size()<9||value.size()>512)return false;
        bool letter=false,digit=false,special=false;
        for(auto cp:codepoints){
            letter=letter||QChar::isLetter(cp);
            digit=digit||QChar::isDigit(cp);
            special=special||QChar::isPunct(cp)||QChar::isSymbol(cp);
        }
        return letter&&digit&&special;
    }
    void unlock(){
        if(unlocked_) return;
        const bool exists=QFileInfo::exists(path_);
        if(!exists&&!validNewMaster(password_->text())){
            showStatus(QStringLiteral("主密码至少 9 个字符，须含字母、数字和特殊符号（如 _）。"));return;
        }
        if(!exists&&password_->text()!=confirm_->text()){
            showStatus(QStringLiteral("两次输入的主密码不一致。"));return;
        }
        auto secret = password_->text().toUtf8();
        password_->clear();confirm_->clear();
        bool validPolicy=false;preferences(&validPolicy);
        if (secret.isEmpty() && exists && validPolicy && remember_->isChecked() && !rememberedSuppressed)
            secret = readRemembered();
        if (secret.isEmpty()) {
            showStatus(QStringLiteral("请输入主密码。"));
            return;
        }
        unlockWith(std::move(secret), true);
    }
    void unlockWith(QByteArray secret, bool manual) {
        passwordBytes_.swap(secret);
        Vault::wipe(secret);
        const bool exists=QFileInfo::exists(path_);
        if(exists){
            const auto sealed=readSealedVault(path_);
            QByteArray plain;
            if(sealed.isEmpty()||!Vault::decrypt(passwordBytes_,sealed,plain)){
                Vault::wipe(passwordBytes_);showStatus(QStringLiteral("解锁失败：密码错误或文件损坏。原文件未修改。"));return;
            }
            if(!loadDecryptedEntries(plain)){
                Vault::wipe(passwordBytes_);showStatus(QStringLiteral("库格式错误。原文件未修改。"));return;
            }
            openedSeal_=sealFingerprint(sealed);
            if(!matchesOpenedSeal()){
                Vault::wipe(passwordBytes_);entries_=QJsonArray();openedSeal_.clear();
                showStatus(QStringLiteral("密码箱文件已变化，请重新解锁。"));return;
            }
        }else if(!persist(QJsonArray())){Vault::wipe(passwordBytes_);return;}
        finishUnlock(manual);
    }
    bool loadDecryptedEntries(QByteArray &plain){
        QJsonParseError err;const auto doc=QJsonDocument::fromJson(plain,&err);Vault::wipe(plain);
        if(err.error!=QJsonParseError::NoError||!doc.isArray())return false;
        const auto arr=doc.array();
        for(const auto &v:arr){
            const auto o=v.toObject();
            if(!v.isObject()||!o.value("name").isString()||!o.value("account").isString()||!o.value("secret").isString())return false;
        }
        entries_=arr;return true;
    }
    void finishUnlock(bool manual){
        unlocked_=true;password_->hide();confirm_->hide();unlock_->hide();restoreEmpty_->hide();panel_->show();lockButton_->setEnabled(true);lockButton_->show();rotateButton_->show();
        setProperty("vaultLocked",false);layout()->setAlignment(Qt::Alignment());
        if(auto *v=qobject_cast<QVBoxLayout*>(layout()))v->setStretch(v->count()-1,0);
        refresh(-1);setManaging(false);
        const auto timed = preferences().value("lock_on_idle").toBool();
        if (timed) timer_.start(kIdleLockMs);
        remember_->hide();autoLogin_->hide();passwordRules_->hide();
        showStatus(QStringLiteral("已解锁"));
        if (manual && path_ == vaultPath()) {
            rememberedSuppressed = false;
            bool validPolicy=false;auto options = preferences(&validPolicy);
            if(!validPolicy){
                rememberedSuppressed=true;
                showStatus(QStringLiteral("已解锁；安全设置文件异常，已启用保守锁定，未修改原设置。"));
                search_->setFocus();return;
            }
            const bool saved = remember_->isChecked() ? storeRemembered(passwordBytes_) : forgetRemembered();
            options.insert("auto_login", saved && remember_->isChecked() && autoLogin_->isChecked());
            if (!DataFile::writeJson(preferencesPath(), QJsonDocument(options)) || !saved){
                clearSession();
                rememberedSuppressed=true;
                showStatus(QStringLiteral("已解锁，但本机登录选项未能保存；本次会话已禁用自动登录。"));
            }
        }
        search_->setFocus();
    }
    static QString generateSecret(){
        const QString alphabet=QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#$%&*+-_");
        QString result;result.reserve(24);
        for(int i=0;i<24;++i)result.append(alphabet.at(QRandomGenerator::system()->bounded(int(alphabet.size()))));
        return result;
    }
    bool rotateMaster(const QString &oldValue,const QString &newValue,const QString &confirmation){
        if(!unlocked_||!validNewMaster(newValue)||newValue!=confirmation||oldValue==newValue)return false;
        QByteArray oldBytes=oldValue.toUtf8();
        const bool correct=oldBytes==passwordBytes_;
        Vault::wipe(oldBytes);
        if(!correct||!matchesOpenedSeal())return false;
        // Revocation must succeed before replacing the encrypted vault. A later
        // write failure may require manual login again, but keeps the old vault.
        if(path_==vaultPath()&&!revokeRememberedBeforeVaultChange())return false;
        QByteArray replacement=newValue.toUtf8();
        QByteArray original;original.swap(passwordBytes_);passwordBytes_.swap(replacement);
        if(!persist(entries_)){
            Vault::wipe(passwordBytes_);passwordBytes_.swap(original);return false;
        }
        Vault::wipe(original);

        return true;
    }
    void changeMaster(){
        if(!unlocked_)return;
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("修改主密码"));
        QFormLayout form(&dialog);
        QLineEdit oldValue(&dialog),newValue(&dialog),confirmation(&dialog);
        for(auto *field:{&oldValue,&newValue,&confirmation}){field->setEchoMode(QLineEdit::Password);field->setMaxLength(512);}
        form.addRow(QStringLiteral("当前主密码"),&oldValue);
        form.addRow(QStringLiteral("新主密码（至少 9 个字符）"),&newValue);
        form.addRow(QStringLiteral("再次输入"),&confirmation);
        auto *rule=new QLabel(QStringLiteral("须同时包含字母、数字和特殊符号（如 _）；空格不算特殊符号。"),&dialog);
        rule->setWordWrap(true);form.addRow(rule);
        QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
        form.addRow(&buttons);
        connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        childModal_=&dialog;
        const int result=dialog.exec();
        childModal_.clear();
        if(result!=QDialog::Accepted||!unlocked_)return;
        const bool ok=rotateMaster(oldValue.text(),newValue.text(),confirmation.text());
        oldValue.clear();newValue.clear();confirmation.clear();
        showStatus(ok?QStringLiteral("主密码已修改；旧备份仍使用旧密码。"):QStringLiteral("修改失败：请核对密码，并检查记忆登录文件是否被占用或无法删除。原库未被替换。"));
    }
    bool backupTo(const QString &file){
        if(!unlocked_||!matchesOpenedSeal()||file.isEmpty()||QFileInfo::exists(file))return false;
        const auto sealed=readSealedVault(path_);
        if(sealed.isEmpty())return false;
        if(sealFingerprint(sealed)!=openedSeal_)return false;
        QByteArray verified;
        if(!Vault::decrypt(passwordBytes_,sealed,verified))return false;
        Vault::wipe(verified);
        QString error;
        return DataFile::writeAtomically(file,sealed,error);
    }
    void backupVault(){
        if(!unlocked_)return;
        QFileDialog dialog(this,QStringLiteral("导出加密备份"),QStringLiteral("vault-backup.qsv"),QStringLiteral("加密密码箱 (*.qsv)"));
        dialog.setOption(QFileDialog::DontUseNativeDialog);
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("qsv");
        childModal_=&dialog;
        const int result=dialog.exec();
        childModal_.clear();
        if(result!=QDialog::Accepted||!unlocked_||dialog.selectedFiles().isEmpty())return;
        const QString file=dialog.selectedFiles().first();
        showStatus(backupTo(file)?QStringLiteral("已导出加密备份。"):QStringLiteral("备份失败；请选择尚不存在的新文件。"));
    }
    bool restoreFrom(const QString &file,const QString &backupPassword){
        const bool exists=QFileInfo::exists(path_);
        if((exists&&!unlocked_)||!matchesOpenedSeal())return false;
        if(QFileInfo(file).canonicalFilePath()==QFileInfo(path_).canonicalFilePath())return false;
        const auto sealed=readSealedVault(file);
        if(sealed.isEmpty())return false;
        QByteArray input=backupPassword.toUtf8(),plain;
        const bool valid=Vault::decrypt(input,sealed,plain);
        Vault::wipe(input);
        if(!valid)return false;
        QJsonParseError error;
        auto doc=QJsonDocument::fromJson(plain,&error);Vault::wipe(plain);
        if(error.error!=QJsonParseError::NoError||!doc.isArray())return false;
        for(const auto &value:doc.array()){
            const auto obj=value.toObject();
            if(!value.isObject()||!obj.value("name").isString()||!obj.value("account").isString()||!obj.value("secret").isString())return false;
        }
        if(path_==vaultPath()&&!revokeRememberedBeforeVaultChange())return false;
        if(exists){
            const QString rollback=path_+".before-restore-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".qsv";
            if(!backupTo(rollback))return false;
        }
        QString err;
        if(!matchesOpenedSeal()||!DataFile::writeAtomically(path_,sealed,err))return false;

        lockNow();return true;
    }
    void restoreVault(){
        const bool exists=QFileInfo::exists(path_);
        if(exists&&!unlocked_)return;
        QFileDialog chooser(this,QStringLiteral("选择加密备份"),QString(),QStringLiteral("加密密码箱 (*.qsv)"));
        chooser.setOption(QFileDialog::DontUseNativeDialog);
        chooser.setFileMode(QFileDialog::ExistingFile);
        childModal_=&chooser;
        const int choice=chooser.exec();childModal_.clear();
        if(choice!=QDialog::Accepted||chooser.selectedFiles().isEmpty()||(exists&&!unlocked_))return;
        const QString file=chooser.selectedFiles().first();
        QDialog dialog(this);dialog.setWindowTitle(QStringLiteral("恢复加密备份"));
        QFormLayout form(&dialog);
        QLabel info(exists?QStringLiteral("将替换当前密码箱。恢复前自动保留当前加密库。"):QStringLiteral("恢复后使用备份的主密码解锁。"),&dialog);info.setWordWrap(true);form.addRow(&info);
        QLineEdit password(&dialog);password.setEchoMode(QLineEdit::Password);password.setMaxLength(512);form.addRow(QStringLiteral("备份主密码"),&password);
        QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);form.addRow(&buttons);
        connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        childModal_=&dialog;const int result=dialog.exec();childModal_.clear();
        if(result!=QDialog::Accepted||(exists&&!unlocked_))return;
        const bool ok=restoreFrom(file,password.text());password.clear();
        showStatus(ok?QStringLiteral("恢复成功。请使用备份主密码解锁。"):QStringLiteral("恢复失败：密码、格式、文件或旧记忆登录凭据撤销失败，原库未替换。"));
    }
    bool matchesOpenedSeal() const {
        const QFileInfo file(path_);
        if(file.isSymLink())return false;
        if(openedSeal_.isEmpty())return !file.exists();
        return sealFingerprint(readSealedVault(path_))==openedSeal_;
    }
    bool persist(const QJsonArray &arr){
        if(!matchesOpenedSeal()){
            showStatus(QStringLiteral("密码箱文件已在外部变化，未覆盖。请锁定并重新解锁。"));return false;
        }
        QByteArray plain=QJsonDocument(arr).toJson(QJsonDocument::Compact),encrypted;
        const bool sealed=Vault::encrypt(passwordBytes_,plain,encrypted);Vault::wipe(plain);
        QString err;
        if(!sealed||!matchesOpenedSeal()||!DataFile::writeAtomically(path_,encrypted,err)){
            showStatus(QStringLiteral("保存失败，原库保留。"));return false;
        }
        openedSeal_=sealFingerprint(encrypted);
        return true;
    }
    void showStatus(const QString &message){
        status_->setText(message);
        if(managing_)managerStatus_->setText(message);
    }
    void syncManagerList(){
        const QSignalBlocker guard(managerList_);
        managerList_->clear();
        if(!managing_||!unlocked_)return;
        for(const auto &entry:entries_)managerList_->addItem(entry.toObject().value("name").toString());
        managerList_->setCurrentRow(list_->currentRow());
    }
    void setManaging(bool enabled){
        enabled=enabled&&unlocked_;
        managing_=enabled;
        if(enabled){
            const int row=list_->currentRow()<0&&!entries_.isEmpty()?0:list_->currentRow();
            favorites_->setChecked(false);search_->clear();
            list_->setCurrentRow(row);load(row);syncManagerList();
            managerStatus_->setText(status_->text());
            manager_->setWindowModality(Qt::WindowModal);
            manager_->show();manager_->raise();manager_->activateWindow();
        }else{
            manager_->hide();syncManagerList();managerStatus_->clear();
        }
        manageButton_->setText(enabled?QStringLiteral("返回快捷调用"):QStringLiteral("管理"));
    }
    void applyQuickFilter(){
        if(!unlocked_)return;
        const QString keyword=search_->text();
        const bool favoritesOnly=favorites_->isChecked();
        int visible=0;
        for(int i=0;i<list_->count();++i){
            auto *item=list_->item(i);
            const bool excluded=favoritesOnly&&(i>=entries_.size()||!entries_.at(i).toObject().value("favorite").toBool());
            const bool hidden=excluded||!item->text().contains(keyword,Qt::CaseInsensitive);
            if(item->isHidden()!=hidden)item->setHidden(hidden);
            if(!hidden)++visible;
        }
        if(!visible){
            empty_->setText(entries_.isEmpty() ? QStringLiteral("还没有条目\n点击「新建」添加第一条")
                : !keyword.isEmpty() ? QStringLiteral("没有匹配的条目\n试试其他关键词")
                : QStringLiteral("还没有收藏\n点亮条目旁的星标即可收藏"));
        }
        results_->setCurrentWidget(visible ? static_cast<QWidget*>(list_) : empty_);
        if(list_->currentItem()&&list_->currentItem()->isHidden())list_->setCurrentRow(-1);
    }
    bool toggleFavorite(int row){
        if(!unlocked_||row<0||row>=entries_.size())return false;
        auto next=entries_;auto item=next.at(row).toObject();
        item.insert("favorite",!item.value("favorite").toBool());next.replace(row,item);
        if(!persist(next))return false;
        entries_=next;
        if(auto *line=list_->itemWidget(list_->item(row)))if(auto *star=line->findChild<QPushButton*>("vaultFavorite")){
            const bool selected=item.value("favorite").toBool();
            star->setText(selected?QStringLiteral("★"):QStringLiteral("☆"));
            star->setChecked(selected);
            star->setAccessibleName(selected?QStringLiteral("取消收藏"):QStringLiteral("收藏条目"));
            star->setToolTip(selected?QStringLiteral("取消收藏"):QStringLiteral("收藏条目"));
        }
        applyQuickFilter();return true;
    }
    void refresh(int row){
        const QSignalBlocker searchSignals(search_),listSignals(list_);
        search_->setText(QString());list_->clear();
        for(int i=0;i<entries_.size();++i){
            const auto obj=entries_.at(i).toObject();
            auto *item=new QListWidgetItem(obj.value("name").toString(),list_);
            auto *line=new QWidget(list_);line->setObjectName("vaultEntryRow");
            auto *layout=new QHBoxLayout(line);layout->setContentsMargins(5,2,5,2);layout->setSpacing(5);
            auto *label=new QPushButton(obj.value("name").toString(),line);label->setObjectName("vaultEntryName");label->setMinimumWidth(40);
            label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);label->setToolTip(item->text());
            auto *account=new QPushButton(QStringLiteral("账号"),line);auto *secret=new QPushButton(QStringLiteral("密码"),line);
            auto *star=new QPushButton(obj.value("favorite").toBool()?QStringLiteral("★"):QStringLiteral("☆"),line);
            star->setObjectName("vaultFavorite");star->setCheckable(true);star->setChecked(obj.value("favorite").toBool());star->setMinimumWidth(34);star->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Preferred);star->setToolTip(obj.value("favorite").toBool()?QStringLiteral("取消收藏"):QStringLiteral("收藏条目"));
            connect(star,&QPushButton::clicked,this,[this,i,guard=QPointer<QPushButton>(star)]{if(!toggleFavorite(i)&&guard&&i<entries_.size())guard->setChecked(entries_.at(i).toObject().value("favorite").toBool());});
            auto *more=new QPushButton(QStringLiteral("⋯"),line);more->setToolTip(QStringLiteral("编辑条目"));more->setAccessibleName(QStringLiteral("编辑条目"));more->setMinimumWidth(30);more->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Preferred);
            account->setEnabled(target_.hwnd&& !obj.value("account").toString().isEmpty());
            secret->setEnabled(target_.hwnd&& !obj.value("secret").toString().isEmpty());
            layout->addWidget(star);layout->addWidget(label,1);layout->addWidget(account);layout->addWidget(secret);layout->addWidget(more);
            connect(label,&QPushButton::clicked,this,[this,i]{if(unlocked_)list_->setCurrentRow(i);});
            connect(account,&QPushButton::clicked,this,[this,i]{if(unlocked_){list_->setCurrentRow(i);choose("account");}});
            connect(secret,&QPushButton::clicked,this,[this,i]{if(unlocked_){list_->setCurrentRow(i);choose("secret");}});
            connect(more,&QPushButton::clicked,this,[this,i]{if(unlocked_){list_->setCurrentRow(i);setManaging(true);name_->setFocus();}});
            item->setSizeHint(QSize(100,qMax(40,line->sizeHint().height()+4)));
            list_->setItemWidget(item,line);
        }
        list_->setCurrentRow(row);load(row);applyQuickFilter();syncManagerList();
    }
    void load(int row){
        const auto o=(row>=0&&row<entries_.size())?entries_.at(row).toObject():QJsonObject();
        name_->setText(o.value("name").toString());account_->setText(o.value("account").toString());secret_->setText(o.value("secret").toString());
        const bool selected=unlocked_&&row>=0&&row<entries_.size();
        editDelete_->setEnabled(selected);editSave_->setEnabled(selected);
        for(auto *p:manager_->findChildren<QPushButton*>())if(p->text()==QStringLiteral("生成密码"))p->setEnabled(selected);
    }
    bool writeEntry(const QString &name,const QString &account,const QString &secret,int row){
        if(!unlocked_||name.trimmed().isEmpty()||!KeyInjector::canSendUnicodeText(account)||!KeyInjector::canSendUnicodeText(secret)){
            showStatus(QStringLiteral("名称不能为空，账号和密码仅支持单行文本。"));return false;
        }
        QJsonObject o{{"name",name.trimmed()},{"account",account},{"secret",secret}};
        auto next=entries_;
        if(row<0){row=next.size();next.append(o);}
        else if(row<next.size()){
            if(next.at(row).toObject().value("favorite").toBool())o.insert("favorite",true);
            next.replace(row,o);
        }else{return false;}
        if(!persist(next))return false;
        entries_=next;refresh(row);showStatus(QStringLiteral("已加密保存。"));return true;
    }
    void saveEntry(){writeEntry(name_->text(),account_->text(),secret_->text(),list_->currentRow());}
    void addEntry(){
        if(!unlocked_||managing_||childModal_)return;
        QDialog dialog(this);
        dialog.setObjectName("vaultNewEntryDialog");dialog.setWindowTitle(QStringLiteral("新建密码条目"));
        dialog.setMinimumWidth(320);
        QFormLayout form(&dialog);
        QLineEdit name(&dialog),account(&dialog),secret(&dialog);
        name.setObjectName("vaultNewEntryName");name.setMaxLength(200);
        account.setMaxLength(2048);account.setEchoMode(QLineEdit::Password);
        secret.setMaxLength(8192);secret.setEchoMode(QLineEdit::Password);
        form.addRow(QStringLiteral("名称"),&name);
        form.addRow(QStringLiteral("账号（可选）"),&account);
        form.addRow(QStringLiteral("密码 / API Key"),&secret);
        QPushButton generate(QStringLiteral("生成密码"),&dialog);
        generate.setAutoDefault(false);
        form.addRow(&generate);
        connect(&generate,&QPushButton::clicked,&dialog,[&]{secret.setText(generateSecret());});
        QLabel note(&dialog);note.setWordWrap(true);note.hide();form.addRow(&note);
        QDialogButtonBox buttons(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&dialog);
        buttons.button(QDialogButtonBox::Save)->setText(QStringLiteral("加密保存"));
        buttons.button(QDialogButtonBox::Save)->setEnabled(false);
        buttons.button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
        form.addRow(&buttons);
        connect(&name,&QLineEdit::textChanged,&dialog,[&]{buttons.button(QDialogButtonBox::Save)->setEnabled(!name.text().trimmed().isEmpty());});
        connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
            if(!unlocked_){dialog.reject();return;}
            if(writeEntry(name.text(),account.text(),secret.text(),-1)){dialog.accept();return;}
            note.setText(status_->text());note.show();
        });
        name.setFocus();
        childModal_=&dialog;
        dialog.exec();
        childModal_.clear();
        name.clear();account.clear();secret.clear();
    }
    void removeEntry(){
        if(!unlocked_||list_->currentRow()<0)return;
        const int row=list_->currentRow();
        QMessageBox dialog(QMessageBox::Question,QStringLiteral("确认删除"),QStringLiteral("永久删除选中的条目？"),QMessageBox::Yes|QMessageBox::No,this);
        dialog.setDefaultButton(QMessageBox::No);
        childModal_=&dialog;
        const int result=dialog.exec();
        childModal_.clear();
        if(result!=QMessageBox::Yes)return;
        if(!unlocked_||row<0||row>=entries_.size()||row!=list_->currentRow())return;
        auto next=entries_;next.removeAt(row);
        if(persist(next)){entries_=next;refresh(-1);showStatus(QStringLiteral("已删除。"));}
    }
    void choose(const char *field){
        const int row=list_->currentRow();
        if(!unlocked_||row<0||row>=entries_.size()||!target_.hwnd)return;
        if(!matchesOpenedSeal()){
            wipeString(pending);manualLock();
            showStatus(QStringLiteral("密码箱文件已变化，请重新解锁。"));return;
        }
        pending=entries_.at(row).toObject().value(QLatin1String(field)).toString();
        if(pending.isEmpty()||!KeyInjector::canSendUnicodeText(pending)){wipeString(pending);showStatus(QStringLiteral("无有效单行内容。"));return;}
        rememberForSession(false,true);
        clear();accept();
    }
    QStackedWidget *results_ = nullptr;
    QLabel *empty_ = nullptr;
    quint64 resumeAttempt_=0;
    QPushButton *rotateButton_=nullptr,*editSave_=nullptr,*editDelete_=nullptr;
    QLabel *passwordRules_ = nullptr;
    QCheckBox *remember_ = nullptr;
    QCheckBox *autoLogin_ = nullptr;
    Target target_;QString path_;QByteArray passwordBytes_,openedSeal_;QJsonArray entries_;QTimer timer_;bool unlocked_=false;
    QPointer<QDialog> childModal_;
    QLabel *status_;QLineEdit *password_,*confirm_,*name_,*account_,*secret_,*search_;QPushButton *unlock_,*restoreEmpty_,*lockButton_;QListWidget *list_;QWidget *panel_;QDialog *manager_;QListWidget *managerList_;QLabel *managerStatus_;QPushButton *manageButton_,*favorites_;bool managing_=false;
};
}
namespace VaultDialog {
int fixtureTest(){
    const int result=Dialog::runFixture();if(result)return result;
    const int sessionResult = Dialog::runSessionFixture(); if (sessionResult) return sessionResult;
    QWidget parent;
    for(int i=0;i<12;++i){
        bool closed=false;
        QPointer<QWidget> page=open(&parent,0,[&closed]{closed=true;});
        if(!page||page->isWindow()||page->parentWidget()!=&parent||!active())return 42;
        lock();if(active()||!closed)return 43;
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        if(page||!parent.findChildren<QWidget*>("vaultPage").isEmpty())return 113;
    }
    return 0;
}
bool active(){return current!=nullptr;}
void lock(){
    clearSession();
    rememberedSuppressed = true;
    if(current)current->externalLock();
}
void dismiss(bool closingWindow) {
    if (current) {
        current->rememberForSession(closingWindow, !closingWindow);
        current->externalLock();
    } else if (closingWindow && preferences().value("lock_on_close").toBool()) {
        clearSession();
        rememberedSuppressed = true;
    }
}

static constexpr std::array<const char*,4> securityKeys{
    "lock_on_switch","lock_on_close","lock_on_idle","auto_login"
};
SecuritySettings securitySettings(){
    SecuritySettings state;
    const auto values=preferences();
    for(size_t i=0;i<securityKeys.size();++i)
        state.options[i]=values.value(QLatin1String(securityKeys[i])).toBool();
    state.hasRememberedLogin=QFileInfo::exists(rememberedPath());
    state.options[3]=state.options[3]&&state.hasRememberedLogin;
    return state;
}
bool saveSecuritySettings(const SecuritySettings &baseline,const SecuritySettings &requested,bool forgetLogin){
    bool validPolicy=false;auto values=preferences(&validPolicy);
    if(!validPolicy)return false;
    const auto before=values;
    const bool remembered=QFileInfo::exists(rememberedPath());
    // Merge only changed controls: unlock can update this file while Settings is open.
    for(size_t i=0;i<securityKeys.size();++i){
        if(requested.options[i]!=baseline.options[i])
            values.insert(QLatin1String(securityKeys[i]),requested.options[i]&&(i!=3||remembered));
    }
    if(forgetLogin)values.insert("auto_login",false);
    if(values!=before&&!DataFile::writeJson(preferencesPath(),QJsonDocument(values)))return false;
    const bool stricter=(values.value("lock_on_switch").toBool()&&!before.value("lock_on_switch").toBool())||
        (values.value("lock_on_close").toBool()&&!before.value("lock_on_close").toBool())||
        (values.value("lock_on_idle").toBool()&&!before.value("lock_on_idle").toBool());
    if(forgetLogin||stricter){clearSession();rememberedSuppressed=true;}
    if(current)current->applyIdleSetting(values.value("lock_on_idle").toBool());
    return !forgetLogin||forgetRemembered();
}
QWidget *open(QWidget *parent,quintptr targetHandle,std::function<void()> onClosed){
    if(current)return nullptr;
    OutputRunner::stop();
    const Target target(targetHandle);
    auto *dialog=new Dialog(parent,target);
    dialog->setWindowFlags(Qt::Widget);
    current=dialog;
    QObject::connect(dialog,&QDialog::finished,parent,[parent,dialog,target,onClosed](int result){
        struct PendingSecret {
            QString value;
            void wipe() { if (!value.isEmpty()) SecureZeroMemory(value.data(), size_t(value.size()) * sizeof(QChar)); value.clear(); }
            ~PendingSecret() { wipe(); }
        } secret;
        secret.value.swap(dialog->pending);
        current=nullptr;
        dialog->hide();
        onClosed();
        dialog->deleteLater();
        if(result!=QDialog::Accepted||secret.value.isEmpty())return;
    if(!target.hwnd||!IsWindow(target.hwnd)){
        secret.wipe();
        QMessageBox::warning(parent,QStringLiteral("输入已取消"),QStringLiteral("原目标窗口已经关闭。"));
        return;
    }
    DWORD fgPid=0;GetWindowThreadProcessId(GetForegroundWindow(),&fgPid);
    if(GetForegroundWindow()!=target.hwnd && fgPid!=GetCurrentProcessId()){
        secret.wipe();
        QMessageBox::warning(parent,QStringLiteral("输入已取消"),QStringLiteral("前台窗口已改变，请在目标输入框重新打开密码箱。"));
        return;
    }
    SetForegroundWindow(target.hwnd);
    if(!target.matches()||!KeyInjector::releasePressedModifiers()||!target.matches()){
        secret.wipe();
        QMessageBox::warning(parent,QStringLiteral("输入已取消"),QStringLiteral("无法确认原输入焦点，请重新选择输入框。"));
        return;
    }
    const bool sent = KeyInjector::sendUnicodeText(secret.value,reinterpret_cast<quintptr>(target.hwnd),reinterpret_cast<quintptr>(target.focus));
    secret.wipe();
    if(!sent)
        QMessageBox::warning(parent,QStringLiteral("输入未完成"),QStringLiteral("目标窗口改变或系统拒绝输入。请检查目标内容，不会自动重试。"));
    });
    dialog->resumeUnlockAsync();
    return dialog;
}
}
