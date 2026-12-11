#pragma once

#include <QListWidget>
#include <QPushButton>
#include <QString>
#include <QTimer>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QScrollBar>

// Render only the proposed order. The real group model stays unchanged until drop.
namespace GroupDragPreview {
inline int sourceRow(int row,int from,int to){
    if(from<2||to<2||from==to||row<2)return row;
    if(row==to)return from;
    if(from<to&&row>=from&&row<to)return row+1;
    if(from>to&&row>to&&row<=from)return row-1;
    return row;
}
inline void set(QAbstractItemView *view,int from,int to){
    view->setProperty("groupPreviewFrom",from);
    view->setProperty("groupPreviewTo",to);
    view->viewport()->update();
}
inline void clear(QAbstractItemView *view){set(view,-1,-1);}
inline int target(QAbstractItemView *view,const QPoint &pos){
    if(!view->viewport()->rect().contains(pos))return -1;
    const auto i=view->indexAt(pos);
    if(i.isValid())return i.row()>=2?i.row():-1;
    const int last=view->model()->rowCount()-1;
    if(last>=2&&pos.y()>view->visualRect(view->model()->index(last,0)).bottom())return last;
    return -1;
}
inline void scroll(QAbstractItemView *view,const QPoint &pos){
    auto *bar=view->verticalScrollBar();
    if(pos.y()<18)bar->setValue(bar->value()-bar->singleStep());
    else if(pos.y()>view->viewport()->height()-18)bar->setValue(bar->value()+bar->singleStep());
}
class Delegate final:public QStyledItemDelegate{
public:
    Delegate(QAbstractItemView *view,bool manager=false):QStyledItemDelegate(view),view_(view),manager_(manager){}
    void paint(QPainter *p,const QStyleOptionViewItem &option,const QModelIndex &index)const override{
        const int from=view_->property("groupPreviewFrom").isValid()?view_->property("groupPreviewFrom").toInt():-1;
        const int to=view_->property("groupPreviewTo").isValid()?view_->property("groupPreviewTo").toInt():-1;
        if(from<2||to<2){QStyledItemDelegate::paint(p,option,index);return;}
        const auto source=index.siblingAtRow(sourceRow(index.row(),from,to));
        QStyleOptionViewItem opt(option);
        opt.state&=~(QStyle::State_Selected|QStyle::State_MouseOver|QStyle::State_HasFocus);
        if(view_->selectionModel()->isSelected(source))opt.state|=QStyle::State_Selected;
        QStyledItemDelegate::paint(p,opt,source);
        if(index.row()==to){
            p->save();p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(QColor("#1768b0"),2));p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(option.rect.adjusted(2,2,-3,-3),4,4);p->restore();
        }
    }
    QSize sizeHint(const QStyleOptionViewItem &o,const QModelIndex &i)const override{
        auto size=QStyledItemDelegate::sizeHint(o,i);
        if(manager_)size.setHeight(qMax(size.height(),o.fontMetrics.height()+12));
        return size;
    }
private:QAbstractItemView *view_;bool manager_;
};
}
class GroupModel;
class MainWindow;
class QVariantAnimation;

// 主窗口左上角“箭头+当前分组名”的按钮。鼠标移上去弹出分组面板，箭头转 90° 指向面板（面板通常在左边，主窗口贴着屏幕左边时在右边）。
class GroupButton : public QPushButton {
    Q_OBJECT

  public:
    explicit GroupButton(QWidget *parent);
    // 0° 朝下（面板收着），90° 朝左、-90° 朝右（面板弹出）
    void rotateArrowTo(qreal degrees);

  signals:
    void hovered();
    void wheelScrolled(int delta);

  protected:
    void enterEvent(QEnterEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

  private:
    QVariantAnimation *animation_ = nullptr;
    qreal angle_ = 0;
};

// 贴在主窗口外侧、竖着列出所有分组的独立顶层窗口。
// 必须是普通窗口而不能是 Qt::Popup：弹出窗口会让键盘钩子整个放行，方向键、角标键、Esc 就都失灵了。
class GroupPanelWindow : public QListWidget {
    Q_OBJECT

  public:
    GroupPanelWindow();
    // 给窗口偷偷加上标题栏样式（再在 WM_NCCALCSIZE 里把标题栏吃掉），收起时才有系统原生的关闭动画
    void prepareNativeFrame();
    bool draggingGroup() const {return dragging_>=2;}

  signals:
    void wheelScrolled(int delta);
    void groupDragged(int from,int to);

  protected:
    void startDrag(Qt::DropActions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void wheelEvent(QWheelEvent *event) override;
private:
    int dragging_=-1;
};

// 分组按钮和分组面板的行为：悬停弹出、移开延时收起、跟随当前分组、拖动排序、右键菜单。
// 面板该不该留着只看两条：鼠标悬在按钮或面板上，或者翻组惯性还没过。
// 按 ↑↓ 时例外，不管悬停一律收起（hideForKeyboard）。
class GroupPanel : public QObject {
    Q_OBJECT

  public:
    GroupPanel(MainWindow *mainWindow, GroupModel &groups, GroupButton *button);
    ~GroupPanel() override;

    void show();
    void hide();
    void hideIfIdle();
    // 按 ↑↓ 浏览短语时调：不管鼠标悬没悬停都收起
    void hideForKeyboard();
    // 让面板跟上“始终显示分组面板”“悬停切换分组”两个开关
    void applyAlwaysVisible();
    // 按分组列表重建面板内容（分组增删、改名、排序之后调用）
    void rebuild();
    // 把当前分组标成选中，并按安全区规则滚动面板；只挪选中标记，不重建
    void syncSelection();
    void refreshButtonText();

    bool isVisible() const;
    int rowCount() const;
    static int buttonMaxWidth();
    // 只查不建：面板还没建出系统窗口时返回 0
    WId existingWinId() const;

  signals:
    void newGroupRequested(int position); // position < 0 表示加在末尾
    void editGroupRequested(int index);
    void batchEditRequested(int index);
    void batchAddRequested(int index);
    void deleteGroupRequested(int index);

  private:
    void switchByWheel(int delta);
    void pollHover();
    void switchByHover(const QPoint &cursor);
    void startHoverPolling();
    void showContextMenu(QWidget *anchor, const QPoint &pos, int index, bool insertAfterIndex);
    void onRowsMoved(int start, int row);

    MainWindow *mainWindow_;
    GroupModel &groups_;
    GroupButton *button_;
    GroupPanelWindow *window_ = nullptr;
    void ensureWindow();
    QTimer hoverPoll_;
    QTimer hideTimer_;
    bool hovering_ = false;
    bool reordering_ = false; // 拖动排序进行中，不许重建列表
    bool hoverSwitching_ = false; // 悬停切换引起的分组变化，同步选中时不许滚动面板
    QPoint lastCursor_; // 上一次轮询时的光标位置，悬停切换只在鼠标真动过时才判断
};

class QWidget;

namespace GroupDialog {

// 新建/修改分组对话框：分组名称、行高、列数。点“确定”返回 true 并写回三个参数。
bool exec(QWidget *parent, const QString &title, QString &name, int &itemHeight, int &columns);

} // namespace GroupDialog
