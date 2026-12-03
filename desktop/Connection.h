#pragma once

#include <QJsonObject>
#include <QSslSocket>
#include <functional>

namespace fr {
constexpr int Chunk = 128 * 1024;
constexpr int DiscoveryPort = 45843;
using Checkpoint = std::function<void()>;

struct Endpoint {
    QString host;
    quint16 port = 45842;
    QByteArray fingerprint;
    QString token;
};

struct Entry {
    QString name;
    bool directory = false;
    qint64 size = -1;
    qint64 modified = 0;
};

struct Error {
    QString message;
    QString code;
};

class Connection {
public:
    explicit Connection(const Endpoint &endpoint, Checkpoint check = {});
    QByteArray peerFingerprint() const;
    void send(const QJsonObject &object);
    QJsonObject receive();
    void write(const QByteArray &data);
    QByteArray read(int size);
    void writeInt(qint32 number);
    qint32 readInt();
private:
    QSslSocket socket;
    Checkpoint check;
};

QJsonObject request(const Endpoint &endpoint, const QString &operation, const QString &path,
                    Checkpoint check = {});
QList<Entry> parseList(const QJsonObject &response);
QList<Entry> list(const Endpoint &endpoint, const QString &path, Checkpoint check = {});
QString childPath(const QString &parent, const QString &name);
bool validName(const QString &name);
QList<Endpoint> discover();
}
