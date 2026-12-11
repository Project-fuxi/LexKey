#include "ui/batchedit.h"

#include "core/groupmodel.h"
#include "core/phrase.h"
#include "output/outputrunner.h"
#include "ui/grouppanel.h"
#include "ui/mainwindow.h"
#include "ui/phraseeditor.h"
#include "ui/phraselist.h"
#include "ui/stylesheets.h"

#include <algorithm>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QStringDecoder>
#include <QHash>
#include <QSet>
#include <QLineEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QShortcut>
#include <QVBoxLayout>

namespace {

bool editing = false;
constexpr int kOriginal = Qt::UserRole;
constexpr int kBody = Qt::UserRole + 1;
constexpr int kName = Qt::UserRole + 2;
constexpr int kAlias = Qt::UserRole + 3;
constexpr int kFavorite = Qt::UserRole + 4;

struct OriginalPhrase {
    QListWidgetItem *item;
    int row;
    QString body;
    QString name;
    QString alias;
    bool favorite;
};

QList<OriginalPhrase> originalPhrases(const PhraseList &list, const QString &group) {
    QList<OriginalPhrase> data;
    for (int row = 0; row < list.count(); ++row) {
        auto *item = list.item(row);
        if (PhraseItem::group(item) == group) data.append({item, row, PhraseItem::text(item), PhraseItem::remark(item),PhraseItem::searchAlias(item),item->data(PhraseRole::Favorite).toBool()});
    }
    return data;
}

QString rowLabel(const QString &remark, const QString &body) {
    const QString firstLine = body.section(QLatin1Char('\n'), 0, 0).simplified().left(80);
    if (firstLine.isEmpty()) return remark.isEmpty() ? QStringLiteral("空白短语") : remark;
    return remark.isEmpty() ? firstLine : QStringLiteral("%1  ·  %2").arg(remark.simplified().left(80), firstLine);
}

using ImportRows = QList<QPair<QString,QString>>;

void replaceRows(QDialog &owner,QListWidget *rows) {
    QDialog dialog(&owner);
    dialog.setObjectName("batchReplaceDialog");
    dialog.setWindowTitle(QStringLiteral("批量查找替换"));
    dialog.setMinimumWidth(430);
    auto *form=new QFormLayout(&dialog);
    auto *field=new QComboBox(&dialog);
    field->addItems({QStringLiteral("正文"),QStringLiteral("名称 / 备注")});
    form->addRow(QStringLiteral("替换范围"),field);
    auto *find=new QLineEdit(&dialog);find->setObjectName("batchFindText");
    auto *value=new QLineEdit(&dialog);value->setObjectName("batchReplaceText");
    value->setPlaceholderText(QStringLiteral("留空表示删除匹配文字"));
    form->addRow(QStringLiteral("查找"),find);
    form->addRow(QStringLiteral("替换为"),value);
    auto *feedback=new QLabel(&dialog);feedback->setObjectName("batchMeta");feedback->setWordWrap(true);
    form->addRow(feedback);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Cancel,&dialog);
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    auto *confirm=buttons->addButton(QStringLiteral("应用到待保存列表"),QDialogButtonBox::AcceptRole);
    confirm->setObjectName("batchReplaceConfirm");
    form->addRow(buttons);
    const auto role=[&]{return field->currentIndex()?kName:kBody;};
    const auto refresh=[&]{
        int matches=0;
        const auto needle=find->text();
        if(!needle.isEmpty()&&needle!=value->text()){
            for(int i=0;i<rows->count();++i)
                if(rows->item(i)->data(role()).toString().contains(needle,Qt::CaseSensitive))++matches;
        }
        feedback->setText(QStringLiteral("影响 %1 条 · 区分大小写 · 仅在保存更改时写入").arg(matches));
        confirm->setEnabled(matches>0);
    };
    QObject::connect(find,&QLineEdit::textChanged,&dialog,refresh);
    QObject::connect(value,&QLineEdit::textChanged,&dialog,refresh);
    QObject::connect(field,&QComboBox::currentIndexChanged,&dialog,refresh);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    refresh();find->setFocus();
    if(dialog.exec()!=QDialog::Accepted)return;
    for(int i=0;i<rows->count();++i){
        auto *row=rows->item(i);
        auto text=row->data(role()).toString();
        row->setData(role(),text.replace(find->text(),value->text(),Qt::CaseSensitive));
        row->setText(rowLabel(row->data(kName).toString(),row->data(kBody).toString()));
    }
}
 
void runEditor(MainWindow *window, int groupIndex, bool adding, QWidget *owner) {
    if (editing || groupIndex < 0 || groupIndex >= window->groups().count()) return;
    const QString group = window->groups().name(groupIndex);
    auto &list = *window->phraseList();
    const auto originals = originalPhrases(list, group);

    QDialog dialog(owner ? owner : window);
    dialog.setObjectName(adding ? "batchAddDialog" : "batchEditDialog");
    const QString titleText=adding?QStringLiteral("批量添加短语"):QStringLiteral("批量编辑短语");
    dialog.setWindowTitle(titleText);
    dialog.setStyleSheet(StyleSheets::kApp);
    dialog.resize(800,480);
    auto *layout=new QVBoxLayout(&dialog);
    layout->setContentsMargins(18,16,18,16);layout->setSpacing(10);
    auto *title=new QLabel(titleText,&dialog);title->setObjectName("managerTitle");
    layout->addWidget(title);
    auto *description=new QLabel(&dialog);
    description->setObjectName("batchMeta");
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    description->setText(adding?QStringLiteral("添加到「%1」 · 先录入或粘贴，再逐条核对。").arg(group)
                               :QStringLiteral("分组：「%1」 · 可批量替换、排序或移除。未改动的快捷键和搜索别名会保留。").arg(group));
    layout->addWidget(description);
    const auto make=[&](const QString &label,const char *id){
        auto *button=new QPushButton(label,&dialog);
        button->setAutoDefault(false);button->setObjectName(id);return button;
    };
    auto *toolbar=new QHBoxLayout;
    auto *paste=make(QStringLiteral("粘贴多条"),"batchPasteMany");
    paste->setToolTip(QStringLiteral("从文本或表格粘贴多条短语，先暂存，确认后统一保存。"));
    auto *add=make(QStringLiteral("添加一条"),"batchAddOne");
    add->setToolTip(QStringLiteral("添加一条待填写的短语，填写正文后才能保存。"));
    auto *fill=make(QStringLiteral("批量补名称"),"batchFillNames");
    fill->setToolTip(QStringLiteral("按列表顺序补齐未命名短语，不覆盖已有名称"));
    toolbar->addWidget(fill);
    auto *replace=make(QStringLiteral("查找替换"),"batchReplaceMany");
    if(adding){toolbar->addWidget(paste);toolbar->addWidget(add);replace->hide();}
    else {toolbar->addWidget(replace);toolbar->addWidget(add);toolbar->addWidget(paste);}
    auto *count=new QLabel(&dialog);count->setObjectName("batchPhraseCount");
    toolbar->addStretch();toolbar->addWidget(count);
    layout->addLayout(toolbar);

    auto *split=new QSplitter(Qt::Horizontal,&dialog);
    split->setChildrenCollapsible(false);
    auto *left=new QWidget(split);
    auto *leftLayout=new QVBoxLayout(left);leftLayout->setContentsMargins(0,0,0,0);leftLayout->setSpacing(6);
    auto *listHeader=new QHBoxLayout;
    listHeader->addWidget(new QLabel(adding?QStringLiteral("待添加列表"):QStringLiteral("分组内短语"),left),1);
    auto *all=make(QStringLiteral("全选"),"batchSelectAll");
    listHeader->addWidget(all);
    leftLayout->addLayout(listHeader);
    auto *rows=new QListWidget(left);
    rows->setObjectName("batchPhraseRows");
    rows->setSelectionMode(QAbstractItemView::ExtendedSelection);
    rows->setAccessibleDescription(QStringLiteral("按 Ctrl 或 Shift 多选；Delete 移除选中项"));
    rows->setDragDropMode(QAbstractItemView::InternalMove);
    rows->setDefaultDropAction(Qt::MoveAction);
    rows->setDragDropOverwriteMode(false);
    rows->setMinimumWidth(190);
    rows->setTextElideMode(Qt::ElideRight);
    rows->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    leftLayout->addWidget(rows,1);
    auto *rowActions=new QHBoxLayout;
    auto *up=make(QStringLiteral("上移"),"batchRowUp");
    auto *down=make(QStringLiteral("下移"),"batchRowDown");
    auto *remove=make(QStringLiteral("移除"),"batchRemoveOne");
    rowActions->addWidget(up);rowActions->addWidget(down);rowActions->addWidget(remove);rowActions->addStretch();
    leftLayout->addLayout(rowActions);

    auto *pages=new QStackedWidget(split);
    auto *empty=new QWidget(pages);empty->setObjectName("batchEmpty");
    auto *emptyLayout=new QVBoxLayout(empty);
    auto *emptyLabel=new QLabel(adding?QStringLiteral("还没有待添加的短语\n点「粘贴多条」导入，或先添加一条。")
                                      :QStringLiteral("没有选中的短语\n从左侧选择一条，或添加新短语。"),empty);
    emptyLabel->setAlignment(Qt::AlignCenter);emptyLabel->setWordWrap(true);
    emptyLayout->addWidget(emptyLabel,1);
    pages->addWidget(empty);
    auto *form=new QWidget(pages);
    auto *editorLayout=new QVBoxLayout(form);editorLayout->setContentsMargins(0,0,0,0);editorLayout->setSpacing(6);
    auto *nameLabel=new QLabel(QStringLiteral("名称 / 备注（选填）"),form);
    auto *name=new QPlainTextEdit(form);name->setObjectName("batchPhraseName");
    name->setPlaceholderText(QStringLiteral("例如：收件确认"));
    name->setFixedHeight(qMax(38,name->fontMetrics().lineSpacing()*2+14));nameLabel->setBuddy(name);
    auto *bodyLabel=new QLabel(QStringLiteral("短语正文"),form);
    auto *editor=createPhraseTextEdit(form);editor->setObjectName("batchPhraseBody");
    bodyLabel->setBuddy(editor);
    editor->setPlaceholderText(QStringLiteral("输入短语正文，可换行"));
    editorLayout->addWidget(nameLabel);editorLayout->addWidget(name);
    auto *metaLayout=new QHBoxLayout;
    auto *alias=new QLineEdit(form);alias->setObjectName("batchPhraseAlias");
    alias->setPlaceholderText(QStringLiteral("搜索别名（选填）"));
    auto *favorite=new QCheckBox(QStringLiteral("收藏"),form);favorite->setObjectName("batchPhraseFavorite");
    metaLayout->addWidget(alias,1);metaLayout->addWidget(favorite);
    editorLayout->addLayout(metaLayout);
    editorLayout->addWidget(bodyLabel);editorLayout->addWidget(editor,1);
    pages->addWidget(form);

    auto *inputPane=new QWidget(pages);
    auto *inputLayout=new QVBoxLayout(inputPane);
    inputLayout->setContentsMargins(0,0,0,0);
    auto *inputTitle=new QLabel(inputPane);
    inputTitle->setObjectName("managerTitle");
    auto *format=new QCheckBox(QStringLiteral("从表格粘贴名称和正文两列（用 Tab 分隔）"),inputPane);
    format->setObjectName("batchImportNamed");
    auto *csv=new QCheckBox(QStringLiteral("CSV 两列（名称、正文，支持多行正文）"),inputPane);
    csv->setObjectName("batchImportCsv");
    auto *metadata=new QCheckBox(QStringLiteral("按表头导入名称、正文、别名、收藏（新增）"),inputPane);
    metadata->setObjectName("batchImportMetadata");
    metadata->setToolTip(QStringLiteral("CSV 或 TSV 首行表头，列顺序不限；正文必填。只新增，不覆盖已有条目。"));
    auto *header=new QCheckBox(QStringLiteral("第一条为表头"),inputPane);
    header->setObjectName("batchImportHeader");
    auto *skip=new QCheckBox(QStringLiteral("跳过名称和正文均相同的条目"),inputPane);
    skip->setObjectName("batchImportSkipDuplicates");
    auto *merge=new QCheckBox(QStringLiteral("更新同名唯一条目的正文（保留原属性）"),inputPane);
    merge->setObjectName("batchImportMergeNamed");
    merge->setToolTip(QStringLiteral("仅在当前分组内按完全相同的非空名称匹配；同名冲突时拒绝整个批次。"));
    auto *readFile=make(QStringLiteral("读取文件"),"batchImportFile");
    readFile->setToolTip(QStringLiteral("读取 UTF-8 编码的 CSV、TSV 或 TXT 文件，先预览再保存"));
    auto *input=new QPlainTextEdit(inputPane);
    input->setObjectName("batchImportText");
    auto *feedback=new QLabel(inputPane);
    feedback->setObjectName("batchMeta");feedback->setWordWrap(true);feedback->setTextFormat(Qt::PlainText);
    auto *inputActions=new QHBoxLayout;
    auto *cancelInput=make(QStringLiteral("返回列表"),"batchImportCancel");
    auto *confirm=make(QStringLiteral("放入列表"),"batchImportConfirm");
    auto *diff=make(QStringLiteral("查看变更明细"),"batchImportDiff");
    diff->setEnabled(false);
    inputActions->addWidget(readFile);inputActions->addWidget(diff);inputActions->addStretch();inputActions->addWidget(cancelInput);inputActions->addWidget(confirm);
    inputLayout->addWidget(inputTitle);
    auto *formatLabel=new QLabel(QStringLiteral("输入格式"),inputPane);inputLayout->addWidget(formatLabel);
    inputLayout->addWidget(format);
    inputLayout->addWidget(csv);
    inputLayout->addWidget(metadata);
    auto *policyLabel=new QLabel(QStringLiteral("处理规则"),inputPane);inputLayout->addWidget(policyLabel);
    auto *importOptions=new QHBoxLayout; importOptions->addWidget(header); importOptions->addWidget(skip); importOptions->addStretch(); inputLayout->addLayout(importOptions);

    inputLayout->addWidget(merge);
    inputLayout->addWidget(input,1);
    inputLayout->addWidget(feedback);
    inputLayout->addLayout(inputActions);
    pages->addWidget(inputPane);

    split->addWidget(left);split->addWidget(pages);split->setSizes({255,500});split->setStretchFactor(1,1);
    layout->addWidget(split,1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto *reviewPending=buttons->addButton(QStringLiteral("核对待保存变更"),QDialogButtonBox::ActionRole);
    reviewPending->setObjectName("batchPendingReview");
    reviewPending->setAutoDefault(false);
    reviewPending->setEnabled(false);
    auto *save = buttons->button(QDialogButtonBox::Save);
    save->setObjectName("batchPhraseSave");
    save->setText(adding ? QStringLiteral("添加到短语库") : QStringLiteral("保存更改"));
    save->setAutoDefault(false);
    save->setStyleSheet("QPushButton:enabled{background:#1768b0;border-color:#1768b0;color:white;font-weight:600;}"
                        "QPushButton:enabled:hover{background:#125991;}"
                        "QPushButton:enabled:focus{border:2px solid #0d4778;}");
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);

    enum class InputMode { None, Paste, Names };
    InputMode inputMode=InputMode::None;
    const auto unnamed=[&]{
        QList<QListWidgetItem *> targets;
        for(int i=0;i<rows->count();++i)
            if(rows->item(i)->data(kName).toString().trimmed().isEmpty())targets.append(rows->item(i));
        return targets;
    };
    ImportRows imported;
    QList<PhraseBatch::ImportRecord> metadataRows;
    QVector<int> mergePlan;
    QStringList names;
    const auto refreshInput=[&]{
        if(inputMode==InputMode::None)return;
        imported.clear();metadataRows.clear();mergePlan.clear();names.clear();diff->setEnabled(false);
        if(inputMode==InputMode::Names){
            // Keep blank lines as positional skips so names never shift onto the wrong phrase.
            names=input->toPlainText().split(QLatin1Char('\n'));
            const auto expected=unnamed().size();
            // Ignore a final line terminator from a spreadsheet, but not an intentional skipped last row.
            if(names.size()==expected+1&&names.last().isEmpty())names.removeLast();
            const bool any=std::any_of(names.cbegin(),names.cend(),[](const QString &n){return !n.trimmed().isEmpty();});
            feedback->setText(QStringLiteral("%1 条未命名 · 已输入 %2 行 · 空行保留原位").arg(expected).arg(input->toPlainText().isEmpty()?0:names.size()));
            confirm->setEnabled(expected>0&&names.size()==expected&&any);
            return;
        }
        if(metadata->isChecked()){
            QString error;
            const QChar delimiter=format->isChecked()?QLatin1Char('\t'):QLatin1Char(',');
            if(!PhraseBatch::parseMetadataTable(input->toPlainText(),delimiter,metadataRows,error)){
                feedback->setText(error);confirm->setEnabled(false);return;
            }
            feedback->setText(QStringLiteral("%1 条待新增 · 保留别名与收藏 · 确认前不写入短语库").arg(metadataRows.size()));
            confirm->setEnabled(!metadataRows.isEmpty());return;
        }
        int invalid=0;
        if (csv->isChecked()) {
            int badRow=0;
            if (!PhraseBatch::parseCsvPairs(input->toPlainText(), imported, badRow)) {
                feedback->setText(QStringLiteral("CSV 第 %1 条格式无效：需为名称、正文两列，正文非空，最多 5000 条。").arg(badRow));
                confirm->setEnabled(false);return;
            }
            if (header->isChecked() && !imported.isEmpty()) imported.removeFirst();
        } else for(const auto &line:PhraseBatch::splitLines(input->toPlainText())){
            if(!format->isChecked()){imported.append({QString(),line});continue;}
            const auto tab=line.indexOf(QLatin1Char('\t'));
            if(tab<0||line.mid(tab+1).trimmed().isEmpty()){++invalid;continue;}
            imported.append({line.left(tab),line.mid(tab+1)});
        }
        if (!adding && merge->isChecked()) {
            ImportRows existing;
            for(int i=0;i<rows->count();++i)existing.append({rows->item(i)->data(kName).toString(),rows->item(i)->data(kBody).toString()});
            mergePlan=PhraseBatch::planNamedMerge(existing,imported);
            int updates=0,appends=0,skipped=0,conflicts=0;
            QStringList conflictNames;
            for(int i=0;i<mergePlan.size();++i){
                const int decision=mergePlan[i];
                if(decision>=0)++updates;
                else if(decision==-1)++appends;
                else if(decision==-2)++skipped;
                else {++conflicts;if(conflictNames.size()<3&&!conflictNames.contains(imported[i].first))conflictNames.append(imported[i].first.left(48));}
            }
            if(invalid)feedback->setText(QStringLiteral("%1 行格式错误，未导入。").arg(invalid));
            else if(conflicts)feedback->setText(QStringLiteral("%1 条存在同名冲突：%2。请修正名称或关闭更新选项后再导入。").arg(conflicts).arg(conflictNames.join(QStringLiteral("、"))));
            else feedback->setText(QStringLiteral("新增 %1 · 更新 %2 · 跳过 %3 条重复 · 确认前不会写入短语库").arg(appends).arg(updates).arg(skipped));
            confirm->setEnabled(!invalid&&!conflicts&&(updates+appends>0));
            diff->setEnabled(confirm->isEnabled());
            return;
        }
        int skipped=0;
        if (skip->isChecked()) {
            QHash<QString,QSet<QString>> seen;
            if (adding) for (const auto &original:originals) seen[original.name].insert(original.body);
            for (int i=0;i<rows->count();++i)
                seen[rows->item(i)->data(kName).toString()].insert(rows->item(i)->data(kBody).toString());
            ImportRows unique;
            for (const auto &entry:imported) {
                auto &bodies=seen[entry.first];
                if (bodies.contains(entry.second)) { ++skipped; continue; }
                bodies.insert(entry.second);unique.append(entry);
            }
            imported=unique;
        }
        feedback->setText(invalid?QStringLiteral("%1 行缺少 Tab 分隔符或正文。").arg(invalid)
                                 :QStringLiteral("%1 条可加入 · 跳过 %2 条重复 · 确认前不会写入短语库").arg(imported.size()).arg(skipped));
        confirm->setEnabled(!invalid&&!imported.isEmpty());
    };
    const auto refresh=[&]{
        const int current=rows->currentRow();
        const auto picked=rows->selectedItems().size();
        const bool idle=inputMode==InputMode::None;
        const bool single=idle&&picked==1&&rows->currentItem()&&rows->currentItem()->isSelected();
        up->setEnabled(single&&current>0);
        down->setEnabled(single&&current+1<rows->count());
        remove->setEnabled(idle&&picked>0);
        remove->setText(picked>1?QStringLiteral("移除 %1 条").arg(picked):QStringLiteral("移除"));
        all->setEnabled(idle&&rows->count()>0);
        add->setEnabled(idle);
        fill->setEnabled(idle&&!unnamed().isEmpty());
        paste->setEnabled(idle);
        replace->setEnabled(idle&&rows->count()>0);
        rows->setDragEnabled(idle);
        int blank=0;
        bool changed=rows->count()!=originals.size();
        for(int i=0;i<rows->count();++i){
            const auto *row=rows->item(i);
            const int original=row->data(kOriginal).toInt();
            const auto text=row->data(kBody).toString();
            if(text.trimmed().isEmpty())++blank;
            if(original<0||original!=i||text!=originals[i].body||row->data(kName).toString()!=originals[i].name||row->data(kAlias).toString()!=originals[i].alias||row->data(kFavorite).toBool()!=originals[i].favorite)
                changed=true;
        }
        count->setText(blank
            ? QStringLiteral("%1 条 · %2 条缺正文").arg(rows->count()).arg(blank)
            : adding?QStringLiteral("%1 条待添加").arg(rows->count())
                    :QStringLiteral("%1 条%2").arg(rows->count()).arg(changed?QStringLiteral(" · 未保存"):QString()));
        save->setEnabled(idle&&!blank&&(adding?rows->count()>0:changed));
        reviewPending->setEnabled(idle&&(adding?rows->count()>0:changed));
    };
    const auto load=[&]{
        if(inputMode!=InputMode::None){refresh();return;}
        const auto *row=rows->currentItem();
        const QSignalBlocker stopName(name),stopBody(editor),stopAlias(alias),stopFavorite(favorite);
        name->setPlainText(row?row->data(kName).toString():QString());
        editor->setPlainText(row?row->data(kBody).toString():QString());
        alias->setText(row?row->data(kAlias).toString():QString());favorite->setChecked(row&&row->data(kFavorite).toBool());
        pages->setCurrentIndex(row?1:0);refresh();
    };
    const auto makeRow=[&](const QString &label,const QString &text,int i){
        auto *row=new QListWidgetItem(rowLabel(label,text));
        row->setData(kOriginal,i);row->setData(kBody,text);row->setData(kName,label);
        rows->addItem(row);return row;
    };
    if(!adding)for(int i=0;i<originals.size();++i){
        auto *row=makeRow(originals[i].name,originals[i].body,i);
        row->setData(kAlias,originals[i].alias);row->setData(kFavorite,originals[i].favorite);
    }
    QObject::connect(rows,&QListWidget::currentItemChanged,&dialog,[&]{load();});
    QObject::connect(rows,&QListWidget::itemSelectionChanged,&dialog,[&]{refresh();});
    QObject::connect(all,&QPushButton::clicked,rows,&QListWidget::selectAll);
    QObject::connect(rows->model(),&QAbstractItemModel::rowsMoved,&dialog,[&]{refresh();});
    const auto updateRow=[&]{
        if(auto *row=rows->currentItem()){
            row->setData(kName,name->toPlainText());row->setData(kBody,editor->toPlainText());
            row->setData(kAlias,alias->text());row->setData(kFavorite,favorite->isChecked());
            row->setText(rowLabel(name->toPlainText(),editor->toPlainText()));
        }
        refresh();
    };
    QObject::connect(name,&QPlainTextEdit::textChanged,&dialog,updateRow);
    QObject::connect(editor,&QPlainTextEdit::textChanged,&dialog,updateRow);
    QObject::connect(alias,&QLineEdit::textChanged,&dialog,updateRow);
    QObject::connect(favorite,&QCheckBox::toggled,&dialog,updateRow);
    QObject::connect(add,&QPushButton::clicked,&dialog,[&]{rows->setCurrentItem(makeRow({}, {}, -1),QItemSelectionModel::ClearAndSelect);name->setFocus();});
    const auto openInput=[&](InputMode mode){
        inputMode=mode;
        const bool filling=mode==InputMode::Names;
        inputTitle->setText(filling?QStringLiteral("按顺序补名称"):QStringLiteral("粘贴多条短语"));
        formatLabel->setVisible(!filling);policyLabel->setVisible(!filling);diff->setVisible(!filling&&!adding);
        format->setVisible(!filling);
        csv->setVisible(!filling);metadata->setVisible(!filling);header->setVisible(!filling&&csv->isChecked());
        skip->setVisible(!filling);readFile->setVisible(!filling);
        merge->setVisible(!adding&&!filling);
        skip->setEnabled(!metadata->isChecked()&&(!merge->isChecked()||adding));
        merge->setEnabled(!metadata->isChecked());header->setEnabled(!metadata->isChecked());
        input->clear();
        input->setPlaceholderText(filling
            ? QStringLiteral("把名称按左侧未命名短语的顺序贴进来，每行一个，不会覆盖已有名称。")
            : QStringLiteral("每行一条正文，或选择表格格式；也可以直接读取文件。"));
        confirm->setText(filling?QStringLiteral("填入名称"):QStringLiteral("放入列表"));
        pages->setCurrentWidget(inputPane);input->setFocus();refreshInput();refresh();
    };
    const auto closeInput=[&]{
        inputMode=InputMode::None;input->clear();load();
    };
    QObject::connect(input,&QPlainTextEdit::textChanged,&dialog,refreshInput);
    QObject::connect(format,&QCheckBox::toggled,&dialog,[&](bool checked){
        if(checked)csv->setChecked(false);
        refreshInput();
    });
    QObject::connect(csv,&QCheckBox::toggled,&dialog,[&](bool checked){
        if(checked)format->setChecked(false);
        header->setVisible(checked&&inputMode==InputMode::Paste);
        refreshInput();
    });
    QObject::connect(metadata,&QCheckBox::toggled,&dialog,[&](bool checked){
        if(checked&&!format->isChecked())csv->setChecked(true);
        merge->setEnabled(!checked);header->setEnabled(!checked);
        skip->setEnabled(!checked&&(!merge->isChecked()||adding));refreshInput();
    });
    QObject::connect(header,&QCheckBox::toggled,&dialog,refreshInput);
    QObject::connect(skip,&QCheckBox::toggled,&dialog,refreshInput);
    QObject::connect(merge,&QCheckBox::toggled,&dialog,[&](bool checked){
        skip->setEnabled(!checked);refreshInput();
    });
    QObject::connect(readFile,&QPushButton::clicked,&dialog,[&]{
        const QString path=QFileDialog::getOpenFileName(&dialog,QStringLiteral("读取短语文件"),{},
            QStringLiteral("短语文件 (*.csv *.tsv *.txt);;CSV (*.csv);;TSV (*.tsv);;文本 (*.txt)"));
        if(path.isEmpty())return;
        QFile file(path);
        constexpr qint64 maxBytes=4*1024*1024;
        if(!file.open(QIODevice::ReadOnly)||file.size()>maxBytes){
            QMessageBox::warning(&dialog,QStringLiteral("读取失败"),QStringLiteral("文件不可读或超过 4 MiB。"));return;
        }
        const auto bytes=file.read(maxBytes+1);
        QStringDecoder decoder(QStringDecoder::Utf8);
        const QString decoded=decoder(bytes);
        if(file.error()!=QFileDevice::NoError||bytes.size()>maxBytes||decoder.hasError()||decoded.contains(QChar(0))){
            QMessageBox::warning(&dialog,QStringLiteral("读取失败"),QStringLiteral("请选择有效的 UTF-8 CSV、TSV 或 TXT 文件。"));return;
        }
        const QString suffix=QFileInfo(path).suffix().toLower();
        csv->setChecked(suffix=="csv");format->setChecked(suffix=="tsv");header->setChecked(false);
        input->setPlainText(decoded);refreshInput();
    });
    QObject::connect(paste,&QPushButton::clicked,&dialog,[&]{openInput(InputMode::Paste);});
    QObject::connect(fill,&QPushButton::clicked,&dialog,[&]{openInput(InputMode::Names);});
    QObject::connect(cancelInput,&QPushButton::clicked,&dialog,closeInput);
    QObject::connect(diff,&QPushButton::clicked,&dialog,[&]{
        refreshInput();if(!diff->isEnabled())return;
        QDialog review(&dialog);review.setWindowTitle(QStringLiteral("批量导入变更明细"));review.resize(680,440);
        auto *reviewLayout=new QVBoxLayout(&review);
        auto *entries=new QListWidget(&review);auto *detail=new QPlainTextEdit(&review);detail->setReadOnly(true);
        reviewLayout->addWidget(entries,1);reviewLayout->addWidget(detail,2);
        QList<int> indexes;
        for(int i=0;i<mergePlan.size();++i)if(mergePlan[i]>=-1){
            indexes.append(i);entries->addItem(QStringLiteral("%1：%2").arg(mergePlan[i]>=0?QStringLiteral("更新"):QStringLiteral("新增"),imported[i].first));
        }
        QObject::connect(entries,&QListWidget::currentRowChanged,&review,[&](int row){
            if(row<0||row>=indexes.size()){detail->clear();return;}
            const int i=indexes.at(row),decision=mergePlan.at(i);
            const QString old=decision>=0?rows->item(decision)->data(kBody).toString():QString();
            detail->setPlainText((decision>=0?QStringLiteral("旧正文：\n")+old+QStringLiteral("\n\n新正文：\n"):QStringLiteral("新增正文：\n"))+imported[i].second);
        });
        auto *close=new QPushButton(QStringLiteral("返回预览"),&review);reviewLayout->addWidget(close);
        QObject::connect(close,&QPushButton::clicked,&review,&QDialog::accept);
        if(entries->count())entries->setCurrentRow(0);
        review.exec();
    });
    QObject::connect(confirm,&QPushButton::clicked,&dialog,[&]{
        if(inputMode==InputMode::Names){
            const auto targets=unnamed();
            if(targets.size()!=names.size())return;
            for(int i=0;i<targets.size();++i){
                if(names[i].trimmed().isEmpty())continue;
                targets[i]->setData(kName,names[i]);
                targets[i]->setText(rowLabel(names[i],targets[i]->data(kBody).toString()));
            }
        }else if(inputMode==InputMode::Paste){
            refreshInput();
            if(!confirm->isEnabled())return;
            QListWidgetItem *first=nullptr;
            if(metadata->isChecked())for(const auto &entry:metadataRows){
                auto *row=makeRow(entry.name,entry.body,-1);
                row->setData(kAlias,entry.alias);row->setData(kFavorite,entry.favorite);
                if(!first)first=row;
            }
            for(int i=0;i<imported.size();++i){
                const auto &entry=imported[i];
                const int decision=mergePlan.isEmpty()?-1:mergePlan[i];
                if(decision < -1)continue;
                QListWidgetItem *row=nullptr;
                if(decision>=0){
                    row=rows->item(decision);
                    row->setData(kBody,entry.second);
                    row->setText(rowLabel(entry.first,entry.second));
                }else row=makeRow(entry.first,entry.second,-1);
                if(!first)first=row;
            }
            if(first)rows->setCurrentItem(first,QItemSelectionModel::ClearAndSelect);
        }
        closeInput();
    });
    QObject::connect(replace,&QPushButton::clicked,&dialog,[&]{replaceRows(dialog,rows);load();});
    const auto removeSelected=[&]{
        if(inputMode!=InputMode::None)return;
        QList<int> selected;
        for(const auto *row:rows->selectedItems())selected.append(rows->row(row));
        if(selected.isEmpty())return;
        std::sort(selected.begin(),selected.end());
        {
            const QSignalBlocker blocker(rows);
            for(auto it=selected.crbegin();it!=selected.crend();++it)delete rows->takeItem(*it);
            if(rows->count())rows->setCurrentRow(qMin(selected.first(),rows->count()-1),QItemSelectionModel::ClearAndSelect);
        }
        load();
    };
    QObject::connect(remove,&QPushButton::clicked,&dialog,removeSelected);
    auto *deleteKey=new QShortcut(QKeySequence(Qt::Key_Delete),rows);
    deleteKey->setContext(Qt::WidgetShortcut);
    QObject::connect(deleteKey,&QShortcut::activated,&dialog,removeSelected);
    const auto move=[&](int step){
        const int index=rows->currentRow(),dest=index+step;
        if(index<0||dest<0||dest>=rows->count())return;
        auto *row=rows->takeItem(index);rows->insertItem(dest,row);rows->setCurrentItem(row,QItemSelectionModel::ClearAndSelect);load();
    };
    QObject::connect(up,&QPushButton::clicked,&dialog,[&]{move(-1);});
    QObject::connect(down,&QPushButton::clicked,&dialog,[&]{move(1);});
    QObject::connect(reviewPending,&QPushButton::clicked,&dialog,[&]{
        if(!reviewPending->isEnabled())return;
        QDialog review(&dialog);review.setObjectName("batchPendingReviewDialog");
        review.setWindowTitle(QStringLiteral("待保存变更明细"));review.resize(720,460);
        auto *layout=new QVBoxLayout(&review);
        auto *entries=new QListWidget(&review);entries->setObjectName("batchPendingEntries");
        auto *detail=new QPlainTextEdit(&review);detail->setObjectName("batchPendingDetail");detail->setReadOnly(true);
        layout->addWidget(entries,1);layout->addWidget(detail,2);
        struct Entry{int row;int original;};
        QList<Entry> changes;
        QSet<int> kept;
        for(int i=0;i<rows->count();++i){
            auto *row=rows->item(i);const int original=row->data(kOriginal).toInt();
            if(!adding&&original>=0&&original<originals.size()){
                kept.insert(original);const auto &old=originals.at(original);
                if(original==i&&old.name==row->data(kName).toString()&&old.body==row->data(kBody).toString()&&old.alias==row->data(kAlias).toString()&&old.favorite==row->data(kFavorite).toBool())continue;
            }
            changes.append({i,adding?-1:original});
            entries->addItem(QStringLiteral("%1 · %2").arg(original<0||adding?QStringLiteral("新增"):QStringLiteral("修改/移动"),rowLabel(row->data(kName).toString(),row->data(kBody).toString())));
        }
        if(!adding)for(int i=0;i<originals.size();++i)if(!kept.contains(i)){
            changes.append({-1,i});
            entries->addItem(QStringLiteral("移除 · %1").arg(rowLabel(originals.at(i).name,originals.at(i).body)));
        }
        auto format=[](int position,const QString &name,const QString &body,const QString &alias,bool favorite){
            return QStringLiteral("位置：%1\n名称：%2\n别名：%3\n收藏：%4\n正文：\n%5").arg(position+1).arg(name,alias,favorite?QStringLiteral("是"):QStringLiteral("否"),body);
        };
        QObject::connect(entries,&QListWidget::currentRowChanged,&review,[&](int index){
            if(index<0||index>=changes.size()){detail->clear();return;}
            const auto c=changes.at(index);
            QString text;
            if(c.original>=0&&c.original<originals.size()){
                const auto &old=originals.at(c.original);
                text=QStringLiteral("原条目\n")+format(c.original,old.name,old.body,old.alias,old.favorite);
            }
            if(c.row>=0){
                auto *row=rows->item(c.row);
                if(!text.isEmpty())text+=QStringLiteral("\n\n");
                text+=QStringLiteral("待保存条目\n")+format(c.row,row->data(kName).toString(),row->data(kBody).toString(),row->data(kAlias).toString(),row->data(kFavorite).toBool());
            }else text+=QStringLiteral("\n\n保存后移除该条目。");
            detail->setPlainText(text);
        });
        auto *close=new QPushButton(QStringLiteral("返回待保存列表"),&review);layout->addWidget(close);
        QObject::connect(close,&QPushButton::clicked,&review,&QDialog::accept);
        if(entries->count())entries->setCurrentRow(0);
        review.exec();
    });
    if(rows->count())rows->setCurrentRow(0);
    load();
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if(!save->isEnabled())return;
        QList<QListWidgetItem *> added;
        QList<QListWidgetItem *> proposed;
        QList<bool> kept(originals.size(), false);
        if (adding) {
            for (int i=0;i<rows->count();++i) {
                const auto *row=rows->item(i);
                auto *item = PhraseItem::create(row->data(kBody).toString(),row->data(kName).toString(),group,QString());
                PhraseItem::setSearchAlias(item,row->data(kAlias).toString());
                item->setData(PhraseRole::Favorite,row->data(kFavorite).toBool());
                PhraseItem::refreshDisplay(item);
                list.insertItem(originals.isEmpty() ? list.count() : originals.last().row + 1 + added.size(), item);
                added.append(item);
            }
        } else {
            for (int i = 0; i < rows->count(); ++i) {
                const int index = rows->item(i)->data(kOriginal).toInt();
                if (index >= 0) kept[index] = true;
            }
            const auto removed = std::count(kept.cbegin(), kept.cend(), false);
            if (removed && QMessageBox::question(&dialog, QStringLiteral("确认移除"),
                    QStringLiteral("保存后将移除 %1 条短语。继续吗？").arg(removed),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
            for (auto it = originals.crbegin(); it != originals.crend(); ++it) list.takeItem(it->row);
            int insertion = originals.isEmpty() ? list.count() : originals.first().row;
            for (int i = 0; i < rows->count(); ++i) {
                const auto *row = rows->item(i);
                const auto body = row->data(kBody).toString();
                const int index = row->data(kOriginal).toInt();
                QListWidgetItem *item;
                if (index < 0) {
                    item = PhraseItem::create(body,row->data(kName).toString(),group,QString());
                    added.append(item);
                } else {
                    item = originals.at(index).item;
                    PhraseItem::setText(item, body);
                    PhraseItem::setRemark(item,row->data(kName).toString());
                    PhraseItem::refreshDisplay(item);
                }
                PhraseItem::setSearchAlias(item,row->data(kAlias).toString());
                item->setData(PhraseRole::Favorite,row->data(kFavorite).toBool());
                PhraseItem::refreshDisplay(item);
                list.insertItem(insertion++, item);
                proposed.append(item);
            }
        }
        if (!PhraseStore::save(list, window->groups())) {
            for (auto *item : proposed) list.takeItem(list.row(item));
            for (auto *item : added) {
                if (item->listWidget()) list.takeItem(list.row(item));
                delete item;
            }
            if (!adding) for (const auto &original : originals) {
                PhraseItem::setText(original.item, original.body);
                PhraseItem::setRemark(original.item,original.name);
                PhraseItem::setSearchAlias(original.item,original.alias);
                original.item->setData(PhraseRole::Favorite,original.favorite);
                PhraseItem::refreshDisplay(original.item);
                list.insertItem(original.row, original.item);
            }
            window->refreshFilter();
            QMessageBox::warning(&dialog, QStringLiteral("保存失败"),
                                 QStringLiteral("短语库未写入，修改仍在这个窗口里。请检查数据目录后重试。"));
            return;
        }
        if (!adding) for (int i = 0; i < originals.size(); ++i)
            if (!kept.at(i)) delete originals.at(i).item;
        window->commitPhraseChanges(true);
        dialog.accept();
    });

    OutputRunner::stop();
    window->groupPanel()->hide();
    const QScopedValueRollback<bool> active(editing, true);
    refresh();
    dialog.exec();
    window->groupPanel()->applyAlwaysVisible();
}

} // namespace

namespace BatchEdit {
bool isActive() { return editing; }
void start(MainWindow *window, int groupIndex, QWidget *owner) { runEditor(window, groupIndex, false, owner); }
void startAdd(MainWindow *window, int groupIndex, QWidget *owner) { runEditor(window, groupIndex, true, owner); }
} // namespace BatchEdit

