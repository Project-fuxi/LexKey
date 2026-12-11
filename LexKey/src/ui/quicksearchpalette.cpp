#include "ui/quicksearchpalette.h"
#include "core/phrasesearch.h"
#include <QTextCursor>
#include <QTextEdit>
#include <QTextCharFormat>
#include <QColor>

#include <QAbstractItemView>
#include <QApplication>
#include <QCursor>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScreen>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

QuickSearchPalette::QuickSearchPalette(QWidget *parent)
    : QDialog(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint) {
    setObjectName(QStringLiteral("quickSearchPalette"));
    setWindowTitle(QStringLiteral("语钥快速搜索"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    setModal(false);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 14);
    root->setSpacing(10);

    dragBar_ = new QLabel(QStringLiteral("快速搜索"), this);
    dragBar_->setObjectName(QStringLiteral("quickSearchDragBar"));
    dragBar_->setFocusPolicy(Qt::NoFocus);
    dragBar_->setCursor(Qt::SizeAllCursor);
    dragBar_->setMinimumHeight(26);
    dragBar_->installEventFilter(this);
    root->addWidget(dragBar_);

    search_ = new QLineEdit(this);
    search_->setObjectName(QStringLiteral("quickSearchInput"));
    search_->setPlaceholderText(QStringLiteral("搜索全部短语（关键词 / 拼音 / 首字母）…"));
    search_->setClearButtonEnabled(true);
    search_->setMinimumHeight(42);
    search_->setAccessibleName(QStringLiteral("搜索全部短语"));
    root->addWidget(search_);

    results_ = new QListWidget(this);
    results_->setObjectName(QStringLiteral("quickSearchResults"));
    results_->setSelectionMode(QAbstractItemView::SingleSelection);
    results_->setSelectionBehavior(QAbstractItemView::SelectRows);
    results_->setFocusPolicy(Qt::NoFocus);
    results_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    results_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    results_->setSpacing(2);
    results_->setUniformItemSizes(true);
    results_->setWordWrap(false);
    root->addWidget(results_, 1);

    preview_ = new QPlainTextEdit(this);
    preview_->setObjectName(QStringLiteral("quickSearchPreview"));
    preview_->setAccessibleName(QStringLiteral("短语正文预览"));
    preview_->setReadOnly(true);
    preview_->setTabChangesFocus(true);
    preview_->setPlaceholderText(QStringLiteral("选择一条短语以查看预览"));
    root->addWidget(preview_);

    hint_ = new QLabel(QStringLiteral("↑ ↓ 选择    Enter 插入    Esc 关闭"), this);
    hint_->setObjectName(QStringLiteral("quickSearchHint"));
    hint_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    root->addWidget(hint_);

    setStyleSheet(QStringLiteral(
        "#quickSearchPalette {"
        " background: #fbfcfe; border: 1px solid #d8e0ea; border-radius: 12px;"
        "}"
        "QLabel#quickSearchDragBar { color: #465365; padding-left: 4px;"
        " font-size: 12px; font-weight: 600; border-bottom: 1px solid #e4e9ef; }"
        "QLineEdit#quickSearchInput {"
        " background: #ffffff; color: #182230; border: 1px solid #cfd8e3;"
        " border-radius: 8px; padding: 7px 12px; font-size: 14px;"
        "}"
        "QLineEdit#quickSearchInput:focus { border: 1px solid #4b91d1; }"
        "QListWidget#quickSearchResults {"
        " background: transparent; border: none; outline: none; color: #253244;"
        "}"
        "QListWidget#quickSearchResults::item {"
        " padding: 9px 10px; margin: 1px 0; border-radius: 7px; min-height: 22px;"
        "}"
        "QListWidget#quickSearchResults::item:selected {"
        " background: #e8f1fb; color: #163b60;"
        "}"
        "QPlainTextEdit#quickSearchPreview {"
        " background: #f1f4f8; color: #465365; border: 1px solid #e4e9ef;"
        " border-radius: 8px; padding: 9px 11px;"
        "}"
        "QLabel#quickSearchHint { color: #536174; font-size: 12px; padding-right: 2px; }"
    ));

    auto *up = new QShortcut(QKeySequence(Qt::Key_Up), this);
    up->setContext(Qt::WidgetWithChildrenShortcut);
    connect(up, &QShortcut::activated, this, [this] { moveSelection(-1); });

    auto *down = new QShortcut(QKeySequence(Qt::Key_Down), this);
    down->setContext(Qt::WidgetWithChildrenShortcut);
    connect(down, &QShortcut::activated, this, [this] { moveSelection(1); });

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &QDialog::reject);

    connect(search_, &QLineEdit::returnPressed, this, &QuickSearchPalette::activateRequested);
    connect(results_, &QListWidget::itemActivated, this, [this](QListWidgetItem *) {
        emit activateRequested();
    });
}

QLineEdit *QuickSearchPalette::searchEdit() const {
    return search_;
}

QListWidget *QuickSearchPalette::results() const {
    return results_;
}

void QuickSearchPalette::setPreview(const QString &group, const QString &body) {
    preview_->setExtraSelections({});
    if (body.isEmpty()) {
        preview_->clear();
        return;
    }
    const QString prefix=QStringLiteral("分组：%1\n").arg(group);
    preview_->setPlainText(prefix+body);
    const auto terms=PhraseSearch::queryTerms(search_->text());
    const auto spans=PhraseSearch::literalRanges(preview_->toPlainText(),terms);
    QList<QTextEdit::ExtraSelection> marks;
    for(const auto &span:spans){
        QTextEdit::ExtraSelection mark;
        mark.cursor=QTextCursor(preview_->document());
        mark.cursor.setPosition(span.first);
        mark.cursor.setPosition(span.first+span.second,QTextCursor::KeepAnchor);
        mark.format.setBackground(QColor("#ffe4a0"));
        mark.format.setForeground(QColor("#382a12"));
        marks.append(mark);
    }
    preview_->setExtraSelections(marks);
    QTextCursor focus(preview_->document());
    // Scroll to the first body hit, not a group-only match.
    for(const auto &span:spans)if(span.first>=prefix.size()){focus.setPosition(span.first);break;}
    preview_->setTextCursor(focus);
    preview_->ensureCursorVisible();
}

void QuickSearchPalette::setHintText(const QString &text) {
    hint_->setText(text);
}

void QuickSearchPalette::setResultCount(int count) {
    const QPoint oldCenter = frameGeometry().center();
    QScreen *screen = isVisible() ? QGuiApplication::screenAt(oldCenter)
                                  : QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect area = screen ? screen->availableGeometry() : QRect(0, 0, 800, 600);

    ensurePolished();
    const int previewLine = preview_->fontMetrics().lineSpacing();
    const int rowHeight = qMax(results_->sizeHintForRow(0), results_->fontMetrics().height())
                          + 2 * results_->spacing();
    const QMargins margins = layout()->contentsMargins();
    const int fixedHeight = margins.top() + margins.bottom() + 4 * layout()->spacing()
                            + qMax(search_->minimumHeight(), search_->sizeHint().height())
                            + qMax(dragBar_->minimumHeight(), dragBar_->sizeHint().height())
                            + hint_->sizeHint().height() + 2 * results_->frameWidth();
    const int maxHeight = qMax(1, area.height() - 20);
    const int previewHeight = qBound(2 * previewLine + 28,
                                     maxHeight - fixedHeight - rowHeight,
                                     4 * previewLine + 28);
    preview_->setFixedHeight(previewHeight);

    const int fittingRows = qMax(1, (maxHeight - fixedHeight - previewHeight) / rowHeight);
    const int rows = qMin(qBound(1, count, 6), fittingRows);
    const int height = qMin(maxHeight, fixedHeight + previewHeight + rows * rowHeight);
    setFixedSize(qMin(640, qMax(1, area.width() - 20)), height);
    if (isVisible()) {
        const QPoint topLeft = oldCenter - rect().center();
        move(qBound(area.left(), topLeft.x(), qMax(area.left(), area.right() - width() + 1)),
             qBound(area.top(), topLeft.y(), qMax(area.top(), area.bottom() - height + 1)));
    }
}

void QuickSearchPalette::showCentered() {
    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (screen) {
        const QRect area = screen->availableGeometry();
        move(area.center() - rect().center());
    }
    show();
    raise();
    activateWindow();
    search_->setFocus(Qt::ShortcutFocusReason);
    search_->selectAll();
}

void QuickSearchPalette::moveSelection(int direction) {
    const int count = results_->count();
    if (count <= 0) return;
    int row = results_->currentRow();
    if (row < 0) row = direction > 0 ? -1 : count;
    row = qBound(0, row + direction, count - 1);
    results_->setCurrentRow(row);
    if (auto *item = results_->currentItem()) results_->scrollToItem(item);
}

bool QuickSearchPalette::eventFilter(QObject *watched, QEvent *event) {
    if (watched == dragBar_) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton) break;
            dragOffset_ = mouse->globalPosition().toPoint() - pos();
            dragging_ = true;
            return true;
        }
        case QEvent::MouseMove: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (!dragging_ || !mouse->buttons().testFlag(Qt::LeftButton)) {
                dragging_ = false;
                break;
            }
            const QPoint global = mouse->globalPosition().toPoint();
            QPoint target = global - dragOffset_;
            if (auto *screen = QGuiApplication::screenAt(global)) {
                const QRect area = screen->availableGeometry();
                target.setX(qBound(area.left(), target.x(), qMax(area.left(), area.right() - width() + 1)));
                target.setY(qBound(area.top(), target.y(), qMax(area.top(), area.bottom() - height() + 1)));
            }
            move(target);
            return true;
        }
        case QEvent::MouseButtonRelease:
            if (static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton || !dragging_) break;
            dragging_ = false;
            return true;
        case QEvent::UngrabMouse:
        case QEvent::Hide:
            dragging_ = false;
            break;
        default:
            break;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void QuickSearchPalette::focusOutEvent(QFocusEvent *event) {
    QDialog::focusOutEvent(event);
    QTimer::singleShot(0, this, [this] {
        if (isVisible() && !isActiveWindow() && !QApplication::activePopupWidget())
            emit focusLost();
    });
}
