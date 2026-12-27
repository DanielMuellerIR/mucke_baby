#include "cli.h"
#include "wincontrol.h"
#include "winsession.h"
#include "winsmtc.h"
#include <QApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QWidget>
#include <QTimer>
#include <QVariant>
#include <qt_windows.h>
#include <cstdio>
#include <cwchar>
#include <future>
#include <vector>

using namespace Mucke;

namespace {
int fail(const char *test) {
    std::fprintf(stderr, "%s failed\n", test);
    return 1;
}

BOOL CALLBACK findSessionWindow(HWND hwnd, LPARAM target) {
    wchar_t type[64]{};
    if (GetClassNameW(hwnd, type, 64) && std::wcscmp(type, L"MuckeBaby.SessionMonitor") == 0) {
        *reinterpret_cast<HWND *>(target) = hwnd;
        return FALSE;
    }
    return TRUE;
}

bool checkSessionMessages() {
    std::vector<bool> sleepEvents;
    int ends = 0;
    WindowsSessionMonitor monitor([&](bool asleep) { sleepEvents.push_back(asleep); }, [&] { ++ends; });
    if (!monitor.isAvailable()) return false;
    HWND hwnd = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), findSessionWindow, reinterpret_cast<LPARAM>(&hwnd));
    if (!hwnd) return false;
    SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
    SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
    SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
    SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMRESUMESUSPEND, 0);
    if (sleepEvents != std::vector<bool>{true, false}) return false;
    if (!SendMessageW(hwnd, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF)) return false;
    SendMessageW(hwnd, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF);
    if (ends) return false;
    SendMessageW(hwnd, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF);
    SendMessageW(hwnd, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF);
    return ends == 1;
}

bool checkPipe(const QString &path) {
    WindowsControlServer server;
    const auto handle = [](const QJsonObject &query, WindowsControlServer::Reply reply) {
        reply({{"text", query.value("text")}});
    };
    if (!server.listen(path, handle)) return false;
    WindowsControlServer duplicate;
    if (duplicate.listen(path, handle)) return false;

    auto client = std::async(std::launch::async, [&] {
        if (sendControlRequest(path + "-absent", "{\"cli\":1}\n").connected) return false;
        const QString title = QStringLiteral("Grüße – 音楽");
        const auto query = QJsonDocument(QJsonObject{{"cli", 1}, {"text", title}}).toJson(QJsonDocument::Compact) + '\n';
        const auto response = sendControlRequest(path, query);
        const auto json = QJsonDocument::fromJson(response.bytes).object();
        if (!response.connected || json.value("cli").toInt() != 1 || json.value("text").toString() != title) return false;
        return !sendControlRequest(path, QByteArray(cliRequestLimit + 1, 'x') + '\n').connected;
    });

    while (client.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        Sleep(1);
    }
    return client.get();
}
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QWidget window;
    window.setWindowTitle(QStringLiteral("Mucke, Baby! – Test"));
    WindowsTransportControls transport(&window, [](MediaButton button) {
        std::printf("SMTC button %d\n", int(button));
        std::fflush(stdout);
    });
    if (!transport.isAvailable()) return fail("SMTC GetForWindow");
    transport.publish({MediaStatus::Playing, true, true, true,
                       QStringLiteral("Grüße – 音楽"), QStringLiteral("Test"), QStringLiteral("Local Radio")});
    if (!transport.isAvailable()) return fail("SMTC playback status and metadata");
    if (app.arguments().contains(QStringLiteral("--interactive"))) {
        window.show();
        return app.exec();
    }
    const auto handle = window.winId();
    transport.setProperty("failNextWrite", true);
    transport.publish({MediaStatus::Paused, true, false, true, QStringLiteral("Retry"), {}, {}});
    if (transport.isAvailable()) return fail("SMTC simulated write failure");
    QEventLoop retry;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &retry, [&] {
        if (transport.isAvailable()) retry.quit();
    });
    poll.start(50);
    QTimer::singleShot(5000, &retry, &QEventLoop::quit);
    retry.exec();
    if (!transport.isAvailable() || window.winId() != handle) return fail("SMTC rebind on unchanged window");
    const QTemporaryDir directory;
    if (!directory.isValid() || !checkPipe(directory.path())) return fail("Named Pipe");
    if (!checkSessionMessages()) return fail("Session messages");
    std::puts("SMTC registration and metadata, local Named Pipe and session message handling passed");
}
