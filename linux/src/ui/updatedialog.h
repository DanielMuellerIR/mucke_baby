#pragma once
#include <QtGlobal>
#ifdef Q_OS_WIN
#include <QString>
#include <functional>
#endif
class QWidget;
namespace Mucke {
#ifdef Q_OS_WIN
// Eine leere Rückgabe bestätigt den eingeleiteten Neustart.
void checkForUpdates(QWidget *parent, bool quiet = false, std::function<QString()> restart = {});
#else
void checkForUpdates(QWidget *parent, bool quiet = false);
#endif
}
