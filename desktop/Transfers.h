#pragma once

#include "Connection.h"
#include <atomic>
#include <memory>

namespace fr {
bool validLocalName(const QString &name);

class Download {
public:
    Download(const Endpoint &endpoint, const QString &path, Checkpoint check = {});
    qint64 size() const { return expected; }
    QByteArray next(int maximum = Chunk);
    void heartbeat();
private:
    Connection wire;
    qint64 expected = -1;
    qint64 received = 0;
};

struct Transfer {
    enum class Direction { Download, Upload };
    Direction direction;
    Endpoint endpoint;
    QStringList sources;
    QString destination;
    bool replace = false;
};

struct Control {
    std::atomic<bool> paused{false};
    std::atomic<bool> cancelled{false};
};

struct Progress {
    QString status;
    qint64 transferred = 0;
    qint64 processed = 0;
    qint64 total = -1;
    qint64 bytesPerSecond = 0;
    qint64 eta = -1;
};

using Reporter = std::function<void(const Progress &)>;
QString runTransfer(const Transfer &job, const std::shared_ptr<Control> &control, const Reporter &report);
}
