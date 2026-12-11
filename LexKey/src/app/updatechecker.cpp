#include "app/updatechecker.h"

#include <QMessageBox>

namespace UpdateChecker {

void check(bool manual) {
    if (!manual) return;
    QMessageBox::information(
        nullptr,
        QStringLiteral("语钥 LexKey"),
        QStringLiteral("语钥目前采用独立维护的发布流程，自动更新暂未开放。"));
}

} // namespace UpdateChecker
