#pragma once
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
namespace StartupTiming {
inline QElapsedTimer timer;
inline QJsonObject phases;
inline QString path;
inline void begin(){path=qEnvironmentVariable("LEXKEY_STARTUP_TIMING");if(!path.isEmpty())timer.start();}
inline void mark(const char *phase){if(timer.isValid())phases.insert(QString::fromLatin1(phase),double(timer.nsecsElapsed())/1000000.0);}
inline void finish(){if(!timer.isValid())return;mark("ready");QFile f(path);if(f.open(QIODevice::WriteOnly|QIODevice::Truncate))f.write(QJsonDocument(phases).toJson());timer.invalidate();}
}
