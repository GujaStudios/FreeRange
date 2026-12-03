#include "ExplorerPane.h"
#include "Transfers.h"
#ifdef Q_OS_WIN
#include "WindowsFileDrag.h"
#endif

#include <QApplication>
#include <QBuffer>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHostAddress>
#include <QImageReader>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPointer>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QtConcurrentRun>
#include <algorithm>

namespace {
using ui::button;
using ui::bytes;

constexpr qint64 ThumbnailByteLimit = 24 * 1024 * 1024;

QImage loadThumbnail(const fr::Endpoint &endpoint, const QString &path, const fr::Checkpoint &check)
{
    fr::Download download(endpoint, path, check);
    if (download.size() > ThumbnailByteLimit)
        return {};
    QByteArray data;
    while (true) {
        auto chunk = download.next(static_cast<int>(qMin<qint64>(fr::Chunk, ThumbnailByteLimit + 1 - data.size())));
        if (chunk.isEmpty())
            break;
        data.append(chunk);
        if (data.size() > ThumbnailByteLimit)
            return {};
    }
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto size = reader.size();
    if (!size.isValid() || qint64(size.width()) * size.height() > 80'000'000)
        return {};
    reader.setAutoTransform(true);
    reader.setScaledSize(size.scaled(QSize(176, 148), Qt::KeepAspectRatio));
    return reader.read();
}

template<typename Value>
struct Result {
    Value value;
    fr::Error error;
};

template<typename Work, typename Done>
void background(QObject *context, Work work, Done done)
{
    using Value = std::invoke_result_t<Work>;
    auto *watcher = new QFutureWatcher<Result<Value>>(context);
    QObject::connect(watcher, &QFutureWatcher<Result<Value>>::finished, context, [watcher, done] {
        const auto result = watcher->result();
        watcher->deleteLater();
        done(result);
    });
    watcher->setFuture(QtConcurrent::run([work]() mutable -> Result<Value> {
        try {
            return {work(), {}};
        } catch (const fr::Error &error) {
            return {{}, error};
        }
    }));
}

class Explorer : public QMainWindow {
public:
    Explorer();
    ~Explorer() override;
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    struct Job {
        fr::Transfer transfer;
        QString title;
        bool forDrag;
    };
    enum { Queued = 1, Active, Finished };
    void actions();
    void logMessage(const QString &message);
    void openLocal(const QString &path, int visited);
    void openPhone(const QString &path, int visited);
    void loadVisibleThumbnail();
    void stopThumbnails();
    void connectPhone();
    void disconnectPhone();
    void enqueue(bool upload, const QStringList &sources, QString destination, bool drag = false);
    void startNext();
    void progress(const fr::Progress &value);
    void cancelSelected();
    void finishTransfer();

    ui::Pane *local;
    ui::Pane *phone;
    QLabel *state;
    QLabel *detail;
    QPushButton *connectButton;
    QPushButton *disconnectButton;
    QPushButton *uploadButton;
    QPushButton *downloadButton;
#ifndef Q_OS_WIN
    QPushButton *prepareButton;
#endif
    QPushButton *transfersButton;
    QWidget *transferPanel;
    QPushButton *pauseButton;
    QPushButton *cancelButton;
    QPlainTextEdit *activityLog;
    QListWidget *queue;
    QProgressBar *meter;
    QHash<QListWidgetItem *, Job> jobs;
    QListWidgetItem *active = nullptr;
    QFutureWatcher<QString> running;
    std::shared_ptr<fr::Control> control;
    fr::Endpoint endpoint;
    QString lastHost;
    int lastPort = 45842;
    int navigation = 0;
    QTimer thumbnailTimer;
    std::shared_ptr<std::atomic_bool> thumbnailCancel;
    bool thumbnailBusy = false;
#ifndef Q_OS_WIN
    QStringList stagedPaths;
    QList<QUrl> stagedUrls;
#endif
};

Explorer::Explorer()
{
    setWindowTitle("FreeRange Explorer · Perl Studio");
    resize(1040, 710);
    setMinimumSize(740, 480);
    auto *container = new QWidget;
    auto *outer = new QVBoxLayout(container);
    outer->setContentsMargins(18, 14, 18, 10);

    auto *masthead = new QHBoxLayout;
    auto *mark = new QLabel;
    mark->setPixmap(windowIcon().pixmap(34, 34));
    masthead->addWidget(mark);
    auto *wordmark = new QLabel("FreeRange Explorer");
    wordmark->setObjectName("wordmark");
    masthead->addWidget(wordmark);
    masthead->addStretch();
    state = new QLabel("Disconnected");
    state->setObjectName("connectionState");
    masthead->addWidget(state);
    connectButton = button("Connect…", masthead, [this] { connectPhone(); });
    connectButton->setObjectName("primary");
    disconnectButton = button("Disconnect", masthead, [this] { disconnectPhone(); });
    disconnectButton->hide();
    outer->addLayout(masthead);

    auto *body = new QSplitter(Qt::Vertical);
    auto *panes = new QSplitter(Qt::Horizontal);
    local = new ui::Pane("Local computer", false);
    phone = new ui::Pane("Android device", true);
    panes->addWidget(local);
    panes->addWidget(phone);
    panes->setChildrenCollapsible(false);
    panes->setStretchFactor(0, 0);
    panes->setStretchFactor(1, 1);
    local->hide();
    auto *localToggle = new QPushButton("Local computer");
    localToggle->setCheckable(true);
    masthead->addWidget(localToggle);
    connect(localToggle, &QPushButton::toggled, this, [this, panes](bool visible) {
        local->setVisible(visible);
        if (visible)
            panes->setSizes({330, qMax(1, panes->width() - 330)});
    });
    transfersButton = button("Transfers", masthead, [this] {
        transferPanel->setVisible(transfersButton->isChecked());
    });
    transfersButton->setCheckable(true);
    body->addWidget(panes);

    button("Open in file manager", local->actions,
           [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(local->path())); });
    local->actions->addStretch();
    uploadButton = button("Upload →", local->actions, [this] {
        enqueue(true, local->files->selectedPaths(), phone->path());
    });
    downloadButton = button("Download to…", phone->actions, [this] {
        const auto paths = phone->files->selectedPaths();
        const auto folder = QFileDialog::getExistingDirectory(this, "Download to folder", local->path());
        if (!folder.isEmpty())
            enqueue(false, paths, folder);
    });
#ifndef Q_OS_WIN
    prepareButton = button("Prepare desktop drag…", phone->actions, [this] {
        enqueue(false, phone->files->selectedPaths(), {}, true);
    });
    prepareButton->setToolTip("Download the selection to a cache folder for drag and drop into your file manager.");
#else
    downloadButton->setToolTip("Choose a destination or drag the selection to the desktop or a folder.");
#endif
    phone->actions->addStretch();

    auto *activity = transferPanel = new QWidget;
    auto *activityLayout = new QVBoxLayout(activity);
    auto *tools = new QHBoxLayout;
    auto *title = new QLabel("Transfers");
    title->setObjectName("paneTitle");
    tools->addWidget(title);
    tools->addStretch();
    pauseButton = button("Pause", tools, [this] {
        if (!control)
            return;
        const bool pause = !control->paused.load();
        control->paused.store(pause);
        pauseButton->setText(pause ? "Resume" : "Pause");
        if (!pause)
            detail->setText("Resuming…");
    });
    cancelButton = button("Cancel", tools, [this] { cancelSelected(); });
    activityLayout->addLayout(tools);
    auto *lists = new QSplitter(Qt::Horizontal);
    queue = new QListWidget;
    queue->setAccessibleName("Transfer queue");
    lists->addWidget(queue);
    activityLog = new QPlainTextEdit;
    activityLog->setPlaceholderText("Connection and transfer activity");
    activityLog->setAccessibleName("Activity log");
    activityLog->setReadOnly(true);
    activityLog->setMaximumBlockCount(250);
    lists->addWidget(activityLog);
    lists->setSizes({1, 1});
    activityLayout->addWidget(lists, 1);
    auto *status = new QHBoxLayout;
    detail = new QLabel("No transfers");
    status->addWidget(detail, 1);
    meter = new QProgressBar;
    meter->setRange(0, 1000);
    meter->setTextVisible(false);
    meter->setFixedWidth(180);
    status->addWidget(meter);
    activityLayout->addLayout(status);
    body->addWidget(activity);
    body->setChildrenCollapsible(false);
    body->setStretchFactor(0, 1);
    body->setStretchFactor(1, 0);
    transferPanel->setMaximumHeight(180);
    transferPanel->hide();
    outer->addWidget(body, 1);
    setCentralWidget(container);

    local->open = [this](const QString &path, int visited) { openLocal(path, visited); };
    phone->open = [this](const QString &path, int visited) { openPhone(path, visited); };
    local->files->dropped = [this](QStringList files, QString destination) {
        enqueue(false, files, destination.isEmpty() ? local->path() : destination);
    };
    phone->files->dropped = [this](QStringList files, QString destination) {
        enqueue(true, files, destination.isEmpty() ? phone->path() : destination);
    };
    phone->files->remoteDrag = [this](const QStringList &paths) -> QMimeData * {
#ifdef Q_OS_WIN
        Q_UNUSED(paths);
        return ui::windowsFileDrag(endpoint, phone->files->selectedEntries(),
                                   [window = QPointer<Explorer>(this)](const QString &message) {
            if (window)
                QMetaObject::invokeMethod(window.data(), [window, message] {
                    if (!window)
                        return;
                    window->logMessage("Windows copy failed · " + message);
                    window->statusBar()->showMessage(message, 10000);
                }, Qt::QueuedConnection);
        });
#else
        auto *data = new QMimeData;
        if (paths == stagedPaths)
            data->setUrls(stagedUrls);
        return data;
#endif
    };
    connect(local->files->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, [this] { actions(); });
    connect(phone->files->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, [this] { actions(); });
    thumbnailTimer.setSingleShot(true);
    thumbnailTimer.setInterval(80);
    connect(&thumbnailTimer, &QTimer::timeout, this, [this] { loadVisibleThumbnail(); });
    phone->files->viewportChanged = [this] { thumbnailTimer.start(); };
    connect(queue, &QListWidget::currentRowChanged, this, [this] { actions(); });
    connect(&running, &QFutureWatcher<QString>::finished, this, [this] { finishTransfer(); });
    openLocal(QDir::homePath(), -1);
    actions();
    statusBar()->showMessage("FreeRange Explorer " FREERANGE_VERSION);
}

Explorer::~Explorer()
{
    stopThumbnails();
    if (control) {
        control->cancelled.store(true);
        running.waitForFinished();
    }
}

void Explorer::closeEvent(QCloseEvent *event)
{
    if (control && QMessageBox::question(this, "Quit FreeRange Explorer",
            "Cancel active and queued transfers and quit?") != QMessageBox::Yes) {
        event->ignore();
        return;
    }
    if (control)
        control->cancelled.store(true);
    event->accept();
}

void Explorer::logMessage(const QString &message)
{
    activityLog->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "  " + message);
}

void Explorer::actions()
{
    const bool ready = !endpoint.token.isEmpty() && !phone->path().isEmpty();
    local->files->dropAvailable = phone->files->dropAvailable = ready;
    uploadButton->setEnabled(ready && !local->files->selectedPaths().isEmpty());
    downloadButton->setEnabled(ready && !phone->files->selectedPaths().isEmpty());
#ifndef Q_OS_WIN
    prepareButton->setEnabled(downloadButton->isEnabled());
#endif
    pauseButton->setEnabled(bool(control));
    const auto *item = queue->currentItem();
    cancelButton->setEnabled(item ? item->data(Qt::UserRole).toInt() != Finished : bool(control));
    disconnectButton->setEnabled(!control);
}

void Explorer::openLocal(const QString &path, int visited)
{
    const QDir folder(path);
    if (!folder.exists() || !folder.isReadable()) {
        logMessage("Cannot open PC folder " + path);
        return;
    }
    local->files->clear();
    const auto entries = folder.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                                              QDir::System, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    for (const auto &entry : entries)
        local->files->add(entry.absoluteFilePath(),
                          {entry.fileName(), entry.isDir(), entry.size(), entry.lastModified().toMSecsSinceEpoch()});
    local->showDirectory(folder.absolutePath(), visited);
}

void Explorer::openPhone(const QString &path, int visited)
{
    if (endpoint.token.isEmpty())
        return;
    const int serial = ++navigation;
    background(this, [target = endpoint, path] {
        return fr::request(target, "list", path);
    }, [this, path, visited, serial](const Result<QJsonObject> &result) {
        if (serial != navigation)
            return;
        if (!result.error.code.isEmpty()) {
            logMessage("Cannot open Android " + path + " · " + result.error.message);
            statusBar()->showMessage(result.error.message, 8000);
            if (result.error.code == "auth" && !control)
                disconnectPhone();
            return;
        }
        auto entries = fr::parseList(result.value);
        std::sort(entries.begin(), entries.end(), [](const fr::Entry &a, const fr::Entry &b) {
            return a.directory != b.directory ? a.directory : QString::localeAwareCompare(a.name, b.name) < 0;
        });
        stopThumbnails();
        phone->files->clear();
        for (const auto &entry : entries)
            phone->files->add(fr::childPath(path, entry.name), entry);
        if (path == "/")
            phone->remoteRoot = result.value.value("root").toString("Shared folder");
        phone->showDirectory(path, visited);
        thumbnailTimer.start();
        actions();
    });
}

void Explorer::stopThumbnails()
{
    thumbnailTimer.stop();
    if (thumbnailCancel)
        thumbnailCancel->store(true);
}

void Explorer::loadVisibleThumbnail()
{
    if (thumbnailBusy || endpoint.token.isEmpty())
        return;
    static const auto suffixes = QImageReader::supportedImageFormats();
    const auto index = phone->files->visibleThumbnail([](const QModelIndex &candidate) {
        const auto size = candidate.data(ui::SizeRole).toLongLong();
        const auto name = candidate.data().toString();
        return !candidate.data(ui::DirectoryRole).toBool() && size != 0 && size <= ThumbnailByteLimit &&
            suffixes.contains(QFileInfo(name).suffix().toLower().toLatin1());
    });
    if (!index.isValid())
        return;
    phone->files->markThumbnailRequested(index);
    thumbnailBusy = true;
    thumbnailCancel = std::make_shared<std::atomic_bool>(false);
    background(this, [target = endpoint, path = index.data(ui::PathRole).toString(), cancel = thumbnailCancel] {
        return loadThumbnail(target, path, [cancel] {
            if (cancel->load())
                throw fr::Error{"Cancelled", "cancelled"};
        });
    }, [this, item = QPersistentModelIndex(index)](const Result<QImage> &result) {
        thumbnailBusy = false;
        thumbnailCancel.reset();
        if (item.isValid() && !result.value.isNull())
            phone->files->setThumbnail(item, QIcon(QPixmap::fromImage(result.value)));
        thumbnailTimer.start();
    });
}

void Explorer::connectPhone()
{
    QDialog dialog(this);
    dialog.setWindowTitle("Connect to Android");
    dialog.setMinimumWidth(520);
    auto *form = new QFormLayout(&dialog);
    auto *address = new QLineEdit(lastHost);
    address->setPlaceholderText("192.168.1.20");
    auto *port = new QSpinBox;
    port->setRange(1, 65535);
    port->setValue(lastPort);
    auto *discovered = new QListWidget;
    discovered->setMaximumHeight(90);
    discovered->hide();
    auto *note = new QLabel("Start sharing on Android, then select the phone or enter its address.");
    note->setWordWrap(true);
    auto *buttons = new QHBoxLayout;
    form->addRow(note);
    form->addRow("Android IPv4", address);
    form->addRow("TCP port", port);
    form->addRow(discovered);
    form->addRow(buttons);
    auto *search = new QPushButton("Find on LAN");
    search->setAutoDefault(false);
    buttons->addWidget(search);
    connect(search, &QPushButton::clicked, &dialog, [&] {
        search->setEnabled(false);
        note->setText("Looking for Android devices on your network…");
        background(&dialog, fr::discover, [=](const Result<QList<fr::Endpoint>> &result) {
            search->setEnabled(true);
            discovered->clear();
            for (const auto &target : result.value) {
                auto *item = new QListWidgetItem(target.host + ":" + QString::number(target.port), discovered);
                item->setData(Qt::UserRole, target.host);
                item->setData(Qt::UserRole + 1, target.port);
            }
            discovered->setVisible(!result.value.isEmpty());
            note->setText(result.value.isEmpty() ? "No devices found. Enter the address shown on the phone."
                                                 : "Select your phone and click Connect, or double-click its address.");
            if (!result.value.isEmpty())
                discovered->setCurrentRow(0);
        });
    });
    connect(discovered, &QListWidget::currentItemChanged, &dialog, [=](QListWidgetItem *item) {
        if (item) {
            address->setText(item->data(Qt::UserRole).toString());
            port->setValue(item->data(Qt::UserRole + 1).toInt());
        }
    });
    buttons->addStretch();
    auto *connectAction = button("Connect", buttons, [&] {
        QHostAddress parsed;
        const auto host = address->text().trimmed();
        if (!parsed.setAddress(host) || parsed.protocol() != QAbstractSocket::IPv4Protocol) {
            note->setText("Enter the IPv4 address shown on Android.");
            return;
        }
        lastHost = host;
        lastPort = port->value();
        fr::Endpoint target{host, static_cast<quint16>(lastPort), {}, {}};
        dialog.accept();
        connectButton->setEnabled(false);
        state->setText("Connecting…");
        background(this, [target]() mutable {
            fr::Connection wire(target);
            target.fingerprint = wire.peerFingerprint();
            wire.send({{"op", "connect"}});
            target.token = wire.receive().value("token").toString();
            if (target.token.isEmpty())
                throw fr::Error{"Android returned an empty session token.", "protocol"};
            return target;
        }, [this](const Result<fr::Endpoint> &result) {
            connectButton->setEnabled(true);
            if (!result.error.code.isEmpty()) {
                state->setText("Disconnected");
                logMessage("Connection failed · " + result.error.message);
                QMessageBox::warning(this, "Could not connect", result.error.message);
                return;
            }
            endpoint = result.value;
            state->setText("Connected · " + endpoint.host);
            connectButton->hide();
            disconnectButton->show();
            logMessage("Connected to " + endpoint.host + ":" + QString::number(endpoint.port));
            openPhone("/", -1);
        });
    });
    connectAction->setDefault(true);
    connect(discovered, &QListWidget::itemDoubleClicked, &dialog, [connectAction] { connectAction->click(); });
    QTimer::singleShot(0, &dialog, [search] { search->click(); });
    dialog.exec();
}

void Explorer::disconnectPhone()
{
    ++navigation;
    endpoint = {};
    stopThumbnails();
#ifndef Q_OS_WIN
    stagedPaths.clear();
    stagedUrls.clear();
#endif
    phone->clearDirectory();
    state->setText("Disconnected");
    connectButton->show();
    disconnectButton->hide();
    logMessage("Disconnected from Android");
    actions();
}

void Explorer::enqueue(bool upload, const QStringList &sources, QString destination, bool drag)
{
    if (endpoint.token.isEmpty() || sources.isEmpty() || (!drag && destination.isEmpty()))
        return;
    bool replace = false;
    if (!drag) {
        QMessageBox prompt(this);
        prompt.setWindowTitle(upload ? "Upload to Android" : "Download to PC");
        prompt.setTextFormat(Qt::PlainText);
        prompt.setText(QString("Copy %1 selected item(s) to %2?").arg(sources.size()).arg(destination));
        prompt.setInformativeText("Choose how to handle files that already exist.");
        auto *skip = prompt.addButton("Skip existing", QMessageBox::AcceptRole);
        auto *overwrite = prompt.addButton("Overwrite files", QMessageBox::DestructiveRole);
        prompt.addButton(QMessageBox::Cancel);
        prompt.setDefaultButton(skip);
        prompt.exec();
        if (prompt.clickedButton() != skip && prompt.clickedButton() != overwrite)
            return;
        replace = prompt.clickedButton() == overwrite;
    } else {
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (cache.isEmpty()) {
            logMessage("No cache folder is available for desktop drag and drop.");
            return;
        }
        destination = QDir(cache).filePath("Drag/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (!QDir().mkpath(destination)) {
            logMessage("Cannot create drag cache " + destination);
            return;
        }
    }
    const auto label = QString("%1 · %2 selected").arg(drag ? "Prepare desktop drag" : upload ? "Upload" : "Download")
                                                     .arg(sources.size());
    const auto direction = upload ? fr::Transfer::Direction::Upload : fr::Transfer::Direction::Download;
    auto *item = new QListWidgetItem(label + " · Queued", queue);
    item->setData(Qt::UserRole, Queued);
    jobs.insert(item, {{direction, endpoint, sources, destination, replace}, label, drag});
    logMessage(label + " → " + destination);
    transfersButton->setChecked(true);
    transferPanel->show();
    startNext();
}

void Explorer::startNext()
{
    if (control) {
        actions();
        return;
    }
    for (int i = 0; i < queue->count(); ++i) {
        auto *item = queue->item(i);
        if (item->data(Qt::UserRole).toInt() != Queued)
            continue;
        active = item;
        queue->setCurrentItem(item);
        const auto job = jobs.value(item);
        item->setData(Qt::UserRole, Active);
        item->setText(job.title + " · Running");
        control = std::make_shared<fr::Control>();
        running.setFuture(QtConcurrent::run([this, job, state = control] {
            return fr::runTransfer(job.transfer, state, [this, state](const fr::Progress &value) {
                QMetaObject::invokeMethod(this, [this, state, value] {
                    if (control == state)
                        progress(value);
                }, Qt::QueuedConnection);
            });
        }));
        break;
    }
    actions();
}

void Explorer::progress(const fr::Progress &value)
{
    const auto eta = value.eta < 0 ? QStringLiteral("—") :
        value.eta < 60 ? QString("%1 s").arg(value.eta) : QString("%1 min %2 s").arg(value.eta / 60).arg(value.eta % 60);
    const auto text = QString("%1  ·  %2 / %3  ·  %4/s  ·  ETA %5")
        .arg(value.status, bytes(value.transferred), bytes(value.total), bytes(value.bytesPerSecond), eta);
    detail->setText(detail->fontMetrics().elidedText(text, Qt::ElideMiddle, qMax(180, width() - 300)));
    detail->setToolTip(text);
    meter->setRange(0, value.total < 0 ? 0 : 1000);
    if (value.total >= 0)
        meter->setValue(value.total > 0 ? int(qBound(0.0, double(value.processed) / value.total, 1.0) * 1000) : 1000);
}

void Explorer::cancelSelected()
{
    auto *item = queue->currentItem();
    if (!item)
        item = active;
    if (!item)
        return;
    if (item == active) {
        control->cancelled.store(true);
        detail->setText("Cancelling…");
    } else if (item->data(Qt::UserRole).toInt() == Queued) {
        const auto job = jobs.take(item);
        if (job.forDrag)
            QDir(job.transfer.destination).removeRecursively();
        item->setData(Qt::UserRole, Finished);
        item->setText(job.title + " · Cancelled");
        logMessage(item->text());
    }
    actions();
}

void Explorer::finishTransfer()
{
    const auto result = running.result();
    const auto job = jobs.take(active);
    active->setData(Qt::UserRole, Finished);
    active->setText(job.title + " · " + result);
    logMessage(active->text());
    active = nullptr;
    control.reset();
    pauseButton->setText("Pause");
    meter->setRange(0, 1000);
    meter->setValue(result.startsWith("Completed") ? 1000 : 0);
    detail->setText(detail->fontMetrics().elidedText(result, Qt::ElideRight, qMax(180, width() - 300)));
    detail->setToolTip(result);
#ifndef Q_OS_WIN
    if (job.forDrag) {
        if (result == "Completed") {
            stagedPaths = job.transfer.sources;
            stagedUrls.clear();
            for (const auto &path : stagedPaths)
                stagedUrls.append(QUrl::fromLocalFile(QDir(job.transfer.destination).filePath(path.section('/', -1))));
            logMessage("Ready for desktop drag. Drag the same selection into the system file manager.");
        } else {
            QDir(job.transfer.destination).removeRecursively();
        }
    } else
#endif
    if (job.transfer.direction == fr::Transfer::Direction::Download) {
        openLocal(local->path(), -1);
    } else if (!phone->path().isEmpty()) {
        openPhone(phone->path(), -1);
    }
    startNext();
}
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("Perl Studio");
    QApplication::setApplicationName("FreeRange Explorer");
    QApplication::setApplicationVersion(FREERANGE_VERSION);
    QApplication::setStyle("Fusion");
    QApplication::setWindowIcon(QIcon(":/branding/explorer.png"));
#ifdef Q_OS_WIN
    ui::registerWindowsFileDrag();
#endif
    app.setStyleSheet(R"(
        QWidget { background: #131a24; color: #e9f0f6; font-size: 13px; }
        QWidget:disabled { color: #77879b; }
        QLabel#wordmark { font-size: 27px; font-weight: 700; }
        QLabel#paneTitle { font-size: 16px; font-weight: 650; }
        QLabel#connectionState { color: #80dfc9; padding: 0px 8px; }
        QPushButton, QLineEdit, QSpinBox { background: #202c3b; border: 1px solid #35465c;
            border-radius: 5px; padding: 5px 8px; min-height: 19px; }
        QPushButton:hover { background: #2a3a4d; border-color: #80dfc9; }
        QPushButton:checked { background: #305e5a; border-color: #80dfc9; }
        QPushButton:disabled { background: #17212e; border-color: #273443; }
        QPushButton#primary { color: #11231f; background: #80dfc9; font-weight: 650; }
        QPushButton#primary:disabled { color: #77879b; background: #17212e; }
        QTableView, QListView, QPlainTextEdit { background: #16202c; alternate-background-color: #1a2634;
            gridline-color: #243143; border: 1px solid #35465c; border-radius: 4px;
            selection-background-color: #305e5a; selection-color: #ffffff; }
        QListView::item:selected { background: #305e5a; color: #ffffff; border-radius: 5px; }
        QHeaderView::section { background: #202c3b; border: none; border-right: 1px solid #35465c;
            padding: 6px; font-weight: 650; }
        QSplitter::handle { background: #35465c; }
        QProgressBar { border: 1px solid #35465c; border-radius: 3px; max-height: 8px; }
        QProgressBar::chunk { background: #80dfc9; border-radius: 3px; }
        QScrollArea#breadcrumbs { border: none; }
        QStatusBar { color: #aab9ca; }
    )");
    Explorer window;
    window.show();
    return app.exec();
}
