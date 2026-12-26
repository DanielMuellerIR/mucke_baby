#include "wincontrol.h"
#include "cli.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <qt_windows.h>
#include <sddl.h>
#include <atomic>
#include <system_error>
#include <thread>

namespace Mucke {
namespace {
struct CloseHandleDeleter {
    void operator()(void *handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

Handle adoptHandle(HANDLE value) {
    return Handle(value == INVALID_HANDLE_VALUE ? nullptr : value);
}

struct LocalFreeDeleter {
    void operator()(void *value) const { LocalFree(value); }
};
using LocalAllocation = std::unique_ptr<void, LocalFreeDeleter>;

struct Identity {
    QString user;
    QString logon;
    DWORD session = 0;
    bool valid() const { return !user.isEmpty() && !logon.isEmpty(); }
};

QByteArray tokenData(HANDLE token, TOKEN_INFORMATION_CLASS property) {
    DWORD size = 0;
    GetTokenInformation(token, property, nullptr, 0, &size);
    if (!size) return {};
    QByteArray data(size, Qt::Uninitialized);
    if (!GetTokenInformation(token, property, data.data(), size, &size)) return {};
    return data;
}

QString sidString(PSID sid) {
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid, &text)) return {};
    const LocalAllocation storage(text);
    return QString::fromWCharArray(text);
}

Identity processIdentity(HANDLE process, DWORD pid) {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &rawToken)) return {};
    const Handle token(rawToken);
    const auto user = tokenData(token.get(), TokenUser);
    const auto logon = tokenData(token.get(), TokenLogonSid);
    DWORD session = 0;
    if (user.isEmpty() || logon.isEmpty() || !ProcessIdToSessionId(pid, &session)) return {};
    const auto *groups = reinterpret_cast<const TOKEN_GROUPS *>(logon.constData());
    if (groups->GroupCount != 1) return {};
    return {sidString(reinterpret_cast<const TOKEN_USER *>(user.constData())->User.Sid),
            sidString(groups->Groups[0].Sid), session};
}

QString pipeName(const QString &dataDir, const Identity &identity) {
    const QFileInfo directory(dataDir);
    const auto canonical = directory.canonicalFilePath();
    const auto profile = canonical.isEmpty() ? QDir::cleanPath(directory.absoluteFilePath()) : canonical;
    const auto digest = QCryptographicHash::hash(profile.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
    return QStringLiteral(R"(\\.\pipe\mucke-baby-%1-%2-%3)")
        .arg(identity.session).arg(identity.logon, QString::fromLatin1(digest));
}

bool isCurrentLogonServer(HANDLE pipe, const Identity &client) {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) return false;
    const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) return false;
    const auto server = processIdentity(process.get(), pid);
    return server.valid() && server.session == client.session && server.user == client.user && server.logon == client.logon;
}

class PipeIO {
public:
    explicit PipeIO(HANDLE pipe, HANDLE stop = nullptr)
        : pipe(pipe), stop(stop), event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    bool isValid() const { return bool(event); }

    bool connect() {
        while (!stop || WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
            auto operation = begin();
            if (ConnectNamedPipe(pipe, &operation)) return true;
            DWORD error = GetLastError();
            if (error == ERROR_PIPE_CONNECTED) return true;
            if (error == ERROR_IO_PENDING) {
                DWORD count = 0;
                if (complete(operation, count, QDeadlineTimer(QDeadlineTimer::Forever))) return true;
                error = GetLastError();
            }
            if (error != ERROR_NO_DATA && error != ERROR_PIPE_NOT_CONNECTED && error != ERROR_BROKEN_PIPE) return false;
            DisconnectNamedPipe(pipe);
        }
        return false;
    }

    bool read(char *buffer, DWORD size, DWORD &count, QDeadlineTimer deadline) {
        auto operation = begin();
        if (ReadFile(pipe, buffer, size, &count, &operation)) return true;
        return GetLastError() == ERROR_IO_PENDING && complete(operation, count, deadline);
    }

    bool write(const QByteArray &bytes, QDeadlineTimer deadline) {
        auto operation = begin();
        DWORD count = 0;
        if (!WriteFile(pipe, bytes.constData(), DWORD(bytes.size()), &count, &operation)) {
            if (GetLastError() != ERROR_IO_PENDING || !complete(operation, count, deadline)) return false;
        }
        return count == DWORD(bytes.size());
    }

private:
    OVERLAPPED begin() {
        ResetEvent(event.get());
        OVERLAPPED operation{};
        operation.hEvent = event.get();
        return operation;
    }

    bool complete(OVERLAPPED &operation, DWORD &count, QDeadlineTimer deadline) {
        HANDLE events[] = {event.get(), stop};
        const auto timeout = deadline.isForever() ? INFINITE : DWORD(deadline.remainingTime());
        if (WaitForMultipleObjects(stop ? 2 : 1, events, FALSE, timeout) == WAIT_OBJECT_0) {
            return GetOverlappedResult(pipe, &operation, &count, FALSE);
        }
        CancelIoEx(pipe, &operation);
        // OVERLAPPED und Puffer bleiben bis zum Abschluss der abgebrochenen Operation gültig.
        GetOverlappedResult(pipe, &operation, &count, TRUE);
        return false;
    }

    HANDLE pipe;
    HANDLE stop;
    Handle event;
};

QByteArray readFrame(PipeIO &io, qsizetype limit, QDeadlineTimer deadline) {
    QByteArray bytes;
    char buffer[8192];
    while (!deadline.hasExpired()) {
        DWORD count = 0;
        const auto capacity = DWORD(qMin<qsizetype>(sizeof(buffer), limit + 1 - bytes.size()));
        if (!io.read(buffer, capacity, count, deadline) || !count) break;
        bytes.append(buffer, count);
        if (bytes.size() > limit) break;
        if (const auto end = bytes.indexOf('\n'); end >= 0) {
            // Pro Verbindung ist genau ein Request beziehungsweise eine Antwort erlaubt.
            if (end + 1 == bytes.size()) return bytes;
            break;
        }
    }
    return {};
}

Handle openPipe(const QString &name, int connectTimeoutMs) {
    const auto path = name.toStdWString();
    const QDeadlineTimer deadline(connectTimeoutMs);
    do {
        auto pipe = adoptHandle(CreateFileW(path.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES,
                                            0, nullptr, OPEN_EXISTING,
                                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                            nullptr));
        if (pipe) return pipe;
        if (GetLastError() != ERROR_PIPE_BUSY || deadline.hasExpired() ||
            !WaitNamedPipeW(path.c_str(), DWORD(qMax<qint64>(1, deadline.remainingTime())))) break;
    } while (!deadline.hasExpired());
    return {};
}
}

ControlResponse sendControlRequest(const QString &dataDir, const QByteArray &request, int connectTimeoutMs) {
    if (request.size() > cliRequestLimit || !request.endsWith('\n')) return {};
    const auto identity = processIdentity(GetCurrentProcess(), GetCurrentProcessId());
    if (!identity.valid()) return {};
    const auto pipe = openPipe(pipeName(dataDir, identity), connectTimeoutMs);
    if (!pipe) return {};
    if (!isCurrentLogonServer(pipe.get(), identity)) return {true, {}};
    PipeIO io(pipe.get());
    const QDeadlineTimer deadline(3500);
    if (!io.isValid() || !io.write(request, deadline)) return {true, {}};
    auto response = readFrame(io, cliReplyLimit, deadline);
    // Ohne Empfangsbestätigung könnte DisconnectNamedPipe noch ungelesene Bytes verwerfen.
    if (!response.isEmpty()) io.write(QByteArrayLiteral("\n"), deadline);
    return {true, std::move(response)};
}

class WindowsControlServer::Impl {
public:
    explicit Impl(WindowsControlServer *owner)
        : owner(owner), stop(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    ~Impl() {
        if (worker.joinable()) {
            SetEvent(stop.get());
            worker.join();
        }
    }

    bool start(const QString &dataDir, Handler requestHandler) {
        if (!stop || worker.joinable() || !requestHandler) return false;
        const auto identity = processIdentity(GetCurrentProcess(), GetCurrentProcessId());
        if (!identity.valid()) return false;
        // Der Logon-SID gilt nur für diese Anmeldung. OWNER RIGHTS begrenzt den
        // impliziten Zugriff desselben Profilinhabers aus einer anderen Anmeldung.
        const auto acl = QStringLiteral("D:P(A;;GA;;;%1)(A;;RC;;;OW)").arg(identity.logon).toStdWString();
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1,
                                                                 &descriptor, nullptr)) return false;
        const LocalAllocation securityDescriptor(descriptor);
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        const auto name = pipeName(dataDir, identity).toStdWString();
        pipe = adoptHandle(CreateNamedPipeW(name.c_str(),
                                           PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                           PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                           1, 64 * 1024, cliRequestLimit, 0, &security));
        if (!pipe) return false;
        handler = std::move(requestHandler);
        try {
            worker = std::thread([this] { serve(); });
        } catch (const std::system_error &) {
            pipe.reset();
            return false;
        }
        return true;
    }

private:
    struct Job {
        Handle ready{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::atomic_bool expired{false};
        std::atomic_bool completed{false};
        QByteArray response;
    };

    void serve() {
        PipeIO io(pipe.get(), stop.get());
        if (!io.isValid()) return;
        while (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT && io.connect()) {
            const QDeadlineTimer deadline(5000);
            respond(io, deadline);
            DisconnectNamedPipe(pipe.get());
        }
    }

    void respond(PipeIO &io, QDeadlineTimer deadline) {
        const auto bytes = readFrame(io, cliRequestLimit, deadline);
        const auto document = QJsonDocument::fromJson(bytes);
        if (!document.isObject()) return;
        const auto request = document.object();
        const auto job = std::make_shared<Job>();
        if (!job->ready) return;
        QMetaObject::invokeMethod(owner, [this, request, job] {
            if (job->expired.load()) return;
            handler(request, [cli = request.contains("cli"), job](QJsonObject result) {
                if (job->expired.load() || job->completed.load()) return;
                if (cli) result.insert("cli", 1);
                job->response = QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n';
                if (job->response.size() > cliReplyLimit) {
                    job->response = QByteArrayLiteral("{\"cli\":1,\"error\":\"result_too_large\"}\n");
                }
                job->completed.store(true);
                SetEvent(job->ready.get());
            });
        }, Qt::QueuedConnection);

        HANDLE events[] = {stop.get(), job->ready.get()};
        const auto status = WaitForMultipleObjects(2, events, FALSE, DWORD(deadline.remainingTime()));
        job->expired.store(true);
        if (status != WAIT_OBJECT_0 + 1 || !job->completed.load() || !io.write(job->response, deadline)) return;
        char ack;
        DWORD count = 0;
        io.read(&ack, 1, count, deadline);
    }

    WindowsControlServer *owner;
    Handle stop;
    Handle pipe;
    Handler handler;
    std::thread worker;
};

WindowsControlServer::WindowsControlServer() : d(std::make_unique<Impl>(this)) {}
WindowsControlServer::~WindowsControlServer() = default;
bool WindowsControlServer::listen(const QString &dataDir, Handler handler) {
    return d->start(dataDir, std::move(handler));
}
}
