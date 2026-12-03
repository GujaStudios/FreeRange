#include "Connection.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QSet>
#include <QUdpSocket>
#include <QtEndian>

namespace fr {
namespace {
constexpr int FrameLimit = 8 * 1024 * 1024;
constexpr int Timeout = 20000;

void socketFailure(const QSslSocket &socket)
{
    throw Error{socket.errorString(), "network"};
}
}

Connection::Connection(const Endpoint &endpoint, Checkpoint callback) : check(std::move(callback))
{
    socket.setReadBufferSize(2 * Chunk);
    socket.setProtocol(QSsl::TlsV1_2OrLater);
    // Android presents a self-signed certificate. Reuse its identity for this desktop session.
    socket.setPeerVerifyMode(QSslSocket::VerifyNone);
    socket.connectToHostEncrypted(endpoint.host, endpoint.port);
    if (!socket.waitForEncrypted(7000))
        socketFailure(socket);
    const auto fingerprint = peerFingerprint();
    if (fingerprint.isEmpty() || (!endpoint.fingerprint.isEmpty() && fingerprint != endpoint.fingerprint))
        throw Error{"The phone identity changed. Reconnect from the desktop.", "identity"};
    if (check)
        check();
}

QByteArray Connection::peerFingerprint() const
{
    return socket.peerCertificate().digest(QCryptographicHash::Sha256);
}

void Connection::write(const QByteArray &data)
{
    if (socket.write(data) != data.size())
        socketFailure(socket);
    QElapsedTimer idle;
    idle.start();
    while (socket.bytesToWrite() || socket.encryptedBytesToWrite()) {
        if (check)
            check();
        if (socket.waitForBytesWritten(250)) {
            idle.restart();
        } else if (idle.elapsed() >= Timeout || socket.state() == QAbstractSocket::UnconnectedState) {
            socketFailure(socket);
        }
    }
}

QByteArray Connection::read(int size)
{
    QByteArray data;
    data.reserve(size);
    QElapsedTimer idle;
    idle.start();
    while (data.size() < size) {
        if (check)
            check();
        const auto part = socket.read(size - data.size());
        if (!part.isEmpty()) {
            data.append(part);
            idle.restart();
        } else if (!socket.waitForReadyRead(250) &&
                   (idle.elapsed() >= Timeout || socket.state() == QAbstractSocket::UnconnectedState)) {
            socketFailure(socket);
        }
    }
    return data;
}

void Connection::writeInt(qint32 number)
{
    char bytes[4];
    qToBigEndian(number, bytes);
    write(QByteArray(bytes, 4));
}

qint32 Connection::readInt()
{
    return qFromBigEndian<qint32>(read(4).constData());
}

void Connection::send(const QJsonObject &object)
{
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (data.size() > FrameLimit)
        throw Error{"Request is too large.", "protocol"};
    writeInt(static_cast<qint32>(data.size()));
    write(data);
}

QJsonObject Connection::receive()
{
    const auto length = readInt();
    if (length <= 0 || length > FrameLimit)
        throw Error{"Invalid response length.", "protocol"};
    const auto document = QJsonDocument::fromJson(read(length));
    if (!document.isObject())
        throw Error{"Invalid response from Android.", "protocol"};
    const auto object = document.object();
    if (!object.value("ok").toBool())
        throw Error{object.value("message").toString("Android rejected the request."),
                    object.value("code").toString("protocol")};
    return object;
}

QJsonObject request(const Endpoint &endpoint, const QString &operation, const QString &path, Checkpoint check)
{
    Connection connection(endpoint, std::move(check));
    connection.send({{"op", operation}, {"token", endpoint.token}, {"path", path}});
    return connection.receive();
}

QList<Entry> list(const Endpoint &endpoint, const QString &path, Checkpoint check)
{
    return parseList(request(endpoint, "list", path, std::move(check)));
}

QList<Entry> parseList(const QJsonObject &response)
{
    QList<Entry> entries;
    for (const auto &item : response.value("items").toArray()) {
        const auto value = item.toObject();
        const auto name = value.value("name").toString();
        if (!validName(name))
            continue;
        entries.append({name, value.value("type").toString() == "directory",
                        value.value("size").toString().toLongLong(), value.value("modified").toString().toLongLong()});
    }
    return entries;
}

QString childPath(const QString &parent, const QString &name)
{
    return parent == "/" ? parent + name : parent + "/" + name;
}

bool validName(const QString &name)
{
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') && !name.contains(QChar::Null);
}

QList<Endpoint> discover()
{
    QUdpSocket socket;
    if (!socket.bind(QHostAddress::AnyIPv4, 0))
        throw Error{socket.errorString(), "network"};
    const QByteArray probe("FREERANGE_DISCOVER_V1");
    socket.writeDatagram(probe, QHostAddress::Broadcast, DiscoveryPort);
    for (const auto &interface : QNetworkInterface::allInterfaces()) {
        if (!interface.flags().testFlag(QNetworkInterface::IsUp))
            continue;
        for (const auto &address : interface.addressEntries()) {
            if (address.broadcast().protocol() == QAbstractSocket::IPv4Protocol)
                socket.writeDatagram(probe, address.broadcast(), DiscoveryPort);
        }
    }
    QElapsedTimer timer;
    timer.start();
    QList<Endpoint> endpoints;
    QSet<QString> seen;
    while (timer.elapsed() < 1300 && (socket.hasPendingDatagrams() ||
           socket.waitForReadyRead(static_cast<int>(1300 - timer.elapsed())))) {
        QByteArray response(512, Qt::Uninitialized);
        QHostAddress sender;
        const auto size = socket.readDatagram(response.data(), response.size(), &sender);
        if (size < 0)
            continue;
        response.resize(size);
        const auto object = QJsonDocument::fromJson(response).object();
        const int port = object.value("port").toInt();
        const QHostAddress advertised(object.value("host").toString());
        const auto host = advertised.protocol() == QAbstractSocket::IPv4Protocol ? advertised.toString() : sender.toString();
        const auto key = host + ":" + QString::number(port);
        if (object.value("service").toString() == "FreeRange/1" && port > 0 && port <= 65535 && !seen.contains(key)) {
            seen.insert(key);
            endpoints.append({host, static_cast<quint16>(port), {}, {}});
        }
    }
    return endpoints;
}
}
