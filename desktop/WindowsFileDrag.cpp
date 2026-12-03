#include "WindowsFileDrag.h"
#include "Transfers.h"

#include <QHash>
#include <QMimeData>
#include <QSet>
#include <QTemporaryFile>
#include <QWindowsMimeConverter>
#include <qt_windows.h>
#include <shlobj.h>
#include <algorithm>
#include <limits>

namespace ui {
namespace {
const QString VirtualFiles = "application/x-freerange-virtual-files";

struct ShellFile {
    QString path;
    QString relativeName;
    fr::Entry entry;
};

using ReportError = std::function<void(QString)>;

class RemoteStream final : public IStream {
public:
    RemoteStream(fr::Endpoint endpoint, ShellFile file, ReportError reportError)
        : endpoint(std::move(endpoint)), file(std::move(file)), reportError(std::move(reportError))
    {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (id != IID_IUnknown && id != IID_ISequentialStream && id != IID_IStream)
            return E_NOINTERFACE;
        *object = static_cast<IStream *>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto remaining = --references;
        if (!remaining)
            delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE Read(void *output, ULONG count, ULONG *read) override
    {
        if (read)
            *read = 0;
        if (!count)
            return S_OK;
        if (!output)
            return STG_E_INVALIDPOINTER;
        if (failed || position > std::numeric_limits<qint64>::max() - count)
            return STG_E_READFAULT;
        try {
            fill(position + count);
            if (position >= buffered)
                return S_FALSE;
            if (!cache.seek(position))
                throw fr::Error{cache.errorString(), "local"};
            const auto copied = cache.read(static_cast<char *>(output), qMin<qint64>(count, buffered - position));
            if (copied < 0)
                throw fr::Error{cache.errorString(), "local"};
            position += copied;
            if (read)
                *read = static_cast<ULONG>(copied);
            return copied == count ? S_OK : S_FALSE;
        } catch (const fr::Error &error) {
            return fail(error);
        }
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER distance, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        qint64 base = 0;
        if (origin == STREAM_SEEK_CUR) {
            base = position;
        } else if (origin == STREAM_SEEK_END) {
            const auto status = calculateSize();
            if (FAILED(status))
                return status;
            base = file.entry.size;
        } else if (origin != STREAM_SEEK_SET) {
            return STG_E_INVALIDFUNCTION;
        }
        if (distance.QuadPart < -base || distance.QuadPart > std::numeric_limits<qint64>::max() - base)
            return STG_E_INVALIDFUNCTION;
        position = base + distance.QuadPart;
        if (newPosition)
            newPosition->QuadPart = position;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD flags) override
    {
        if (!stat)
            return E_POINTER;
        *stat = {};
        const auto status = calculateSize();
        if (FAILED(status))
            return status;
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = file.entry.size;
        stat->grfMode = STGM_READ;
        if (!(flags & STATFLAG_NONAME)) {
            const auto name = file.entry.name.toStdWString();
            stat->pwcsName = static_cast<wchar_t *>(CoTaskMemAlloc((name.size() + 1) * sizeof(wchar_t)));
            if (!stat->pwcsName)
                return E_OUTOFMEMORY;
            std::copy_n(name.c_str(), name.size() + 1, stat->pwcsName);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream *target, ULARGE_INTEGER count, ULARGE_INTEGER *read,
                                     ULARGE_INTEGER *written) override
    {
        if (read)
            read->QuadPart = 0;
        if (written)
            written->QuadPart = 0;
        if (!target)
            return STG_E_INVALIDPOINTER;
        QByteArray buffer(fr::Chunk, Qt::Uninitialized);
        while (count.QuadPart) {
            ULONG received = 0;
            const auto result = Read(buffer.data(), static_cast<ULONG>(qMin<quint64>(count.QuadPart, fr::Chunk)),
                                     &received);
            if (FAILED(result))
                return result;
            if (!received)
                return S_FALSE;
            if (read)
                read->QuadPart += received;
            ULONG sent = 0;
            const auto writeResult = target->Write(buffer.constData(), received, &sent);
            if (written)
                written->QuadPart += sent;
            if (FAILED(writeResult))
                return writeResult;
            if (sent != received)
                return STG_E_MEDIUMFULL;
            count.QuadPart -= received;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override { return E_NOTIMPL; }

private:
    HRESULT calculateSize()
    {
        if (failed)
            return STG_E_READFAULT;
        if (file.entry.size >= 0)
            return S_OK;
        try {
            start();
            file.entry.size = download->size();
            if (file.entry.size < 0) {
                fill(std::numeric_limits<qint64>::max());
                file.entry.size = buffered;
            }
            return S_OK;
        } catch (const fr::Error &error) {
            return fail(error);
        }
    }

    void start()
    {
        if (download || complete)
            return;
        if (!cache.open())
            throw fr::Error{cache.errorString(), "local"};
        download = std::make_unique<fr::Download>(endpoint, file.path);
        if (file.entry.size >= 0 && download->size() >= 0 && file.entry.size != download->size())
            throw fr::Error{"The file changed after it was listed.", "transfer"};
    }

    void fill(qint64 end)
    {
        if (complete || (buffered >= end && buffered != file.entry.size))
            return;
        start();
        if (!cache.seek(buffered))
            throw fr::Error{cache.errorString(), "local"};
        // Verify the protocol end frame even if the Shell reads exactly the advertised size.
        while (buffered < end || buffered == file.entry.size) {
            const auto data = download->next();
            if (data.isEmpty()) {
                if (file.entry.size >= 0 && buffered != file.entry.size)
                    throw fr::Error{"The file changed after it was listed.", "transfer"};
                complete = true;
                download.reset();
                file.entry.size = buffered;
                break;
            }
            if (file.entry.size >= 0 && data.size() > file.entry.size - buffered)
                throw fr::Error{"The file changed after it was listed.", "transfer"};
            if (cache.write(data) != data.size())
                throw fr::Error{cache.errorString(), "local"};
            buffered += data.size();
        }
    }

    HRESULT fail(const fr::Error &error)
    {
        failed = true;
        download.reset();
        reportError(file.entry.name + QStringLiteral(" · ") + error.message);
        return STG_E_READFAULT;
    }

    std::atomic<ULONG> references{1};
    fr::Endpoint endpoint;
    ShellFile file;
    ReportError reportError;
    QTemporaryFile cache;
    std::unique_ptr<fr::Download> download;
    qint64 position = 0;
    qint64 buffered = 0;
    bool complete = false;
    bool failed = false;
};

class RemoteMimeData final : public QMimeData {
public:
    RemoteMimeData(fr::Endpoint endpoint, QHash<QString, fr::Entry> entries, ReportError reportError)
        : endpoint(std::move(endpoint)), entries(std::move(entries)), reportError(std::move(reportError))
    {
        setData(VirtualFiles, QByteArrayLiteral("1"));
    }

    bool describe() const
    {
        if (prepared)
            return !files.isEmpty();
        prepared = true;
        auto paths = entries.keys();
        paths.sort();
        QSet<QString> names;
        try {
            for (const auto &path : paths) {
                const auto entry = entries.value(path);
                append(path, {}, entry, names);
            }
        } catch (const fr::Error &error) {
            files.clear();
            reportError(error.message);
        }
        return !files.isEmpty();
    }

    fr::Endpoint endpoint;
    QHash<QString, fr::Entry> entries;
    ReportError reportError;
    mutable QList<ShellFile> files;

private:
    void append(const QString &path, const QString &parent, const fr::Entry &entry, QSet<QString> &names) const
    {
        const auto relative = parent.isEmpty() ? entry.name : parent + '\\' + entry.name;
        if (!fr::validLocalName(entry.name) || relative.size() >= MAX_PATH)
            throw fr::Error{"Windows cannot copy this path: " + relative, "name"};
        const auto folded = relative.toCaseFolded();
        if (names.contains(folded))
            throw fr::Error{"Multiple items use the same Windows path: " + relative, "name"};
        if (files.size() >= 200000)
            throw fr::Error{"Select fewer items for this copy.", "limit"};
        names.insert(folded);
        files.append({path, relative, entry});
        if (entry.directory)
            for (const auto &child : fr::list(endpoint, path))
                append(fr::childPath(path, child.name), relative, child, names);
    }

    mutable bool prepared = false;
};

class WindowsFileConverter final : public QWindowsMimeConverter {
public:
    bool canConvertFromMime(const FORMATETC &format, const QMimeData *data) const override
    {
        return dynamic_cast<const RemoteMimeData *>(data) && format.dwAspect == DVASPECT_CONTENT &&
            ((format.cfFormat == descriptor && (format.tymed & TYMED_HGLOBAL)) ||
             (format.cfFormat == contents && (format.tymed & TYMED_ISTREAM) && format.lindex >= -1));
    }

    bool convertFromMime(const FORMATETC &format, const QMimeData *data, STGMEDIUM *medium) const override
    {
        const auto *remote = dynamic_cast<const RemoteMimeData *>(data);
        if (!remote || !remote->describe())
            return false;
        *medium = {};
        if (format.cfFormat == contents) {
            const auto index = qMax(0L, format.lindex);
            if (index >= remote->files.size() || remote->files[index].entry.directory)
                return false;
            medium->tymed = TYMED_ISTREAM;
            medium->pstm = new RemoteStream(remote->endpoint, remote->files[index], remote->reportError);
            return true;
        }
        const auto count = static_cast<UINT>(remote->files.size());
        const auto bytes = offsetof(FILEGROUPDESCRIPTORW, fgd) + count * sizeof(FILEDESCRIPTORW);
        const auto memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!memory)
            return false;
        auto *group = static_cast<FILEGROUPDESCRIPTORW *>(GlobalLock(memory));
        if (!group) {
            GlobalFree(memory);
            return false;
        }
        group->cItems = count;
        auto *descriptors = reinterpret_cast<FILEDESCRIPTORW *>(
            reinterpret_cast<BYTE *>(group) + offsetof(FILEGROUPDESCRIPTORW, fgd));
        for (UINT i = 0; i < count; ++i) {
            const auto &file = remote->files[i];
            auto &item = descriptors[i];
            item.dwFlags = FD_ATTRIBUTES | FD_UNICODE;
            item.dwFileAttributes = file.entry.directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            file.relativeName.toWCharArray(item.cFileName);
            if (!file.entry.directory) {
                item.dwFlags |= FD_PROGRESSUI;
                if (file.entry.size >= 0) {
                    item.dwFlags |= FD_FILESIZE;
                    item.nFileSizeHigh = static_cast<DWORD>(file.entry.size >> 32);
                    item.nFileSizeLow = static_cast<DWORD>(file.entry.size);
                }
            }
        }
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return true;
    }

    QList<FORMATETC> formatsForMime(const QString &type, const QMimeData *data) const override
    {
        if (type != VirtualFiles || !dynamic_cast<const RemoteMimeData *>(data))
            return {};
        return {{descriptor, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                {contents, nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM}};
    }

    bool canConvertToMime(const QString &, IDataObject *) const override { return false; }
    QVariant convertToMime(const QString &, IDataObject *, QMetaType) const override { return {}; }
    QString mimeForFormat(const FORMATETC &) const override { return {}; }

private:
    const CLIPFORMAT descriptor = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileGroupDescriptorW"));
    const CLIPFORMAT contents = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileContents"));
};
}

void registerWindowsFileDrag()
{
    // Qt owns registered heap-allocated converters until application shutdown.
    new WindowsFileConverter;
}

QMimeData *windowsFileDrag(const fr::Endpoint &endpoint, const QHash<QString, fr::Entry> &entries,
                           std::function<void(QString)> reportError)
{
    return new RemoteMimeData(endpoint, entries, std::move(reportError));
}
}
