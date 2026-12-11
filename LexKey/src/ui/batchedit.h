#pragma once

class MainWindow;
class QWidget;

// 使用内置窗口批量添加或编辑当前分组的短语。
namespace BatchEdit {

bool isActive();
void start(MainWindow *mainWindow, int groupIndex, QWidget *owner = nullptr);
void startAdd(MainWindow *mainWindow, int groupIndex, QWidget *owner = nullptr);

} // namespace BatchEdit
