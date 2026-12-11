#include "ui/grouppanel.h"

#include "core/groupmodel.h"
#include "core/settings.h"
#include "platform/nativeui.h"
#include "ui/mainwindow.h"
#include "ui/phraselist.h"
#include "ui/stylesheets.h"

#include <QApplication>
#include <QDrag>
#include <QMimeData>
#include <QDropEvent>
#include <QCursor>
#include <QDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSpinBox>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <windows.h>
#include <dwmapi.h>

namespace {

const int kButtonMaxWidth = 150; // 左上角分组按钮最宽多少，主窗口窄时会更窄
const int kPanelItemWidth = 190; // 面板里每个分组多宽，面板宽度由它推出来
const int kPanelItemHeight = 40; // 面板里每个分组多高（含上下各 2px 外边距）
const int kPanelItemTextMargin = 12; // 估算分组名会不会被截断时，给外边距和边框预留的宽度，宁可多报也别漏报
const int kHoverPollIntervalMs = 120;
const int kHoverSwitchPollIntervalMs = 45; // 悬停切换要跟手，轮询得更勤

// 鼠标键直接问系统：QApplication::mouseButtons() 是 Qt 自己记的，松开时消息没到 Qt 就会一直以为左键按着，
// 面板就再也收不回去（实测抓到过：Qt 说左键按着、GetAsyncKeyState 说没按）
bool mouseButtonDown() {
    return (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
}

} // namespace

GroupButton::GroupButton(QWidget *parent) : QPushButton(parent) {
    setObjectName("groupButton"); // 背景、边框、文字由 QSS 画，这里只补一个箭头
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    animation_ = new QVariantAnimation(this);
    animation_->setDuration(150);
    connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        angle_ = value.toReal();
        update();
    });
}

void GroupButton::rotateArrowTo(qreal degrees) {
    if (qFuzzyCompare(angle_ + 1.0, degrees + 1.0)) return; // qFuzzyCompare 比不了 0
    animation_->stop();
    animation_->setStartValue(angle_);
    animation_->setEndValue(degrees);
    animation_->start();
}

void GroupButton::enterEvent(QEnterEvent *event) {
    emit hovered(); // 收起不靠 leaveEvent，见 GroupPanel::startHoverPolling
    QPushButton::enterEvent(event);
}

void GroupButton::wheelEvent(QWheelEvent *event) {
    emit wheelScrolled(event->angleDelta().y());
    event->accept();
}

void GroupButton::paintEvent(QPaintEvent *event) {
    QPushButton::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(11, height() / 2.0); // 横坐标要和 QSS 里 #groupButton 的 padding-left 对上
    painter.rotate(angle_);
    QPen pen(QColor("#323130")); // 和按钮字色一致，悬停也不变
    pen.setWidthF(1.0);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    QPolygonF arrow;
    arrow << QPointF(-5, -2.5) << QPointF(0, 2.5) << QPointF(5, -2.5); // 倒着的 ^，顺时针转 90° 后尖端朝左，逆时针转 90° 后朝右
    painter.drawPolyline(arrow);
}

GroupPanelWindow::GroupPanelWindow() : QListWidget(nullptr) {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint); // Tool：不在任务栏多出一个窗口
    setAttribute(Qt::WA_ShowWithoutActivating, true); // 和主窗口一样不抢前台，否则点分组后短语粘不进原来的程序
    setFocusPolicy(Qt::NoFocus);
    setObjectName("groupPanel");
    setStyleSheet(QString(StyleSheets::kApp) + StyleSheets::kGroupPanel); // 没有父对象，样式表得自己挂
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); // 安全区滚动按像素算
    setTextElideMode(Qt::ElideRight);
    setDragDropMode(QAbstractItemView::InternalMove); // 上下拖动改分组顺序
    setDefaultDropAction(Qt::MoveAction);
    setDropIndicatorShown(false);
    setItemDelegate(new GroupDragPreview::Delegate(this));
    setToolTip(QStringLiteral("拖动普通分组排序；全部、收藏固定在顶部。"));
    installListToolTip(this); // 和主窗口一样不激活，Qt 自带的悬停提示出不来
}

void GroupPanelWindow::startDrag(Qt::DropActions){
    if(currentRow()<2||Settings::writesFrozen())return;
    dragging_=currentRow();QDrag drag(this);auto *mime=new QMimeData;
    mime->setData("application/x-lexkey-quick-group",QByteArray::number(dragging_));
    drag.setMimeData(mime);GroupDragPreview::set(this,dragging_,dragging_);drag.exec(Qt::MoveAction);GroupDragPreview::clear(this);dragging_=-1;
}
void GroupPanelWindow::dragEnterEvent(QDragEnterEvent *event){
    if(event->source()==this&&dragging_>=2&&!Settings::writesFrozen())event->acceptProposedAction();else event->ignore();
}
void GroupPanelWindow::dragMoveEvent(QDragMoveEvent *event){
    const auto pos=event->position().toPoint();
    if(event->source()==this&&dragging_>=2&&!Settings::writesFrozen()){
        GroupDragPreview::scroll(this,pos);
        const int target=GroupDragPreview::target(this,pos);
        if(target>=2){GroupDragPreview::set(this,dragging_,target);event->acceptProposedAction();return;}
    }
    GroupDragPreview::clear(this);event->ignore();
}
void GroupPanelWindow::dragLeaveEvent(QDragLeaveEvent *event){GroupDragPreview::clear(this);event->accept();}
void GroupPanelWindow::dropEvent(QDropEvent *event){
    const int target=GroupDragPreview::target(this,event->position().toPoint());
    GroupDragPreview::clear(this);
    if(event->source()!=this||dragging_<2||target<2||Settings::writesFrozen()){event->ignore();return;}
    if(target!=dragging_)emit groupDragged(dragging_,target);
    event->acceptProposedAction();
}
void GroupPanelWindow::prepareNativeFrame() {
    HWND hwnd = reinterpret_cast<HWND>(winId());
    const LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
    if ((style & (WS_CAPTION | WS_SYSMENU)) == (WS_CAPTION | WS_SYSMENU)) return; // 只需要补一次
    // 系统只给带标题栏样式的窗口放关闭动画；标题栏占的地方在 nativeEvent 里吃掉，外观不变（照抄 Tauri 的做法）
    SetWindowLongPtr(hwnd, GWL_STYLE, style | WS_CAPTION | WS_SYSMENU);
    // Qt::Tool 挂的 WS_EX_TOOLWINDOW 也会让系统不放动画，得摘掉；同时挂上 WS_EX_NOACTIVATE，
    // 系统就不会给它建任务栏按钮——前提是显示之前就挂上
    const LONG_PTR exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, (exStyle & ~WS_EX_TOOLWINDOW) | WS_EX_NOACTIVATE);
    // 圆角交给 DWM 切（QSS 的 border-radius 切不了顶层窗口本身），和主窗口一样用 8px。MinGW 头文件没有这两个常量：
    // 33 = DWMWA_WINDOW_CORNER_PREFERENCE，2 = DWMWCP_ROUND。Win10 不支持，调用失败就保持直角
    DWORD rounding = 2;
    DwmSetWindowAttribute(hwnd, 33, &rounding, sizeof(rounding));
    // 必须带 SWP_FRAMECHANGED，nativeEvent 才会收到 WM_NCCALCSIZE
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

bool GroupPanelWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    MSG *msg = static_cast<MSG *>(message);
    if (msg->message == WM_NCCALCSIZE) { // 整个窗口都算客户区，偷偷加上的标题栏就没地方画了
        *result = 0;
        return true;
    }
    return QListWidget::nativeEvent(eventType, message, result);
}

void GroupPanelWindow::wheelEvent(QWheelEvent *event) {
    // 悬停就能切分组时，滚轮留给面板自己滚动，才能把视口外的分组滚出来
    if (Settings::groupPanelHoverSwitch()) {
        QListWidget::wheelEvent(event);
        return;
    }
    emit wheelScrolled(event->angleDelta().y()); // 面板上滚轮也是切分组，不是滚列表
    event->accept();
}

GroupPanel::GroupPanel(MainWindow *mainWindow, GroupModel &groups, GroupButton *button)
    : QObject(mainWindow), mainWindow_(mainWindow), groups_(groups), button_(button) {
    hideTimer_.setSingleShot(true);
    connect(&hideTimer_, &QTimer::timeout, this, &GroupPanel::hideIfIdle);

    // 用轮询光标坐标而不是 Enter/Leave：按钮和面板是两个顶层窗口，面板里还套着视口，
    // 鼠标在它们之间移动时 Enter/Leave 对不齐。直接比两个矩形最省事也最准。
    connect(&hoverPoll_, &QTimer::timeout, this, &GroupPanel::pollHover);

    connect(button_, &QPushButton::clicked, this, [this]{showContextMenu(button_,QPoint(0,button_->height()),groups_.currentIndex(),false);});
    connect(button_, &GroupButton::wheelScrolled, this, &GroupPanel::switchByWheel);
    // 按钮上显示的就是当前分组，右键菜单作用在当前分组上；面板上作用在点到的分组上，点到空白处只有新建
    button_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(button_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showContextMenu(button_, pos, groups_.currentIndex(), false);
    });

}

void GroupPanel::ensureWindow() {
    if(window_)return;
    window_=new GroupPanelWindow;
    connect(window_, &GroupPanelWindow::wheelScrolled, this, &GroupPanel::switchByWheel);

    connect(window_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const int row = window_->row(item);
        if(row>=0)mainWindow_->selectGroupNavigationRow(row);
    });
    connect(window_,&GroupPanelWindow::groupDragged,this,&GroupPanel::onRowsMoved);

    window_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(window_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QListWidgetItem *item = window_->itemAt(pos);
        showContextMenu(window_, pos, item ? window_->row(item)-2 : -1, true);
    });
}

GroupPanel::~GroupPanel() {
    delete window_;
}

void GroupPanel::onRowsMoved(int start, int row) {
    if(start<2||row<2||start>=groups_.count()+2||row>=groups_.count()+2||start==row||Settings::writesFrozen())return;
    if(!mainWindow_->moveGroupChecked(start-2,row-2)){syncSelection();return;}
    rebuild();
    syncSelection();
}

void GroupPanel::showContextMenu(QWidget *anchor, const QPoint &pos, int index, bool insertAfterIndex) {
    QMenu menu;
    menu.setStyleSheet(StyleSheets::kApp); // 没有父对象，样式表得自己挂
    if (index >= 0 && index < groups_.count()) menu.addSection(QStringLiteral("当前分组：%1").arg(QString(groups_.name(index)).replace('&', "&&")));
    const bool pinned=Settings::groupPanelAlwaysVisible();
    QAction *browseAction=menu.addAction(pinned?QStringLiteral("收起分组侧栏"):QStringLiteral("打开分组侧栏"));
    menu.addSeparator();
    QAction *editAction = nullptr;
    QAction *batchAction = nullptr;
    QAction *addAction = nullptr;
    QAction *deleteAction = nullptr;
    if (index >= 0) {
        batchAction = menu.addAction("批量编辑短语");
        addAction = menu.addAction("批量添加短语");
        editAction = menu.addAction("修改分组");
    }
    QAction *newAction = menu.addAction(insertAfterIndex && index >= 0 ? "在当前分组后新建分组" : "新建分组");
    if (index >= 0) deleteAction = menu.addAction("删除分组");

    menu.addSeparator();
    auto *importAction=menu.addAction(QStringLiteral("全库导入 XLSX / JSON"));
    auto *exportAction=menu.addAction(QStringLiteral("全库导出 XLSX / JSON"));
    QAction *chosen = menu.exec(anchor->mapToGlobal(pos));
    if (!chosen) {
        // 什么都没选
    } else if(chosen==browseAction){
        Settings::setGroupPanelAlwaysVisible(!pinned);
        Settings::save();
        if(pinned)hide();else show();
        return;
    } else if(chosen==importAction){mainWindow_->importPhraseAssets();}
    else if(chosen==exportAction){mainWindow_->exportPhraseAssets();}
    else if (chosen == newAction) {
        emit newGroupRequested(insertAfterIndex && index >= 0 ? index + 1 : -1);
    } else if (chosen == editAction) {
        emit editGroupRequested(index);
    } else if (chosen == batchAction) {
        emit batchEditRequested(index);
    } else if (chosen == addAction) {
        emit batchAddRequested(index);
    } else if (chosen == deleteAction) {
        emit deleteGroupRequested(index);
    }
    hideIfIdle(); // 菜单关掉时鼠标多半已经不在面板上了
}

void GroupPanel::switchByWheel(int delta) {
    if (delta > 0) groups_.setCurrentIndex(qMax(0, groups_.currentIndex() - 1));
    else if (delta < 0) groups_.setCurrentIndex(qMin(groups_.count() - 1, groups_.currentIndex() + 1));
    // 自己再滚一次：切换当前分组的处理只在面板已显示、行数对得上时才滚
    syncSelection();
}

void GroupPanel::refreshButtonText() {
    const QString name = QStringLiteral("分组管理");
    const int available = button_->width() - 24; // 扣掉左边箭头和右边留白（QSS padding 左 20 右 2）
    // & 在按钮文字里是助记符，“A&B”会显示成带下划线的“AB”
    if (available <= 0) { // 按钮宽度还没定，等 MainWindow::applySize 里再截一次
        button_->setText(QString(name).replace('&', "&&"));
        return;
    }
    button_->setText(QFontMetrics(button_->font()).elidedText(name, Qt::ElideRight, available).replace('&', "&&"));
}

int GroupPanel::buttonMaxWidth() {
    return kButtonMaxWidth;
}

void GroupPanel::syncSelection() {
    if(!window_)return;
    const int row = mainWindow_->phraseScope()==1?0:mainWindow_->phraseScope()==2?1:groups_.currentIndex()+2;
    if (row < 0 || row >= window_->count()) return;
    if (hoverSwitching_) {
        // 一滚动，面板内容就在静止的鼠标底下挪动，下一次微动又会切到别的分组。
        // setCurrentRow 自己也会把半露出来的项滚进视口，同样要撤回去
        QScrollBar *scrollBar = window_->verticalScrollBar();
        const int oldValue = scrollBar->value();
        window_->setCurrentRow(row);
        if (scrollBar->value() != oldValue) scrollBar->setValue(oldValue);
        return;
    }
    const int direction = row >= window_->currentRow() ? 1 : -1; // 往后翻当成↓；刚重建过 currentRow 是 -1，也按↓
    selectWithSafeArea(window_, window_->item(row), direction, Settings::groupPanelSafePixels());
}

void GroupPanel::rebuild() {
    if (!window_ || reordering_) return;
    bool unchanged = window_->count() == groups_.count()+2;
    for (int i = 0; unchanged && i < groups_.count(); ++i) {
        if (window_->item(i+2)->text() != groups_.name(i)) unchanged = false;
    }
    // 内容真变了才重建：用左右键连续翻组时每翻一次都会走到这里
    if (!unchanged) {
        window_->clear();
        window_->ensurePolished(); // 字体由 QSS 定，量宽度前先让样式表生效
        const QFontMetrics metrics = window_->fontMetrics();
        for(const auto &scope:{QStringLiteral("全部"),QStringLiteral("收藏")}){
            auto *item=new QListWidgetItem(scope,window_);item->setFlags(item->flags()&~(Qt::ItemIsDragEnabled|Qt::ItemIsDropEnabled));
            item->setTextAlignment(Qt::AlignCenter);item->setSizeHint(QSize(0,kPanelItemHeight));
            QFont font=item->font();font.setBold(true);item->setFont(font);
        }
        for (int i = 0; i < groups_.count(); ++i) {
            auto *item = new QListWidgetItem(groups_.name(i), window_);
            item->setTextAlignment(Qt::AlignCenter);
            item->setSizeHint(QSize(0, kPanelItemHeight));
            // 名字长到被截成“…”时才给悬停提示，显示完整分组名
            if (metrics.horizontalAdvance(groups_.name(i)) > kPanelItemWidth - kPanelItemTextMargin) item->setToolTip(groups_.name(i));
        }
    }
    syncSelection();
}

void GroupPanel::pollHover() {
    if(!window_||window_->draggingGroup())return;
    const QPoint cursor = QCursor::pos();
    const bool moved = cursor != lastCursor_;
    lastCursor_ = cursor;
    const bool onButton = button_->isVisible() && QRect(button_->mapToGlobal(QPoint(0, 0)), button_->size()).contains(cursor);
    const bool onPanel = window_->isVisible() && window_->frameGeometry().contains(cursor);
    // 鼠标没动就不切：方向键翻组时面板会弹在静止的鼠标脚下，滚轮滚面板时内容也会从鼠标底下滑过，这些都不是用户在挑分组
    if (moved && onPanel && Settings::groupPanelHoverSwitch()) switchByHover(cursor);
    hovering_ = onButton || onPanel;
    if (Settings::groupPanelAlwaysVisible()) return; // 常显时轮询只为悬停切换，面板不收
    if (hovering_) hideTimer_.stop();
    else if (!hideTimer_.isActive()) hideTimer_.start(Settings::groupPanelDelayMs());
}

void GroupPanel::switchByHover(const QPoint &cursor) {
    // 拖分组排序、拖滚动条、右键菜单开着时鼠标划过别的分组不算挑分组（判断同 hideForKeyboard）
    if (QApplication::activePopupWidget() || mouseButtonDown()) return;
    const QPoint pos = window_->viewport()->mapFromGlobal(cursor);
    if (!window_->viewport()->rect().contains(pos)) return; // 滚动条上
    QListWidgetItem *item = window_->itemAt(pos);
    if (!item) return;
    const int row = window_->row(item);
    if(row<0||row>=groups_.count()+2||row==window_->currentRow())return;
    hoverSwitching_ = true;
    mainWindow_->selectGroupNavigationRow(row);
    hoverSwitching_ = false;
}

void GroupPanel::startHoverPolling() {
    hideTimer_.stop();
    hoverPoll_.setInterval(Settings::groupPanelHoverSwitch() ? kHoverSwitchPollIntervalMs : kHoverPollIntervalMs);
    lastCursor_ = QCursor::pos(); // 以当前位置为起点，之后鼠标真动了才算
    // 当场量一次，不能先假定鼠标在面板上：用方向键翻组时每翻一次都会走到这里，
    // 紧接着按 ↑↓ 清掉翻组惯性时 hovering_ 还是假定的 true，面板就收不回去，还得再等一整个延时
    pollHover();
    hoverPoll_.start();
}

void GroupPanel::show() {
    if (!mainWindow_->isVisible() || !button_->isVisible() || mainWindow_->isManagingPhrases()) { hide(); return; }
    ensureWindow();
    rebuild();

    // 面板没有内边距和边框，只有分组左右各 2px 外边距；高度固定为主窗口的 2/3，装不下就在面板里滚动
    const int width = kPanelItemWidth + 4;
    const QRect mainFrame = mainWindow_->frameGeometry(); // 带边框，才是真正贴着主窗口外沿
    int x = mainFrame.left() - width;
    int height=mainFrame.height();
    int y=mainFrame.top(); // align full outer frame, not the button
    bool onRight = false;
    QScreen *screen = QGuiApplication::screenAt(mainFrame.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (screen) {
        const QRect available = screen->availableGeometry();
        height=qMin(height,available.height());
        if (x < available.left()) { // 左边放不下就放到主窗口右边
            x = mainFrame.right() + 1;
            onRight = true;
        }
        x = qBound(available.left(),x,qMax(available.left(),available.right()-width+1));
        y = qBound(available.top(), y, qMax(available.top(), available.bottom() - height+1));
    }
    window_->setFixedSize(width,height);
    window_->move(x, y);

    window_->prepareNativeFrame(); // 要赶在第一次显示之前改样式
    if (!window_->isVisible()) window_->show();
    mainWindow_->setSidebarNavigationVisible(true);
    WindowStyle::addNoActivate(window_->winId());
    // 主窗口置顶时面板也置顶；否则插在主窗口正上面一层，跟着主窗口沉浮
    WindowStyle::showNoActivate(window_->winId(), Settings::alwaysOnTop(), mainWindow_->winId());

    syncSelection(); // 面板藏着时量不到视口高度，显示出来后再滚一次
    button_->rotateArrowTo(onRight ? -90 : 90); // 箭头指向面板实际所在的那一边
    if (!Settings::groupPanelAlwaysVisible() || Settings::groupPanelHoverSwitch()) startHoverPolling();
    else hoverPoll_.stop();
}

void GroupPanel::hide() {
    hoverPoll_.stop();
    hideTimer_.stop();
    hovering_ = false;
    if(window_)window_->hide();
    mainWindow_->setSidebarNavigationVisible(false);
    button_->rotateArrowTo(0);
}

void GroupPanel::hideIfIdle() {
    if (!window_ || !window_->isVisible()) return;
    if (Settings::groupPanelAlwaysVisible()) return;
    if (hovering_ || mainWindow_->navigator()->groupInertiaActive()) return;
    // 右键菜单开着、或者正按着鼠标拖分组时不收；轮询发现计时器停了会重新计时
    if (window_->draggingGroup() || QApplication::activePopupWidget() || mouseButtonDown()) return;
    hide();
}

// 按 ↑↓ 是用户明确在用键盘浏览短语，面板该收。不看 hovering_：用方向键翻组时面板就弹在鼠标脚下，
// 鼠标根本没动过，那不算悬停；看了它，鼠标恰好停在面板或按钮范围里时面板就收不掉
void GroupPanel::hideForKeyboard() {
    if (!window_ || !window_->isVisible()) return;
    if (Settings::groupPanelAlwaysVisible()) return;
    if (QApplication::activePopupWidget() || mouseButtonDown()) return; // 正在用右键菜单或拖分组，别打断
    hide();
}

void GroupPanel::applyAlwaysVisible() {
    if (!Settings::groupPanelAlwaysVisible()) {
        if (window_ && window_->isVisible()) startHoverPolling(); // 常显时可能没在轮询，悬停切换开关也可能改了轮询间隔
        hideIfIdle();
        return;
    }
    if (!mainWindow_->isSearchMode() && mainWindow_->isVisible()) show();
}

bool GroupPanel::isVisible() const {
    return window_ && window_->isVisible();
}

int GroupPanel::rowCount() const {
    return window_?window_->count():0;
}

WId GroupPanel::existingWinId() const {
    return window_?window_->internalWinId():0; // 不用 winId()：别在原生事件过滤器里顺手把系统窗口建出来
}

namespace GroupDialog {

bool exec(QWidget *parent, const QString &title, QString &name, int &itemHeight, int &columns) {
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setObjectName("phraseGroupDialog");
    dialog.setStyleSheet(StyleSheets::kApp);
    auto *content = new QVBoxLayout(&dialog);
    content->setContentsMargins(18, 16, 18, 16);
    content->setSpacing(12);
    auto *layoutBody = new QGroupBox(QStringLiteral("列表显示"), &dialog);
    auto *displayForm = new QFormLayout(layoutBody);
    displayForm->setContentsMargins(12, 15, 12, 10);
    displayForm->setVerticalSpacing(8);
    auto *nameRow = new QFormLayout;
    content->addLayout(nameRow);
    content->addWidget(layoutBody);

    QLineEdit nameEdit(&dialog);
    nameEdit.setObjectName("groupNameEdit");
    nameEdit.setText(name);
    nameRow->addRow(QStringLiteral("分组名称"), &nameEdit);
    nameEdit.setPlaceholderText(QStringLiteral("例如：客户回复"));

    QSpinBox heightSpin(&dialog);
    heightSpin.setRange(10, 100);
    heightSpin.findChild<QLineEdit *>()->setFrame(false);
    heightSpin.setValue(itemHeight);
    heightSpin.setSuffix(QStringLiteral(" px"));
    displayForm->addRow(QStringLiteral("每条短语行高"), &heightSpin);

    QSpinBox columnsSpin(&dialog);
    columnsSpin.setRange(1, 10);
    columnsSpin.findChild<QLineEdit *>()->setFrame(false);
    columnsSpin.setValue(columns);
    displayForm->addRow(QStringLiteral("每行显示几列"), &columnsSpin);
    auto *hint = new QLabel(QStringLiteral("仅影响该分组在快捷面板中的布局。"), layoutBody);
    hint->setWordWrap(true);
    displayForm->addRow(hint);
    heightSpin.ensurePolished();
    nameEdit.setMinimumHeight(heightSpin.sizeHint().height());

    QHBoxLayout buttons;
    QPushButton cancelButton("取消", &dialog);
    QPushButton okButton(name.isEmpty() ? QStringLiteral("创建分组") : QStringLiteral("保存分组"), &dialog);
    okButton.setDefault(true);
    okButton.setObjectName("phraseGroupSave");
    buttons.addStretch();
    buttons.addWidget(&cancelButton);
    buttons.addWidget(&okButton);
    content->addLayout(&buttons);
    dialog.setMinimumWidth(360);
    okButton.setEnabled(!nameEdit.text().trimmed().isEmpty());
    QObject::connect(&nameEdit, &QLineEdit::textChanged, &dialog, [&] {
        okButton.setEnabled(!nameEdit.text().trimmed().isEmpty());
    }); // 高度跟着布局走，写死的话不够高时会把输入框压扁、裁掉字

    QObject::connect(&okButton, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(&cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return false;
    name = nameEdit.text().trimmed();
    itemHeight = heightSpin.value();
    columns = columnsSpin.value();
    return true;
}

} // namespace GroupDialog
