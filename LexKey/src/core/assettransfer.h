#pragma once
#include <QString>
#include <QList>
#include <QStringList>
#include <QJsonArray>
class QListWidget;
class GroupModel;
namespace AssetTransfer {
struct Row {QString group,name,body,alias; bool favorite=false,hasAlias=false,hasFavorite=false;};
struct GroupLayout {QString name;int height=0,columns=1;};
struct Change {int index=-1;Row row;};
struct Plan {QList<Change> changes;QStringList groups;QList<GroupLayout> layouts;int added=0,updated=0,skipped=0;QString error;};
QList<Row> snapshot(const QListWidget &list);
Plan plan(const QList<Row> &existing,const QStringList &groups,const QList<Row> &incoming,bool merge,const QList<GroupLayout> &layouts={});
bool read(const QString &path,QList<Row> &rows,QString &error,QList<GroupLayout> *layouts=nullptr);
bool write(const QString &path,const QListWidget &list,const GroupModel &groups,QString &error);
bool apply(QListWidget &list,GroupModel &groups,const Plan &plan,QString &error);
}
