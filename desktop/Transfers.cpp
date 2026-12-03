#include "Transfers.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QThread>
#include <limits>

namespace fr {
namespace {
struct Task {
    QString from;
    QString to;
    bool directory;
    qint64 size;
};

void fileError(const QString &action, const QFileDevice &file)
{
    throw Error{action + ": " + file.errorString(), "local"};
}

void transferError(const QString &message)
{
    throw Error{message, "transfer"};
}

// Treat symlinks and junctions as leaves with no transfer semantics.
bool link(const QFileInfo &info)
{
    return info.isSymLink() || info.isJunction();
}

void verifyDestination(const QString &path)
{
    auto info = QFileInfo(path);
    while (true) {
        if (link(info))
            transferError("Destination contains a symbolic link or junction: " + info.filePath());
        const auto parent = info.absolutePath();
        if (parent == info.absoluteFilePath())
            break;
        info.setFile(parent);
    }
}
}

bool validLocalName(const QString &name)
{
    if (!validName(name))
        return false;
#ifdef Q_OS_WIN
    static const QRegularExpression forbidden(R"([<>:"/\\|?*\x00-\x1f]|[. ]$)");
    static const QRegularExpression reserved(
        R"(^(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))",
        QRegularExpression::CaseInsensitiveOption);
    return !name.contains(forbidden) && !name.contains(reserved);
#else
    return true;
#endif
}

Download::Download(const Endpoint &endpoint, const QString &path, Checkpoint check)
    : wire(endpoint, std::move(check))
{
    wire.send({{"op", "download"}, {"token", endpoint.token}, {"path", path}});
    expected = wire.receive().value("size").toString("-1").toLongLong();
}

QByteArray Download::next(int maximum)
{
    wire.writeInt(maximum);
    const int size = wire.readInt();
    if (size == -1) {
        wire.receive();
        if (expected >= 0 && expected != received)
            transferError("Source size changed during download.");
        return {};
    }
    if (size == -2)
        wire.receive();
    if (size <= 0 || size > maximum)
        transferError("Invalid download chunk.");
    received += size;
    return wire.read(size);
}

void Download::heartbeat()
{
    wire.writeInt(0);
    const int reply = wire.readInt();
    if (reply == -2)
        wire.receive();
    if (reply != 0)
        transferError("Invalid transfer heartbeat.");
}

QString runTransfer(const Transfer &job, const std::shared_ptr<Control> &control, const Reporter &report)
{
    const bool upload = job.direction == Transfer::Direction::Upload;
    QList<Task> tasks;
    int skipped = 0;
    qint64 total = 0;
    qint64 done = 0;
    qint64 transferred = 0;
    bool knownTotal = true;
    QElapsedTimer clock;
    QElapsedTimer refresh;
    qint64 pausedMs = 0;

    const auto cancelled = [&] {
        if (control->cancelled.load())
            throw Error{"Cancelled", "cancelled"};
    };
    const auto pause = [&](const std::function<void()> &heartbeat) {
        cancelled();
        if (!control->paused.load())
            return;
        report({"Paused", transferred, done, knownTotal ? total : -1});
        QElapsedTimer pauseClock;
        pauseClock.start();
        qint64 lastHeartbeat = 0;
        while (control->paused.load()) {
            cancelled();
            QThread::msleep(75);
            if (heartbeat && pauseClock.elapsed() - lastHeartbeat >= 4000) {
                heartbeat();
                lastHeartbeat = pauseClock.elapsed();
            }
        }
        pausedMs += pauseClock.elapsed();
        cancelled();
    };
    const auto progress = [&](const QString &name, bool force = false) {
        if (!force && refresh.elapsed() < 200)
            return;
        refresh.restart();
        const qint64 elapsed = qMax<qint64>(1, clock.elapsed() - pausedMs);
        const auto speed = static_cast<qint64>(transferred * 1000.0 / elapsed);
        report({name, transferred, done, knownTotal ? total : -1, speed,
                knownTotal && speed ? qMax<qint64>(0, total - done) / speed : -1});
    };
    const auto append = [&](const Task &task) {
        if (tasks.size() == 200000)
            transferError("This selection exceeds 200,000 entries. Split it into smaller transfers.");
        tasks.append(task);
        if (!task.directory) {
            if (task.size < 0 || task.size > std::numeric_limits<qint64>::max() - total)
                knownTotal = false;
            else
                total += task.size;
        }
    };
    const std::function<void(const QString &, const QString &, int)> scanLocal =
        [&](const QString &from, const QString &to, int depth) {
            pause({});
            if (depth > 256)
                transferError("Folder depth exceeds 256 levels.");
            const QFileInfo info(from);
            if (link(info)) {
                ++skipped;
                return;
            }
            if ((!info.isDir() && !info.isFile()) || !info.isReadable())
                transferError("Cannot read " + from);
            append({from, to, info.isDir(), info.size()});
            if (info.isDir()) {
                const auto children = QDir(from).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                                               QDir::Hidden | QDir::System);
                for (const auto &child : children) {
                    if (!validName(child.fileName()))
                        transferError("Unsupported Android filename: " + child.fileName());
                    scanLocal(child.absoluteFilePath(), childPath(to, child.fileName()), depth + 1);
                }
            }
        };
    const std::function<void(const QString &, const QString &, bool, qint64, int)> scanRemote =
        [&](const QString &from, const QString &to, bool directory, qint64 size, int depth) {
            pause({});
            if (depth > 256)
                transferError("Folder depth exceeds 256 levels.");
            append({from, to, directory, size});
            if (directory) {
                for (const auto &entry : list(job.endpoint, from, cancelled)) {
                    if (!validLocalName(entry.name))
                        transferError("Unsupported destination filename: " + entry.name);
                    scanRemote(childPath(from, entry.name), QDir(to).filePath(entry.name),
                               entry.directory, entry.size, depth + 1);
                }
            }
        };

    try {
        report({"Scanning"});
        for (const auto &source : job.sources) {
            pause({});
            if (upload) {
                const auto name = QFileInfo(source).fileName();
                if (!validName(name))
                    transferError("Select a named file or folder to upload.");
                scanLocal(source, childPath(job.destination, name), 0);
            } else {
                const auto name = source.section('/', -1);
                if (!validLocalName(name))
                    transferError("Unsupported destination filename: " + name);
                const auto entry = request(job.endpoint, "stat", source, cancelled).value("item").toObject();
                scanRemote(source, QDir(job.destination).filePath(name),
                           entry.value("type").toString() == "directory",
                           entry.value("size").toString().toLongLong(), 0);
            }
        }
        pausedMs = 0;
        clock.start();
        refresh.start();
        if (!upload)
            verifyDestination(job.destination);
        for (const auto &task : tasks) {
            pause({});
            const auto label = (upload ? "Uploading " : "Downloading ") + task.from;
            if (!upload)
                verifyDestination(task.to);
            if (task.directory) {
                if (upload)
                    request(job.endpoint, "mkdir", task.to, cancelled);
                else if (!QDir().mkpath(task.to))
                    transferError("Cannot create " + task.to);
                continue;
            }
            if (!upload && QFileInfo::exists(task.to)) {
                if (!QFileInfo(task.to).isFile())
                    transferError("A folder occupies " + task.to);
                if (!job.replace) {
                    ++skipped;
                    done += qMax<qint64>(0, task.size);
                    continue;
                }
            }
            progress(label, true);
            try {
                qint64 bytes = 0;
                if (upload) {
                    Connection wire(job.endpoint, cancelled);
                    wire.send({{"op", "upload"}, {"token", job.endpoint.token}, {"path", task.to},
                               {"replace", job.replace}, {"size", QString::number(task.size)}});
                    wire.receive();
                    const auto heartbeat = [&] {
                        wire.writeInt(0);
                        const auto reply = wire.readInt();
                        if (reply == -2)
                            wire.receive();
                        if (reply != 0)
                            transferError("Invalid transfer heartbeat.");
                    };
                    QFile file(task.from);
                    if (link(QFileInfo(task.from)) || !file.open(QIODevice::ReadOnly))
                        fileError("Cannot open " + task.from, file);
                    while (true) {
                        pause(heartbeat);
                        const auto data = file.read(Chunk);
                        if (data.isEmpty()) {
                            if (file.error() != QFileDevice::NoError)
                                fileError("Cannot read " + task.from, file);
                            break;
                        }
                        wire.writeInt(static_cast<qint32>(data.size()));
                        wire.write(data);
                        const auto acknowledged = wire.readInt();
                        if (acknowledged == -2)
                            wire.receive();
                        if (acknowledged != data.size())
                            transferError("Android could not write " + task.to);
                        bytes += data.size();
                        transferred += data.size();
                        done += data.size();
                        progress(label);
                    }
                    if (bytes != task.size)
                        transferError("Source size changed during upload: " + task.from);
                    cancelled();
                    wire.writeInt(-1);
                    wire.receive();
                } else {
                    QSaveFile replaceFile(task.to);
                    QTemporaryFile newFile(QDir(QFileInfo(task.to).absolutePath()).filePath(".freerange-XXXXXX"));
                    QFileDevice &file = job.replace ? static_cast<QFileDevice &>(replaceFile) :
                                                     static_cast<QFileDevice &>(newFile);
                    if (!file.open(QIODevice::WriteOnly))
                        fileError("Cannot open destination " + task.to, file);
                    Download download(job.endpoint, task.from, cancelled);
                    while (true) {
                        pause([&] { download.heartbeat(); });
                        const auto data = download.next();
                        if (data.isEmpty())
                            break;
                        if (file.write(data) != data.size())
                            fileError("Cannot write " + task.to, file);
                        bytes += data.size();
                        transferred += data.size();
                        done += data.size();
                        progress(label);
                    }
                    cancelled();
                    verifyDestination(task.to);
                    if (job.replace) {
                        if (!replaceFile.commit())
                            fileError("Cannot commit " + task.to, file);
                    } else {
                        if (!newFile.flush())
                            fileError("Cannot flush " + task.to, file);
                        newFile.close();
                        if (!newFile.rename(task.to)) {
                            if (QFileInfo(task.to).isFile() && !link(QFileInfo(task.to)))
                                ++skipped;
                            else
                                fileError("Cannot create " + task.to, file);
                        } else {
                            newFile.setAutoRemove(false);
                        }
                    }
                    if (task.size >= 0 && task.size != bytes)
                        knownTotal = false;
                }
            } catch (const Error &error) {
                if (error.code != "exists" || !upload || job.replace)
                    throw;
                ++skipped;
                done += task.size;
            }
        }
        const QString result = skipped ? QString("Completed · %1 skipped").arg(skipped) : "Completed";
        report({result, transferred, done, done});
        return result;
    } catch (const Error &error) {
        return error.code == "cancelled" ? error.message : "Failed · " + error.message;
    }
}
}
