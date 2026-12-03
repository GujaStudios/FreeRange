#include "Transfers.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUuid>
#include <chrono>
#include <thread>

namespace {
void require(bool condition, const QString &message)
{
    if (!condition)
        throw fr::Error{message, "smoke"};
}

template<typename Operation>
void expect(const QString &code, Operation operation)
{
    try {
        operation();
    } catch (const fr::Error &error) {
        require(error.code == code, "Expected " + code + ", got " + error.code + ": " + error.message);
        return;
    }
    require(false, "Expected " + code + " failure.");
}

QByteArray hash(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot open " + path);
    QCryptographicHash sha(QCryptographicHash::Sha256);
    require(sha.addData(&file), "Cannot hash " + path);
    return sha.result();
}

void sample(const QString &path, char marker)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly), "Cannot create sample file.");
    const QByteArray data(fr::Chunk, marker);
    for (int i = 0; i < 17; ++i)
        require(file.write(data) == data.size(), "Cannot write sample file.");
    require(file.write("end", 3) == 3, "Cannot write sample marker.");
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    QTextStream out(stdout);
    if (args.size() != 3) {
        out << "Usage: freerange_smoke IPv4 port" << Qt::endl;
        return 2;
    }
    fr::Endpoint endpoint{args[1], static_cast<quint16>(args[2].toUShort()), {}, {}};
    try {
        expect("auth", [&] { fr::request(endpoint, "list", "/"); });
        fr::Connection wire(endpoint);
        endpoint.fingerprint = wire.peerFingerprint();
        wire.send({{"op", "connect"}});
        endpoint.token = wire.receive().value("token").toString();
        require(endpoint.token.size() == 64, "Connection did not return a session token.");
        auto wrong = endpoint;
        wrong.fingerprint.fill(0);
        expect("identity", [&] { fr::Connection mismatched(wrong); });
        expect("path", [&] { fr::request(endpoint, "stat", "/../"); });
        fr::list(endpoint, "/");
        out << "Direct connection, session validation, TLS continuity and path validation passed." << Qt::endl;

        QTemporaryDir local;
        require(local.isValid(), "Cannot make a test folder.");
        const auto name = "qa-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QDir root(local.filePath(name));
        const auto relative = QStringLiteral("Nested/Pear 東京.bin");
        require(root.mkpath("Nested/Empty"), "Cannot create fixture folders.");
        sample(root.filePath(relative), 'A');

        const auto report = [](const fr::Progress &) {};
        const auto control = std::make_shared<fr::Control>();
        fr::Transfer upload{fr::Transfer::Direction::Upload, endpoint, {root.absolutePath()}, "/", false};
        const auto remote = "/" + name;
        std::jthread resume;
        auto result = fr::runTransfer(upload, control, [&](const fr::Progress &event) {
            if (!resume.joinable() && event.status.startsWith("Uploading")) {
                control->paused = true;
                resume = std::jthread([control] {
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    control->paused = false;
                });
            }
        });
        require(result == "Completed", result);
        require(fr::list(endpoint, remote + "/Nested/Empty").isEmpty(), "Empty folder was not preserved.");
        out << "Recursive upload and pause heartbeat passed." << Qt::endl;

        for (const bool replace : {false, true}) {
            sample(root.filePath(relative), replace ? 'B' : 'C');
            upload.replace = replace;
            result = fr::runTransfer(upload, control, report);
            require(result == (replace ? "Completed" : "Completed · 1 skipped"), result);
            const auto destination = local.filePath(replace ? "overwrite" : "skip");
            require(QDir().mkpath(destination), "Cannot create download folder.");
            fr::Transfer download{fr::Transfer::Direction::Download, endpoint, {remote}, destination, false};
            result = fr::runTransfer(download, control, report);
            require(result == "Completed", result);
            const auto copy = QDir(destination).filePath(name + "/" + relative);
            if (!replace)
                sample(root.filePath(relative), 'A');
            require(hash(copy) == hash(root.filePath(relative)), "Downloaded bytes differ.");
            require(QFileInfo(QDir(destination).filePath(name + "/Nested/Empty")).isDir(),
                    "Local empty folder was not preserved.");
            require(fr::runTransfer(download, control, report) == "Completed · 1 skipped", "Download skip failed.");
            download.replace = true;
            sample(copy, 'Z');
            require(fr::runTransfer(download, control, report) == "Completed", "Download overwrite failed.");
            require(hash(copy) == hash(root.filePath(relative)), "Downloaded replacement bytes differ.");
        }
        out << "Recursive download, byte integrity, skip and overwrite passed." << Qt::endl;

        const auto cancelFile = local.filePath("cancel.bin");
        sample(cancelFile, 'D');
        fr::Transfer cancel{fr::Transfer::Direction::Upload, endpoint, {cancelFile}, remote, false};
        std::jthread abort;
        result = fr::runTransfer(cancel, control, [&](const fr::Progress &event) {
            if (!abort.joinable() && event.status.startsWith("Uploading")) {
                control->paused = true;
                abort = std::jthread([control] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(700));
                    control->cancelled = true;
                });
            }
        });
        require(result == "Cancelled", result);
        expect("missing", [&] { fr::request(endpoint, "stat", remote + "/cancel.bin"); });
        for (const auto &entry : fr::list(endpoint, remote))
            require(!entry.name.startsWith(".freerange-"), "Incomplete upload is visible.");
        out << "Cancellation passed. Android test folder created at " << remote << Qt::endl;
        return 0;
    } catch (const fr::Error &error) {
        out << error.code << " · " << error.message << Qt::endl;
        return 1;
    }
}
