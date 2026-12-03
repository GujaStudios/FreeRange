#pragma once

#include "Connection.h"
#include <QHash>

class QMimeData;

namespace ui {
void registerWindowsFileDrag();
QMimeData *windowsFileDrag(const fr::Endpoint &endpoint, const QHash<QString, fr::Entry> &entries,
                           std::function<void(QString)> reportError);
}
