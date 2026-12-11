#pragma once
#include <QByteArray>
#include <QString>
namespace Vault {
bool encrypt(const QByteArray &password, const QByteArray &plain, QByteArray &out);
bool decrypt(const QByteArray &password, const QByteArray &blob, QByteArray &out);
void wipe(QByteArray &bytes);
int selfTest();
}
