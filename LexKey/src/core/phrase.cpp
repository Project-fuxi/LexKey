#include "core/phrase.h"

#include "core/files.h"
#include "core/groupmodel.h"
#include "core/settings.h"
#include "core/version.h"

#include <QColor>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QListWidgetItem>
#include <QSet>
#include <QStringList>
#include <algorithm>

namespace {

// 悬停提示按每行约 50 个字符折行，超过 maxLines 行时最后一行换成省略号
QString clampTooltipText(const QString &text, int maxLines) {
    const int maxCharsPerLine = 50;
    QStringList lines;
    for (const QString &raw : text.split('\n')) {
        if (raw.length() <= maxCharsPerLine) {
            lines << raw;
            continue;
        }
        for (int i = 0; i < raw.length(); i += maxCharsPerLine)
            lines << raw.mid(i, maxCharsPerLine);
    }
    if (lines.size() > maxLines) {
        lines = lines.mid(0, maxLines - 1);
        lines << "……";
    }
    return lines.join('\n');
}

} // namespace

namespace PhraseItem {

QListWidgetItem *create(const QString &text, const QString &remark, const QString &group, const QString &hotkey) {
    auto *item = new QListWidgetItem();
    item->setData(PhraseRole::Text, text);
    item->setData(PhraseRole::Remark, remark);
    item->setData(PhraseRole::Group, group);
    item->setData(PhraseRole::Hotkey, hotkey);
    refreshDisplay(item);
    return item;
}

QString text(const QListWidgetItem *item) {
    return item->data(PhraseRole::Text).toString();
}
QString remark(const QListWidgetItem *item) {
    return item->data(PhraseRole::Remark).toString();
}
QString searchAlias(const QListWidgetItem *item) {
    return item->data(PhraseRole::SearchAlias).toString();
}
QString group(const QListWidgetItem *item) {
    return item->data(PhraseRole::Group).toString();
}
QString hotkey(const QListWidgetItem *item) {
    return item->data(PhraseRole::Hotkey).toString();
}

int invocationCount(const QListWidgetItem *item){
    return qBound(0,item->data(PhraseRole::InvocationCount).toInt(),1000000);
}
void recordInvocation(QListWidgetItem *item){
    if(item)item->setData(PhraseRole::InvocationCount,qMin(1000000,invocationCount(item)+1));
}
QVector<QListWidgetItem*> frequentlyUsed(const QListWidget &list,int limit){
    QVector<QListWidgetItem*> result;
    for(int i=0;i<list.count();++i)if(invocationCount(list.item(i))>0)result.append(list.item(i));
    std::stable_sort(result.begin(),result.end(),[](const auto *a,const auto *b){return invocationCount(a)>invocationCount(b);});
    if(result.size()>qMax(0,limit))result.resize(qMax(0,limit));
    return result;
}
void setText(QListWidgetItem *item, const QString &value) {
    item->setData(PhraseRole::Text, value);
}
void setRemark(QListWidgetItem *item, const QString &value) {
    item->setData(PhraseRole::Remark, value);
}
void setSearchAlias(QListWidgetItem *item, const QString &value) {
    item->setData(PhraseRole::SearchAlias, value);
}
void setGroup(QListWidgetItem *item, const QString &value) {
    item->setData(PhraseRole::Group, value);
}
void setHotkey(QListWidgetItem *item, const QString &value) {
    item->setData(PhraseRole::Hotkey, value);
}

void refreshDisplay(QListWidgetItem *item) {
    const QString body = text(item);
    const QString note = remark(item);
    if (note.isEmpty()) {
        item->setToolTip(clampTooltipText(body, 30));
        item->setText(body);
        item->setForeground(QColor("#323130"));
        return;
    }
    // 有备注时正文最多 20 行，分隔线占 1 行，给备注留 7 行，总高仍控制在 30 行内
    item->setToolTip(clampTooltipText(body, 20) + "\n────────────────────────\n" + clampTooltipText(note, 7));
    item->setText(note);
    item->setForeground(QColor("#2E7D32"));
}

} // namespace PhraseItem

namespace {

const char *const kDefaultGroup = "短语1";

} // namespace

namespace PhraseStore {

void load(QListWidget &list, GroupModel &groups) {
    const QString path = Paths::phrasesFile();
    QJsonObject root;
    if (DataFile::readObject(path, root)) {
        if (root.value("groups").isArray()) {
            list.clear();
            QVector<Group> loaded;
            QSet<QString> names;
            for (const QJsonValue &groupValue : root.value("groups").toArray()) {
                if (!groupValue.isObject()) continue;
                const QJsonObject group = groupValue.toObject();
                const QString name = group.value("group").toString();
                // 手改出来的同名分组只留第一个，短语都归到它名下
                if (!names.contains(name)) {
                    names.insert(name);
                    const int itemHeight = group.value("item_height").toInt();
                    loaded.append({name, itemHeight > 0 ? itemHeight : Settings::defaultItemHeight(), qMax(1, group.value("columns").toInt(1))});
                }
                for (const QJsonValue &phraseValue : group.value("phrases").toArray()) {
                    if (!phraseValue.isObject()) continue;
                    const QJsonObject phrase = phraseValue.toObject();
                    auto *item=PhraseItem::create(phrase.value("text").toString(), phrase.value("remark").toString(), name, phrase.value("hotkey").toString());
                    item->setData(PhraseRole::SearchAlias, phrase.value("search_alias").toString());
                    item->setData(PhraseRole::Favorite,phrase.value("favorite").toBool(false));
                    item->setData(PhraseRole::InvocationCount,qBound(0,phrase.value("invocations").toInt(),1000000));
                    list.addItem(item);
                }
            }
            if (loaded.isEmpty()) loaded.append({kDefaultGroup, Settings::defaultItemHeight(), 1});
            groups.reset(loaded);
            return;
        }
        DataFile::setAsideBroken(path); // 是 JSON 对象却没有分组数组，多半是手改坏了，同样留底
    }

    const int defaultHeight = Settings::defaultItemHeight();
    groups.reset({{kDefaultGroup, defaultHeight, 1}, {"其他短语", defaultHeight, 1}});
    list.clear();
    list.addItem(PhraseItem::create("点一下短语，就会输入到光标处~", "使用示例（先定位其他应用的光标）", kDefaultGroup, ""));
    save(list, groups);
}

bool save(const QListWidget &list, const GroupModel &groups) {
    if (Settings::writesFrozen()) return false;
    return DataFile::writeJson(Paths::phrasesFile(), QJsonDocument(fileContent(toJson(list, groups))));
}

QJsonObject fileContent(const QJsonArray &groups) {
    QJsonObject root;
    root["version"] = kAppVersion;
    root["groups"] = groups;
    return root;
}

QJsonArray toJson(const QListWidget &list, const GroupModel &groups) {
    QStringList names;
    QHash<QString,int> indices;
    names.reserve(groups.count());indices.reserve(groups.count());
    for(int i=0;i<groups.count();++i){
        const auto name=groups.name(i);
        if(!indices.contains(name))indices.insert(name,i);
        names.append(name);
    }
    QVector<QJsonArray> phrases(names.size());
    for (int i = 0; i < list.count(); ++i) {
        const QListWidgetItem *item = list.item(i);
        // 按理每条短语的分组都在分组表里；万一不在（哪条代码路径漏改了分组名），宁可多出一个分组也不丢短语
        const auto name=PhraseItem::group(item);
        int index=indices.value(name,-1);
        if(index<0){
            index=names.size();
            names.append(name);indices.insert(name,index);
            phrases.append(QJsonArray());
        }
        QJsonObject phrase;
        phrase["text"] = PhraseItem::text(item);
        phrase["remark"] = PhraseItem::remark(item);
        phrase["hotkey"] = PhraseItem::hotkey(item);
        if (!PhraseItem::searchAlias(item).trimmed().isEmpty())
            phrase["search_alias"] = PhraseItem::searchAlias(item);
        if(item->data(PhraseRole::Favorite).toBool())phrase["favorite"]=true;
        if(PhraseItem::invocationCount(item)>0)phrase["invocations"]=PhraseItem::invocationCount(item);
        phrases[index].append(phrase);
    }
    QJsonArray result;
    for (int i = 0; i < names.size(); ++i) {
        QJsonObject group;
        group["group"] = names[i];
        group["item_height"] = groups.itemHeight(i); // 补出来的分组下标越界，取默认行高、1 列
        group["columns"] = groups.columns(i);
        group["phrases"] = phrases[i];
        result.append(group);
    }
    return result;
}

QJsonArray fromLegacy(const QJsonArray &groups, const QJsonArray &phrases, int defaultItemHeight) {
    QStringList names;
    QVector<QJsonObject> merged;
    QVector<QJsonArray> mergedPhrases;
    auto groupIndex = [&](const QString &name) {
        int index = names.indexOf(name);
        if (index >= 0) return index;
        names.append(name);
        QJsonObject group;
        group["group"] = name;
        group["item_height"] = defaultItemHeight;
        group["columns"] = 1;
        merged.append(group);
        mergedPhrases.append(QJsonArray());
        return int(names.size()) - 1;
    };
    for (const QJsonValue &value : groups) {
        if (!value.isObject()) continue;
        const QJsonObject old = value.toObject();
        if (names.contains(old.value("tab").toString())) continue;
        QJsonObject &group = merged[groupIndex(old.value("tab").toString())];
        if (old.value("item_height").toInt() > 0) group["item_height"] = old.value("item_height").toInt();
        group["columns"] = qMax(1, old.value("columns").toInt(1)); // 很老的版本没有 columns 字段
    }
    for (const QJsonValue &value : phrases) {
        if (!value.isObject()) continue;
        const QJsonObject old = value.toObject();
        const QString name = old.value("tab").toString();
        QJsonObject phrase;
        phrase["text"] = old.value("text").toString();
        phrase["remark"] = old.value("remark").toString();
        phrase["hotkey"] = old.value("hotkey").toString();
        mergedPhrases[groupIndex(name.isEmpty() ? kDefaultGroup : name)].append(phrase); // 很老的版本没有分组
    }
    QJsonArray result;
    for (int i = 0; i < merged.size(); ++i) {
        merged[i]["phrases"] = mergedPhrases[i];
        result.append(merged[i]);
    }
    return result;
}

} // namespace PhraseStore

namespace PhraseBatch {

QString chooseSeparator(const QStringList &texts) {
    QSet<int> taken;
    for (const QString &text : texts) {
        for (const QString &line : text.split('\n')) {
            if (line.size() >= 5 && line.count('-') == line.size()) taken.insert(line.size());
        }
    }
    int length = 5;
    while (taken.contains(length))
        ++length;
    return QString(length, '-');
}

QString join(const QStringList &texts, const QString &separator) {
    return texts.join("\n" + separator + "\n");
}

QStringList split(const QString &text, const QString &separator) {
    QString normalized = text;
    normalized.replace("\r\n", "\n");
    normalized.replace('\r', '\n');
    QStringList texts;
    QStringList lines;
    const auto flush = [&]() {
        const QString segment = lines.join('\n');
        if (!segment.trimmed().isEmpty()) texts.append(segment);
        lines.clear();
    };
    for (const QString &line : normalized.split('\n')) {
        if (line == separator) flush();
        else lines.append(line);
    }
    flush();
    return texts;
}

QStringList splitLines(const QString &text) {
    QString normalized = text;
    normalized.replace("\r\n", "\n");
    normalized.replace('\r', '\n');
    QStringList texts;
    for (const QString &line : normalized.split('\n')) {
        if (!line.trimmed().isEmpty()) texts.append(line);
    }
    return texts;
}

static bool parseTable(const QString &text,QChar delimiter,int maxColumns,QList<QStringList> &rows,int &badRow) {
    rows.clear();
    badRow = 0;
    QString input = text;
    if (input.startsWith(QChar(0xfeff))) input.remove(0,1);
    input.replace("\r\n", "\n");
    input.replace('\r', '\n');
    QStringList cells;
    QString cell;
    enum class State { Start, Plain, Quoted, Closed };
    State state = State::Start;
    int record = 1;
    const auto fail = [&]() { badRow = record; rows.clear(); return false; };
    const auto endCell = [&]() { cells.append(cell); cell.clear(); state = State::Start; };
    const auto endRow = [&]() {
        endCell();
        if (cells.size() == 1 && cells.first().trimmed().isEmpty()) { cells.clear(); ++record; return true; }
        if (cells.size()>maxColumns || rows.size()>=5000) return fail();
        rows.append(cells);
        cells.clear(); ++record;
        return true;
    };
    for (qsizetype i=0; i<input.size(); ++i) {
        const QChar ch = input.at(i);
        if (state == State::Quoted) {
            if (ch == '"') {
                if (i+1 < input.size() && input.at(i+1) == '"') { cell += ch; ++i; }
                else state = State::Closed;
            } else cell += ch;
        } else if (ch == delimiter) {
            endCell();
            if (cells.size() >= maxColumns) return fail();
        } else if (ch == '\n') {
            if (!endRow()) return false;
        } else if (state == State::Closed) return fail();
        else if (ch == '"') {
            if (state != State::Start) return fail();
            state = State::Quoted;
        } else {
            state = State::Plain; cell += ch;
        }
    }
    if (state == State::Quoted) return fail();
    if (!cells.isEmpty() || state != State::Start || !cell.isEmpty())
        if (!endRow()) return false;
    return true;
}

bool parseCsvPairs(const QString &text,QList<QPair<QString,QString>> &rows,int &badRow){
    rows.clear();QList<QStringList> table;
    if(!parseTable(text,QLatin1Char(','),2,table,badRow))return false;
    for(int i=0;i<table.size();++i){
        if(table[i].size()!=2||table[i][1].trimmed().isEmpty()){rows.clear();badRow=i+1;return false;}
        rows.append({table[i][0],table[i][1]});
    }
    return true;
}
bool parseMetadataTable(const QString &text,QChar delimiter,QList<ImportRecord> &rows,QString &error){
    rows.clear();error.clear();QList<QStringList> table;int bad=0;
    auto fail=[&](const QString &message){rows.clear();error=message;return false;};
    if(text.size()>4*1024*1024||!parseTable(text,delimiter,4,table,bad))
        return fail(QStringLiteral("表格格式无效（记录 %1；最多 4 列、5000 条记录）。").arg(bad));
    if(table.size()<2)return fail(QStringLiteral("需要表头及至少一条短语。"));
    QHash<QString,int> columns;
    for(int i=0;i<table.first().size();++i){
        auto key=table.first()[i].trimmed().toLower();
        if(key=="名称"||key=="备注"||key=="remark")key="name";
        else if(key=="正文"||key=="text")key="body";
        else if(key=="搜索别名"||key=="别名"||key=="search_alias")key="alias";
        else if(key=="收藏")key="favorite";
        if(!QStringList{"name","body","alias","favorite"}.contains(key)||columns.contains(key))
            return fail(QStringLiteral("未知或重复的表头：%1").arg(key.left(60)));
        columns[key]=i;
    }
    if(!columns.contains("body"))return fail(QStringLiteral("缺少正文列。"));
    for(int i=1;i<table.size();++i){
        const auto &cells=table[i];
        if(cells.size()!=columns.size())return fail(QStringLiteral("第 %1 条记录列数不一致。").arg(i+1));
        auto value=[&](const QString &key){return columns.contains(key)?cells[columns[key]]:QString();};
        ImportRecord row{value("name"),value("body"),value("alias"),false};
        const auto favorite=value("favorite").trimmed().toLower();
        if(QStringList{"1","true","yes","是"}.contains(favorite))row.favorite=true;
        else if(!QStringList{"","0","false","no","否"}.contains(favorite))
            return fail(QStringLiteral("第 %1 条记录收藏值无效。").arg(i+1));
        if(row.body.trimmed().isEmpty()||row.body.contains(QChar(0))||row.name.contains(QChar(0))||row.alias.contains(QChar(0))||row.alias.contains(QLatin1Char('\n')))
            return fail(QStringLiteral("第 %1 条记录正文或别名无效。").arg(i+1));
        rows.append(row);
    }
    return true;
}
QVector<int> planNamedMerge(const QList<QPair<QString,QString>> &existing,
                            const QList<QPair<QString,QString>> &incoming) {
    QHash<QString,QList<int>> indexes;
    QHash<QString,QSet<QString>> existingBodies, incomingBodies, seen;
    for(int i=0;i<existing.size();++i){
        indexes[existing[i].first].append(i);
        existingBodies[existing[i].first].insert(existing[i].second);
    }
    for(const auto &entry:incoming)incomingBodies[entry.first].insert(entry.second);
    QVector<int> result;
    result.reserve(incoming.size());
    for(const auto &entry:incoming){
        const auto &name=entry.first;
        const auto &body=entry.second;
        if(existingBodies.value(name).contains(body)||seen[name].contains(body)){
            result.append(-2);continue;
        }
        seen[name].insert(body);
        if(name.trimmed().isEmpty()){result.append(-1);continue;}
        const auto positions=indexes.value(name);
        if(positions.size()>1||incomingBodies.value(name).size()>1){result.append(-3);continue;}
        result.append(positions.isEmpty()?-1:positions.first());
    }
    return result;
}

QVector<int> matchByText(const QStringList &oldTexts, const QStringList &newTexts) {
    QHash<QString, QList<int>> unclaimed;
    for (int i = 0; i < oldTexts.size(); ++i)
        unclaimed[oldTexts[i]].append(i);
    QVector<int> match;
    match.reserve(newTexts.size());
    for (const QString &text : newTexts) {
        auto it = unclaimed.find(text);
        match.append(it == unclaimed.end() || it->isEmpty() ? -1 : it->takeFirst());
    }
    return match;
}

} // namespace PhraseBatch
