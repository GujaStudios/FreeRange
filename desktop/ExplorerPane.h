#pragma once
#include "Connection.h"
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QDropEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QHash>
#include <QLabel>
#include <QLocale>
#include <QMimeData>
#include <QPushButton>
#include <QQueue>
#include <QScrollArea>
#include <QStyle>
#include <QListView>
#include <QScrollBar>
#include <QStackedLayout>
#include <QStandardItemModel>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>

namespace ui {
inline const QString RemoteMime = "application/x-freerange-paths";
inline constexpr int PathRole = Qt::UserRole;
inline constexpr int DirectoryRole = Qt::UserRole + 1;
inline constexpr int SizeRole = Qt::UserRole + 2;
inline constexpr int ModifiedRole = Qt::UserRole + 3;
inline constexpr int ThumbnailRequestedRole = Qt::UserRole + 4;

inline QString bytes(qint64 value)
{
    return value < 0 ? QStringLiteral("—") : QLocale().formattedDataSize(value);
}

inline QPushButton *button(const QString &label, QLayout *layout, const std::function<void()> &action)
{
    auto *result = new QPushButton(label);
    layout->addWidget(result);
    QObject::connect(result, &QPushButton::clicked, result, action);
    return result;
}

template <typename View>
class FileItemView : public View {
public:
    std::function<void()> beginDrag;
    std::function<bool(const QDropEvent *)> accepts;
    std::function<void(QDropEvent *, const QModelIndex &)> receive;

protected:
    void startDrag(Qt::DropActions) override { beginDrag(); }
    void dragEnterEvent(QDragEnterEvent *event) override { acceptCopy(event); }
    void dragMoveEvent(QDragMoveEvent *event) override { acceptCopy(event); }

    void dropEvent(QDropEvent *event) override
    {
        if (acceptCopy(event))
            receive(event, this->indexAt(event->position().toPoint()));
    }

private:
    bool acceptCopy(QDropEvent *event)
    {
        if (!accepts(event)) {
            event->ignore();
            return false;
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        return true;
    }
};

class Files : public QWidget {
public:
    explicit Files(bool remote) : remote(remote), model(this), selection(&model, this)
    {
        folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
        fileIcon = style()->standardIcon(QStyle::SP_FileIcon);
        model.setHorizontalHeaderLabels({"Name", "Type", "Size", "Modified"});
        stack = new QStackedLayout(this);
        details = new FileItemView<QTableView>;
        configure(details);
        details->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < 4; ++column)
            details->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
        details->verticalHeader()->hide();
        details->verticalHeader()->setDefaultSectionSize(29);
        details->setAlternatingRowColors(true);
        details->setShowGrid(false);
        if (!remote) {
            details->hideColumn(1);
            details->hideColumn(3);
        }
        if (remote) {
            grid = new FileItemView<QListView>;
            grid->setViewMode(QListView::IconMode);
            grid->setMovement(QListView::Static);
            // Qt resets drag and viewport drop handling when setting movement.
            configure(grid);
            grid->viewport()->setAcceptDrops(true);
            grid->setResizeMode(QListView::Adjust);
            grid->setUniformItemSizes(true);
            grid->setWordWrap(true);
            grid->setIconSize(QSize(88, 74));
            grid->setGridSize(QSize(130, 116));
            grid->viewport()->installEventFilter(this);
            connect(grid->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
                notifyViewportChanged();
            });
            setGrid(true);
        }
    }

    bool isGrid() const { return grid && stack->currentWidget() == grid; }

    void setGrid(bool enabled)
    {
        const bool hadFocus = stack->currentWidget()->hasFocus();
        auto *next = enabled ? static_cast<QWidget *>(grid) : details;
        stack->setCurrentWidget(next);
        if (hadFocus)
            next->setFocus();
        if (selection.currentIndex().isValid()) {
            auto *view = enabled ? static_cast<QAbstractItemView *>(grid) : details;
            view->scrollTo(selection.currentIndex().siblingAtColumn(0));
        }
        notifyViewportChanged();
    }

    QStringList selectedPaths() const
    {
        QStringList paths;
        for (const auto &index : selection.selectedRows(0))
            paths.append(index.data(PathRole).toString());
        paths.sort();
        return paths;
    }

    QHash<QString, fr::Entry> selectedEntries() const
    {
        QHash<QString, fr::Entry> entries;
        for (const auto &index : selection.selectedRows(0))
            entries.insert(index.data(PathRole).toString(),
                           {index.data().toString(), index.data(DirectoryRole).toBool(),
                            index.data(SizeRole).toLongLong(), index.data(ModifiedRole).toLongLong()});
        return entries;
    }

    QItemSelectionModel *selectionModel() { return &selection; }
    void clear()
    {
        thumbnails.clear();
        model.removeRows(0, model.rowCount());
    }

    void add(const QString &path, const fr::Entry &file)
    {
        auto *entry = new QStandardItem(file.name);
        entry->setIcon(file.directory ? folderIcon : fileIcon);
        entry->setData(path, PathRole);
        entry->setData(file.directory, DirectoryRole);
        entry->setData(file.size, SizeRole);
        entry->setData(file.modified, ModifiedRole);
        const auto date = file.modified > 0
            ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(file.modified), QLocale::ShortFormat)
            : QStringLiteral("—");
        const auto size = file.directory ? QStringLiteral("—") : bytes(file.size);
        entry->setToolTip(file.directory ? file.name : QString("%1\n%2 · %3").arg(file.name, size, date));
        model.appendRow({entry, new QStandardItem(file.directory ? "Folder" : "File"),
                         new QStandardItem(size), new QStandardItem(date)});
    }

    QModelIndex visibleThumbnail(const std::function<bool(const QModelIndex &)> &eligible) const
    {
        if (!isGrid() || !grid->isVisible())
            return {};
        const auto viewport = grid->viewport()->rect();
        for (int row = 0; row < model.rowCount(); ++row) {
            const auto index = model.index(row, 0);
            if (grid->visualRect(index).intersects(viewport) &&
                !index.data(ThumbnailRequestedRole).toBool() && eligible(index))
                return index;
        }
        return {};
    }

    void markThumbnailRequested(const QModelIndex &index) { model.setData(index, true, ThumbnailRequestedRole); }
    void setThumbnail(const QModelIndex &index, const QIcon &icon)
    {
        model.setData(index, icon, Qt::DecorationRole);
        thumbnails.enqueue(index);
        if (thumbnails.size() <= 384)
            return;
        const auto viewport = grid->viewport()->rect();
        for (qsizetype i = 0; i < thumbnails.size(); ++i) {
            if (grid->visualRect(thumbnails[i]).intersects(viewport))
                continue;
            const auto evicted = thumbnails.takeAt(i);
            model.setData(evicted, fileIcon, Qt::DecorationRole);
            model.setData(evicted, false, ThumbnailRequestedRole);
            break;
        }
    }

    std::function<void(QString)> openFolder;
    std::function<void(QStringList, QString)> dropped;
    std::function<QMimeData *(const QStringList &)> remoteDrag;
    std::function<void()> viewportChanged;
    bool dropAvailable = false;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
            notifyViewportChanged();
        return QWidget::eventFilter(watched, event);
    }

private:
    void notifyViewportChanged()
    {
        if (viewportChanged)
            viewportChanged();
    }

    template <typename View>
    void configure(FileItemView<View> *view)
    {
        view->setModel(&model);
        view->setSelectionModel(&selection);
        view->setSelectionMode(QAbstractItemView::ExtendedSelection);
        view->setSelectionBehavior(QAbstractItemView::SelectRows);
        view->setEditTriggers(QAbstractItemView::NoEditTriggers);
        view->setDragDropMode(QAbstractItemView::DragDrop);
        view->setDropIndicatorShown(false);
        view->setAccessibleName(remote ? "Android files" : "Local files");
        view->beginDrag = [this, view] {
            const auto paths = selectedPaths();
            if (paths.isEmpty() || (remote && !dropAvailable))
                return;
            auto *data = remote ? remoteDrag(paths) : new QMimeData;
            if (remote) {
                QByteArray encoded;
                QDataStream stream(&encoded, QIODevice::WriteOnly);
                stream << paths;
                data->setData(RemoteMime, encoded);
            } else {
                QList<QUrl> urls;
                for (const auto &path : paths)
                    urls.append(QUrl::fromLocalFile(path));
                data->setUrls(urls);
            }
            QDrag drag(view);
            drag.setMimeData(data);
            const auto current = view->currentIndex().siblingAtColumn(0);
            drag.setPixmap(qvariant_cast<QIcon>(current.data(Qt::DecorationRole)).pixmap(44, 44));
            drag.exec(Qt::CopyAction);
        };
        view->accepts = [this](const QDropEvent *event) {
            const auto *data = event->mimeData();
            return dropAvailable && event->possibleActions().testFlag(Qt::CopyAction) &&
                (remote ? data->hasUrls() && !data->hasFormat(RemoteMime) :
                          event->source() && data->hasFormat(RemoteMime));
        };
        view->receive = [this](QDropEvent *event, const QModelIndex &index) {
            const auto *data = event->mimeData();
            QStringList paths;
            if (remote) {
                for (const auto &url : data->urls())
                    if (url.isLocalFile())
                        paths.append(url.toLocalFile());
            } else {
                QDataStream stream(data->data(RemoteMime));
                stream >> paths;
                if (stream.status() != QDataStream::Ok)
                    return;
            }
            const auto entry = index.siblingAtColumn(0);
            if (!paths.isEmpty())
                dropped(paths, entry.data(DirectoryRole).toBool() ? entry.data(PathRole).toString() : QString());
        };
        connect(view, &QAbstractItemView::activated, this, [this](const QModelIndex &index) {
            const auto entry = index.siblingAtColumn(0);
            if (entry.data(DirectoryRole).toBool())
                openFolder(entry.data(PathRole).toString());
        });
        stack->addWidget(view);
    }

    bool remote;
    QIcon folderIcon;
    QIcon fileIcon;
    QQueue<QPersistentModelIndex> thumbnails;
    QStandardItemModel model;
    QItemSelectionModel selection;
    QStackedLayout *stack;
    FileItemView<QTableView> *details;
    FileItemView<QListView> *grid = nullptr;
};

class Pane : public QWidget {
public:
    explicit Pane(const QString &title, bool remote) : remote(remote)
    {
        auto *outer = new QVBoxLayout(this);
        auto *top = new QHBoxLayout;
        top->setSpacing(5);
        outer->addLayout(top);
        auto *heading = new QLabel(title);
        heading->setObjectName("paneTitle");
        top->addWidget(heading);
        top->addStretch();
        back = button("‹", top, [this] { if (index > 0) open(history[index - 1], index - 1); });
        forward = button("›", top, [this] {
            if (index + 1 < history.size())
                open(history[index + 1], index + 1);
        });
        up = button("↑", top, [this] {
            const auto current = path();
            if (current.isEmpty())
                return;
            if (this->remote) {
                const auto parent = current.section('/', 0, -2);
                open(parent.isEmpty() ? "/" : parent, -1);
            } else {
                QDir folder(current);
                if (folder.cdUp())
                    open(folder.absolutePath(), -1);
            }
        });
        back->setToolTip("Back");
        forward->setToolTip("Forward");
        up->setToolTip("Parent folder");
        refresh = button("↻", top, [this] { if (!path().isEmpty()) open(path(), index); });
        refresh->setToolTip("Refresh");
        for (auto *navigation : {back, forward, up, refresh}) {
            navigation->setFixedWidth(31);
            navigation->setAccessibleName(navigation->toolTip());
        }
        if (remote) {
            viewMode = button("Details", top, [this] {
                files->setGrid(!files->isGrid());
                viewMode->setText(files->isGrid() ? "Details" : "Grid");
            });
        } else {
            auto *choose = button({}, top, [this] {
                const auto selected = QFileDialog::getExistingDirectory(this, "Choose PC folder", path());
                if (!selected.isEmpty())
                    open(QDir::fromNativeSeparators(selected), -1);
            });
            choose->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
            choose->setFixedWidth(34);
            choose->setToolTip("Choose PC folder");
            choose->setAccessibleName("Choose PC folder");
        }

        auto *scroller = new QScrollArea;
        scroller->setObjectName("breadcrumbs");
        scroller->setWidgetResizable(true);
        scroller->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroller->setFixedHeight(49);
        auto *crumbContent = new QWidget;
        trail = new QHBoxLayout(crumbContent);
        trail->setContentsMargins(5, 2, 5, 2);
        trail->setSpacing(4);
        scroller->setWidget(crumbContent);
        outer->addWidget(scroller);
        files = new Files(remote);
        outer->addWidget(files, 1);
        actions = new QHBoxLayout;
        outer->addLayout(actions);
        files->openFolder = [this](const QString &path) { open(path, -1); };
        showPath();
    }

    QString path() const { return index < 0 ? QString() : history[index]; }

    void showDirectory(const QString &path, int visited)
    {
        if (visited >= 0) {
            index = visited;
        } else if (this->path() != path) {
            history = history.mid(0, index + 1);
            history.append(path);
            index = history.size() - 1;
        }
        showPath();
    }

    void clearDirectory()
    {
        history.clear();
        index = -1;
        files->clear();
        showPath();
    }

    std::function<void(QString, int)> open;
    Files *files;
    QHBoxLayout *actions;
    QString remoteRoot = "Shared folder";
private:
    void showPath()
    {
        while (auto *item = trail->takeAt(0)) {
            if (item->widget())
                item->widget()->deleteLater();
            delete item;
        }
        const auto current = path();
        if (current.isEmpty()) {
            trail->addWidget(new QLabel("Connect to your Android phone"));
        } else {
            QString prefix = "/";
            auto segments = current.split('/', Qt::SkipEmptyParts);
#ifdef Q_OS_WIN
            if (!remote && current.startsWith("//") && segments.size() >= 2) {
                const auto server = segments.takeFirst();
                const auto share = segments.takeFirst();
                prefix = "//" + server + "/" + share;
            } else if (!remote && !segments.isEmpty() && segments.first().endsWith(':')) {
                prefix = segments.takeFirst() + "/";
            }
#endif
            button(remote ? remoteRoot : QDir::toNativeSeparators(prefix), trail,
                   [this, prefix] { open(prefix, -1); });
            for (const auto &segment : segments) {
                trail->addWidget(new QLabel("›"));
                prefix += (prefix.endsWith('/') ? "" : "/") + segment;
                button(segment, trail, [this, prefix] { open(prefix, -1); });
            }
        }
        trail->addStretch();
        back->setEnabled(index > 0);
        forward->setEnabled(index + 1 < history.size());
        refresh->setEnabled(!current.isEmpty());
        up->setEnabled(!current.isEmpty() && current != "/" &&
                       (remote || !QDir(current).isRoot()));
    }

    bool remote;
    QStringList history;
    int index = -1;
    QHBoxLayout *trail;
    QPushButton *back;
    QPushButton *forward;
    QPushButton *up;
    QPushButton *refresh;
    QPushButton *viewMode = nullptr;
};
}
