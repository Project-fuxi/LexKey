#include "core/assettransfer.h"
#include "core/phrase.h"
#include "core/groupmodel.h"
#include "core/settings.h"
#include "core/files.h"
#include <QListWidget>
#include <QHash>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QSaveFile>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QXmlStreamReader>
#include <QSignalBlocker>
#include <private/qzipreader_p.h>
#include "xlsxdocument.h"
#include "xlsxcell.h"
#include "xlsxcellrange.h"
#include "xlsxworksheet.h"
#include <algorithm>
namespace AssetTransfer {
static constexpr int maxRows=5000;
static constexpr qint64 maxFile=16*1024*1024;
static constexpr qint64 maxExpanded=64*1024*1024;
static bool validGroup(const QString &s){
    return !s.trimmed().isEmpty()&&s.size()<=128&&!s.contains(QChar(0))&&!s.contains(QLatin1Char('\n'))&&!s.contains(QLatin1Char('\r'));
}
static bool validLayout(const GroupLayout &g){
    return validGroup(g.name)&&(g.height==0||(g.height>=10&&g.height<=100))&&g.columns>=1&&g.columns<=10;
}
static bool valid(const Row &r){
    return validGroup(r.group)&&!r.body.trimmed().isEmpty()
        &&r.body.size()<=32767&&r.name.size()<=32767&&r.alias.size()<=32767
        &&!r.group.contains(QChar(0))&&!r.name.contains(QChar(0))&&!r.body.contains(QChar(0))
        &&!r.alias.contains(QChar(0))&&!r.alias.contains(QLatin1Char('\n'));
}
static QByteArray key(const Row &r,bool nameOnly){
    QJsonArray a{r.group,r.name};
    if(!nameOnly){a.append(r.body);a.append(r.alias);a.append(r.favorite);}
    return QJsonDocument(a).toJson(QJsonDocument::Compact);
}
static bool same(const Row&a,const Row&b){
    return a.group==b.group&&a.name==b.name&&a.body==b.body&&a.alias==b.alias&&a.favorite==b.favorite;
}
QList<Row> snapshot(const QListWidget &list){
    QList<Row> out;
    for(int i=0;i<list.count();++i){
        const auto *item=list.item(i);
        out.append({PhraseItem::group(item),PhraseItem::remark(item),PhraseItem::text(item),PhraseItem::searchAlias(item),item->data(PhraseRole::Favorite).toBool(),true,true});
    }
    return out;
}
Plan plan(const QList<Row> &existing,const QStringList &groups,const QList<Row> &incoming,bool merge,const QList<GroupLayout> &layouts){
    Plan p;
    auto fail=[&](const QString &error){Plan f;f.error=error;return f;};
    if((incoming.isEmpty()&&layouts.isEmpty())||incoming.size()>maxRows||layouts.size()>maxRows)return fail(QStringLiteral("没有可导入的记录，或记录超过 5000 条。"));
    QHash<QByteArray,QList<int>> names;
    QSet<QByteArray> exact;
    QHash<QByteArray,Row> incomingNamed;
    QSet<QString> known(groups.begin(),groups.end());
    QSet<QString> declared;
    for(const auto &g:layouts){
        if(!validLayout(g)||declared.contains(g.name))return fail(QStringLiteral("分组布局无效或重复。"));
        declared.insert(g.name);
        if(!known.contains(g.name)){known.insert(g.name);p.groups.append(g.name);p.layouts.append(g);}
    }
    for(int i=0;i<existing.size();++i){names[key(existing[i],true)].append(i);exact.insert(key(existing[i],false));}
    for(int i=0;i<incoming.size();++i){
        const auto &r=incoming[i];
        if(!valid(r))return fail(QStringLiteral("第 %1 条记录包含无效分组、正文或过长字段。").arg(i+1));
        if(merge&&!r.name.trimmed().isEmpty()){
            const auto k=key(r,true);
            if(incomingNamed.contains(k)){
                const auto old=incomingNamed.value(k);
                if(!same(old,r)||old.hasAlias!=r.hasAlias||old.hasFavorite!=r.hasFavorite)
                    return fail(QStringLiteral("导入表存在相互冲突的同分组同名记录：%1 / %2").arg(r.group,r.name));
            }else incomingNamed.insert(k,r);
        }
    }
    QSet<QByteArray> processed;
    for(auto r:incoming){
        const auto k=key(r,true);
        int target=-1;
        if(merge&&!r.name.trimmed().isEmpty()){
            if(processed.contains(k)){++p.skipped;continue;}
            processed.insert(k);
            const auto positions=names.value(k);
            if(positions.size()>1)return fail(QStringLiteral("短语库存在多个同分组同名条目，无法安全更新：%1 / %2").arg(r.group,r.name));
            if(positions.size()==1){
                target=positions.first();
                if(!r.hasAlias)r.alias=existing[target].alias;
                if(!r.hasFavorite)r.favorite=existing[target].favorite;
                if(same(existing[target],r)){++p.skipped;continue;}
            }
        }
        if(target<0){
            if(!r.hasAlias)r.alias.clear();
            if(!r.hasFavorite)r.favorite=false;
            if(exact.contains(key(r,false))){++p.skipped;continue;}
            exact.insert(key(r,false));++p.added;
        }else ++p.updated;
        if(!known.contains(r.group)){known.insert(r.group);p.groups.append(r.group);}
        p.changes.append({target,r});
    }
    return p;
}
static QString header(QString s){
    s=s.trimmed().toLower();
    if(s=="分组")return "group";
    if(s=="名称"||s=="备注"||s=="remark")return "name";
    if(s=="正文"||s=="text")return "body";
    if(s=="搜索别名"||s=="别名"||s=="search_alias")return "alias";
    if(s=="收藏")return "favorite";
    if(s=="快捷键")return "hotkey";
    if(s=="调用次数"||s=="invocation_count")return "invocations";
    return s;
}
static bool parseFavorite(const QString &s,bool &v){
    const auto t=s.trimmed().toLower();
    if(QStringList{"1","true","yes","是"}.contains(t)){v=true;return true;}
    if(QStringList{"0","false","no","否",""}.contains(t)){v=false;return true;}
    return false;
}
// Only accept bounded, non-macro local workbooks; reject external references and DTDs.
static bool preflight(QByteArray &bytes,QString &error){
    QBuffer buffer(&bytes);buffer.open(QIODevice::ReadOnly);
    QZipReader reader(&buffer);
    const auto entries=reader.fileInfoList();
    if(entries.isEmpty()||entries.size()>256){error=QStringLiteral("工作簿 ZIP 目录无效或过大。");return false;}
    qint64 total=0;QSet<QString> names;
    qint64 columnExpansion=0,cellCount=0,elementCount=0;
    // QXlsx expands column ranges before the post-load dimension check.
    // Bound all XML parts before handing the workbook to that parser.
    constexpr qint64 maxColumnExpansion=65536,maxCells=100000,maxElements=1000000;
    for(const auto &e:entries){
        const auto n=e.filePath;
        if(e.isSymLink||n.startsWith('/')||n.contains('\\')||n.contains(':')||n.contains(QChar(0))||
            n.split('/').contains("..")||n.split('/').contains(".")||names.contains(n.toCaseFolded())||e.size<0||e.size>maxExpanded-total){
            error=QStringLiteral("工作簿含不安全的 ZIP 路径或超出大小限制。");return false;
        }
        names.insert(n.toCaseFolded());total+=e.size;
        if(n.contains("vbaProject",Qt::CaseInsensitive)||n.contains("externalLinks",Qt::CaseInsensitive)||n.startsWith("xl/embeddings/")){
            error=QStringLiteral("不支持带宏、外部链接或嵌入对象的工作簿。");return false;
        }
        if(e.isFile&&(n.endsWith(".xml",Qt::CaseInsensitive)||n.endsWith(".rels",Qt::CaseInsensitive))){
            const auto xml=reader.fileData(n);
            if(xml.size()!=e.size){error=QStringLiteral("工作簿 ZIP 数据长度异常。");return false;}
            QXmlStreamReader parser(xml);
            int depth=0;bool worksheet=false;
            while(!parser.atEnd()){
                const auto token=parser.readNext();
                if(token==QXmlStreamReader::DTD||
                   (token==QXmlStreamReader::StartElement&&parser.name()==QStringLiteral("Relationship")
                   &&parser.attributes().value("TargetMode").compare(QStringLiteral("External"),Qt::CaseInsensitive)==0)){
                    error=QStringLiteral("不支持 XML DTD 或外部引用。");return false;
                }
                if(token==QXmlStreamReader::EndElement){--depth;continue;}
                if(token!=QXmlStreamReader::StartElement)continue;
                if(++depth>64||++elementCount>maxElements){
                    error=QStringLiteral("工作簿 XML 结构过深或过大。");return false;
                }
                if(depth==1)worksheet=parser.name()==QStringLiteral("worksheet");
                if(!worksheet)continue;
                const auto attrs=parser.attributes();
                if(parser.name()==QStringLiteral("col")){
                    bool minOk=false,maxOk=false;
                    const auto min=attrs.value("min").toLongLong(&minOk);
                    const auto max=attrs.value("max").toLongLong(&maxOk);
                    if(!minOk||!maxOk||min<1||max<min||max>16384||max-min+1>maxColumnExpansion-columnExpansion){
                        error=QStringLiteral("工作簿列范围异常或过大。");return false;
                    }
                    columnExpansion+=max-min+1;
                }else if(parser.name()==QStringLiteral("c")&&++cellCount>maxCells){
                    error=QStringLiteral("工作簿单元格数量超出安全限制。");return false;
                }
            }
            if(parser.hasError()){error=QStringLiteral("工作簿 XML 格式无效。");return false;}
        }
    }
    if(!names.contains("[content_types].xml")||!names.contains("xl/workbook.xml")){error=QStringLiteral("不是有效 XLSX 工作簿。");return false;}
    return true;
}
bool read(const QString &path,QList<Row> &rows,QString &error,QList<GroupLayout> *layouts){
    rows.clear();error.clear();if(layouts)layouts->clear();
    QList<GroupLayout> parsedLayouts;
    auto fail=[&](const QString &e){rows.clear();if(layouts)layouts->clear();error=e;return false;};
    QFile f(path);if(!f.open(QIODevice::ReadOnly)||f.size()>maxFile)return fail(QStringLiteral("文件不可读或超过 16 MiB。"));
    auto bytes=f.read(maxFile+1);if(bytes.size()>maxFile||f.error()!=QFileDevice::NoError)return fail(QStringLiteral("文件读取失败。"));
    const auto ext=QFileInfo(path).suffix().toLower();
    if(ext=="json"){
        QJsonParseError pe;const auto doc=QJsonDocument::fromJson(bytes,&pe);
        if(pe.error!=QJsonParseError::NoError||!doc.isObject()||!doc.object().value("groups").isArray())return fail(QStringLiteral("请选择语钥短语 JSON 文件。"));
        QSet<QString> seenGroups;
        for(const auto &g:doc.object().value("groups").toArray()){
            const auto o=g.toObject();const auto group=o.value("group").toString();
            if(!validGroup(group)||seenGroups.contains(group)||seenGroups.size()>=maxRows||!o.value("phrases").isArray())return fail(QStringLiteral("分组结构无效。"));
            seenGroups.insert(group);
            const auto h=o.value("item_height"),c=o.value("columns");
            GroupLayout layout{group,h.isUndefined()?0:h.toInt(-1),c.isUndefined()?1:c.toInt(-1)};
            if(!validLayout(layout))return fail(QStringLiteral("分组布局无效。"));
            parsedLayouts.append(layout);
            for(const auto &x:o.value("phrases").toArray()){
                const auto p=x.toObject();
                if(!p.value("text").isString()||(p.contains("remark")&&!p.value("remark").isString())||
                   (p.contains("search_alias")&&!p.value("search_alias").isString())||(p.contains("favorite")&&!p.value("favorite").isBool()))
                    return fail(QStringLiteral("短语字段类型无效。"));
                Row r{group,p.value("remark").toString(),p.value("text").toString(),p.value("search_alias").toString(),p.value("favorite").toBool(),p.contains("search_alias"),p.contains("favorite")};
                if(!valid(r)||rows.size()>=maxRows)return fail(QStringLiteral("记录无效或超过 5000 条。"));
                rows.append(r);
            }
        }
    }else if(ext=="xlsx"){
        if(!preflight(bytes,error))return false;
        QBuffer buffer(&bytes);buffer.open(QIODevice::ReadOnly);
        QXlsx::Document doc(&buffer);
        if(!doc.load()||doc.sheetNames().isEmpty())return fail(QStringLiteral("无法读取 XLSX 工作簿。"));
        if(!doc.selectSheet(doc.sheetNames().contains(QStringLiteral("短语"))?QStringLiteral("短语"):doc.sheetNames().first()))
            return fail(QStringLiteral("无法打开短语工作表。"));
        auto *sheet=doc.currentWorksheet();
        if(!sheet)return fail(QStringLiteral("请选择普通工作表。"));
        const auto range=sheet->dimension();
        if(!range.isValid()||range.firstRow()!=1||range.firstColumn()!=1||range.lastRow()>maxRows+1||range.lastColumn()>7)
            return fail(QStringLiteral("短语表须从 A1 开始，最多 7 列、5000 条。"));
        QHash<QString,int> columns;
        for(int c=1;c<=range.lastColumn();++c){
            auto cell=sheet->cellAt(1,c);
            if(!cell||cell->hasFormula())return fail(QStringLiteral("表头缺失或含公式。"));
            const auto k=header(cell->value().toString());
            if(!QStringList{"group","name","body","alias","favorite","hotkey","invocations"}.contains(k)||columns.contains(k))
                return fail(QStringLiteral("未知或重复表头：%1").arg(k.left(60)));
            columns[k]=c;
        }
        if(!columns.contains("group")||!columns.contains("body"))return fail(QStringLiteral("分组、正文列必填。"));
        for(int i=2;i<=range.lastRow();++i){
            QHash<QString,QString> cells;bool any=false;
            for(auto it=columns.cbegin();it!=columns.cend();++it){
                auto cell=sheet->cellAt(i,it.value());if(!cell)continue;
                if(cell->hasFormula()||cell->cellType()==QXlsx::Cell::ErrorType||cell->isDateTime())
                    return fail(QStringLiteral("第 %1 行含公式、错误或日期单元格；请先转换为文本。").arg(i));
                const auto value=cell->value().toString();
                any|=!value.isEmpty();cells[it.key()]=value;
            }
            if(!any)continue;
            Row r{cells.value("group"),cells.value("name"),cells.value("body"),cells.value("alias"),false,columns.contains("alias"),columns.contains("favorite")};
            if(!parseFavorite(cells.value("favorite"),r.favorite)||!valid(r))return fail(QStringLiteral("第 %1 行字段无效。").arg(i));
            rows.append(r);
        }
        if(doc.sheetNames().contains(QStringLiteral("分组"))){
            if(!doc.selectSheet(QStringLiteral("分组")))return fail(QStringLiteral("无法打开分组表。"));
            auto *gs=doc.currentWorksheet();if(!gs)return fail(QStringLiteral("分组表类型无效。"));
            const auto dim=gs->dimension();
            if(!dim.isValid()||dim.firstRow()!=1||dim.firstColumn()!=1||dim.lastColumn()!=3||dim.lastRow()>maxRows+1)
                return fail(QStringLiteral("分组表格式无效。"));
            if(gs->read(1,1).toString()!=QStringLiteral("分组")||gs->read(1,2).toString()!=QStringLiteral("行高")||gs->read(1,3).toString()!=QStringLiteral("列数"))
                return fail(QStringLiteral("分组表头无效。"));
            QSet<QString> seen;
            for(int row=2;row<=dim.lastRow();++row){
                for(int col=1;col<=3;++col){const auto cell=gs->cellAt(row,col);if(cell&&cell->hasFormula())return fail(QStringLiteral("分组表不允许公式。"));}
                bool hOk=false,cOk=false;
                GroupLayout g{gs->read(row,1).toString(),gs->read(row,2).toString().toInt(&hOk),gs->read(row,3).toString().toInt(&cOk)};
                if(!hOk||!cOk||!validLayout(g)||seen.contains(g.name))return fail(QStringLiteral("分组表第 %1 行无效。").arg(row));
                seen.insert(g.name);parsedLayouts.append(g);
            }
        }
    }else return fail(QStringLiteral("仅支持 XLSX 或短语 JSON 文件。"));
    if(rows.isEmpty()&&(!layouts||parsedLayouts.isEmpty()))return fail(QStringLiteral("文件中没有短语或分组。"));
    if(layouts)*layouts=parsedLayouts;
    return true;
}
bool write(const QString &path,const QListWidget &list,const GroupModel &groups,QString &error){
    error.clear();
    if(!DataFile::safeExportDestination(path,error))return false;
    const auto ext=QFileInfo(path).suffix().toLower();
    QByteArray payload;
    if(ext=="json"){
        auto array=PhraseStore::toJson(list,groups);
        for(int i=0;i<array.size();++i){
            auto group=array[i].toObject();auto phrases=group["phrases"].toArray();
            for(int j=0;j<phrases.size();++j){
                auto p=phrases[j].toObject();
                if(!p.contains("search_alias"))p["search_alias"]=QString();
                if(!p.contains("favorite"))p["favorite"]=false;
                phrases[j]=p;
            }
            group["phrases"]=phrases;array[i]=group;
        }
        payload=QJsonDocument(PhraseStore::fileContent(array)).toJson(QJsonDocument::Indented);
    }
    else if(ext=="xlsx"){
        if(list.count()>maxRows){error=QStringLiteral("XLSX 最多导出 5000 条，更多请选 JSON。");return false;}
        QXlsx::Document doc;if(!doc.addSheet(QStringLiteral("短语"))||!doc.selectSheet(QStringLiteral("短语"))){error=QStringLiteral("无法创建短语工作表。");return false;}
        auto *sheet=doc.currentWorksheet();
        if(!sheet)return false;
        const QStringList headers{QStringLiteral("分组"),QStringLiteral("名称"),QStringLiteral("正文"),QStringLiteral("搜索别名"),QStringLiteral("收藏"),QStringLiteral("快捷键"),QStringLiteral("调用次数")};
        QXlsx::Format head;head.setFontBold(true);
        for(int c=0;c<headers.size();++c)if(!sheet->writeString(1,c+1,headers[c],head))return false;
        sheet->setColumnWidth(1,2,24);sheet->setColumnWidth(3,3,60);sheet->setColumnWidth(4,7,18);
        for(int i=0;i<list.count();++i){
            const auto *item=list.item(i);
            const QStringList v{PhraseItem::group(item),PhraseItem::remark(item),PhraseItem::text(item),PhraseItem::searchAlias(item),
                item->data(PhraseRole::Favorite).toBool()?"1":"0",PhraseItem::hotkey(item),QString::number(PhraseItem::invocationCount(item))};
            for(int c=0;c<v.size();++c){
                if(v[c].size()>32767){error=QStringLiteral("有字段超过 Excel 单元格长度限制；请选 JSON。");return false;}
                if(!sheet->writeString(i+2,c+1,v[c])){error=QStringLiteral("写入 XLSX 单元格失败。");return false;}
            }
        }
        if(!doc.addSheet(QStringLiteral("分组"))||!doc.selectSheet(QStringLiteral("分组"))){error=QStringLiteral("无法创建分组工作表。");return false;}sheet=doc.currentWorksheet();
        if(!sheet)return false;
        sheet->writeString(1,1,QStringLiteral("分组"),head);sheet->writeString(1,2,QStringLiteral("行高"),head);sheet->writeString(1,3,QStringLiteral("列数"),head);
        for(int i=0;i<groups.count();++i){sheet->writeString(i+2,1,groups.name(i));sheet->writeNumeric(i+2,2,groups.itemHeight(i));sheet->writeNumeric(i+2,3,groups.columns(i));}
        QBuffer buffer(&payload);buffer.open(QIODevice::WriteOnly);
        if(!doc.saveAs(&buffer)){error=QStringLiteral("生成 XLSX 失败。");return false;}
    }else{error=QStringLiteral("请选择 XLSX 或 JSON 文件扩展名。");return false;}
    return DataFile::safeExportDestination(path,error)&&DataFile::writeAtomically(path,payload,error);
}
bool apply(QListWidget &list,GroupModel &groups,const Plan &p,QString &error){
    error.clear();
    if(!p.error.isEmpty()||(p.changes.isEmpty()&&p.groups.isEmpty())||Settings::writesFrozen()){error=QStringLiteral("没有可提交的有效变更。");return false;}
    const int oldCount=groups.count();
    QHash<QString,GroupLayout> layouts;
    for(const auto &g:p.layouts){if(!validLayout(g)||layouts.contains(g.name)){error=QStringLiteral("分组布局无效。");return false;}layouts.insert(g.name,g);}
    QSet<QString> plannedGroups;
    for(const auto &g:p.groups){if(!validGroup(g)||plannedGroups.contains(g)){error=QStringLiteral("分组计划无效。");return false;}plannedGroups.insert(g);}

    QList<QPair<QListWidgetItem*,Row>> modified;
    QList<QListWidgetItem*> added;
    // Validate indices before any changes. Import does not touch existing shortcuts or invocation history.
    QSet<int> indices;
    for(const auto &change:p.changes){
        if(!valid(change.row)||(!groups.contains(change.row.group)&&!plannedGroups.contains(change.row.group))||change.index>=list.count()||change.index< -1||
            (change.index>=0&&indices.contains(change.index))){error=QStringLiteral("导入计划已失效。");return false;}
        if(change.index>=0)indices.insert(change.index);
    }
    {
        QSignalBlocker blockList(&list),blockGroups(&groups);
        for(const auto &group:p.groups)if(!groups.contains(group)){
            const auto layout=layouts.value(group,GroupLayout{group,0,1});
            groups.insert(groups.count(),{group,layout.height,layout.columns});
        }
        for(const auto &c:p.changes){
            QListWidgetItem *item=nullptr;const auto &r=c.row;
            if(c.index<0){item=PhraseItem::create(r.body,r.name,r.group,{});list.addItem(item);added.append(item);}
            else{
                item=list.item(c.index);
                modified.append({item,{PhraseItem::group(item),PhraseItem::remark(item),PhraseItem::text(item),PhraseItem::searchAlias(item),item->data(PhraseRole::Favorite).toBool(),true,true}});
                PhraseItem::setText(item,r.body);PhraseItem::setRemark(item,r.name);
            }
            PhraseItem::setSearchAlias(item,r.alias);item->setData(PhraseRole::Favorite,r.favorite);PhraseItem::refreshDisplay(item);
        }
        if(!PhraseStore::save(list,groups)){
            for(auto *item:added)delete item;
            for(const auto &m:modified){auto *item=m.first;const auto &r=m.second;PhraseItem::setText(item,r.body);PhraseItem::setRemark(item,r.name);PhraseItem::setSearchAlias(item,r.alias);item->setData(PhraseRole::Favorite,r.favorite);PhraseItem::refreshDisplay(item);}
            while(groups.count()>oldCount)groups.remove(groups.count()-1);
            error=QStringLiteral("写入失败，已恢复原短语库。");return false;
        }
    }
    return true;
}
}
