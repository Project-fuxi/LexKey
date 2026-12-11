#pragma once
#include <QtGlobal>
#include <functional>
#include <array>
class QWidget;
namespace VaultDialog {
QWidget *open(QWidget *parent, quintptr target, std::function<void()> onClosed);
void lock();
void dismiss(bool closingWindow = false);
// Order: lock on page switch, lock on window close, idle lock, automatic unlock.
struct SecuritySettings {
    std::array<bool,4> options{};
    bool hasRememberedLogin=false;
};
SecuritySettings securitySettings();
bool saveSecuritySettings(const SecuritySettings &baseline,const SecuritySettings &requested,bool forgetLogin);
bool active();
int fixtureTest();
}
