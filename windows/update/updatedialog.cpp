#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "ui/updatedialog.h"
#include "buildinfo.h"
#include "i18n.h"
#include "../packaging/installstate.h"
#include "../packaging/processargs.h"
#include "updatefeed.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QOperatingSystemVersion>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>
#include <memory>
#include <utility>

namespace Mucke {
namespace {
using namespace WindowsUpdate;

class BoundedDownload final : public QObject {
    QNetworkAccessManager manager;
    QTimer deadline;
    QNetworkReply *reply = nullptr;
    QIODevice *destination = nullptr;
    QSet<QString> hosts;
    std::function<void(bool)> finished;
    std::function<void(qint64)> progress;
    qint64 limit = 0;
    qint64 received = 0;
    int redirects = 0;

    void disposeReply() {
        if (auto *old = std::exchange(reply, nullptr)) {
            old->disconnect(this);
            if (!old->isFinished()) old->abort();
            old->deleteLater();
        }
    }

    void complete(bool ok) {
        deadline.stop();
        disposeReply();
        auto callback = std::exchange(finished, {});
        destination = nullptr;
        progress = {};
        if (callback) callback(ok);
    }

    int httpStatus() const {
        return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }

    bool drain() {
        if (httpStatus() != 200) return false;
        const auto data = reply->readAll();
        if (data.size() > limit - received) return false;
        if (!data.isEmpty() && destination->write(data) != data.size()) return false;
        received += data.size();
        if (progress) progress(received);
        return true;
    }

    void fetch(const QUrl &url) {
        if (!allowedHttpsUrl(url, hosts)) {
            complete(false);
            return;
        }
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setRawHeader("Accept-Encoding", "identity");
        reply = manager.get(request);
        reply->setReadBufferSize(256 * 1024);
        connect(reply, &QNetworkReply::metaDataChanged, this, [this] {
            if (httpStatus() != 200) return;
            const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
            if (length.isValid() && length.toLongLong() > limit) complete(false);
        });
        connect(reply, &QIODevice::readyRead, this, [this] {
            if (httpStatus() == 200) {
                if (!drain()) complete(false);
            } else {
                // Ein Umleitungs- oder Fehlertext gehört nicht zum Download.
                reply->readAll();
            }
        });
        connect(reply, &QNetworkReply::finished, this, [this] {
            const auto target = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            if (reply->error() == QNetworkReply::NoError && !target.isEmpty()) {
                const auto next = reply->url().resolved(target);
                disposeReply();
                if (++redirects <= 5) fetch(next);
                else complete(false);
                return;
            }
            const auto encoding = reply->rawHeader("Content-Encoding").trimmed().toLower();
            complete(reply->error() == QNetworkReply::NoError
                     && (encoding.isEmpty() || encoding == "identity") && drain());
        });
    }

public:
    BoundedDownload() {
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this, [this] { complete(false); });
    }

    ~BoundedDownload() override { disposeReply(); }

    void start(const QUrl &url, QSet<QString> allowedHosts, qint64 maximumBytes, int timeout,
               QIODevice &output, std::function<void(bool)> done, std::function<void(qint64)> report = {}) {
        destination = &output;
        hosts = std::move(allowedHosts);
        limit = maximumBytes;
        received = 0;
        redirects = 0;
        finished = std::move(done);
        progress = std::move(report);
        deadline.start(timeout);
        fetch(url);
    }
};

class VerifiedInstaller {
    HANDLE file = INVALID_HANDLE_VALUE;
public:
    VerifiedInstaller() = default;
    VerifiedInstaller(const VerifiedInstaller &) = delete;
    VerifiedInstaller &operator=(const VerifiedInstaller &) = delete;
    ~VerifiedInstaller() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }

    bool verify(const QString &path, const Release &release) {
        // Bis Setup fertig ist, darf niemand die geprüften Bytes ändern oder ersetzen.
        file = CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        LARGE_INTEGER size{};
        FILE_ATTRIBUTE_TAG_INFO attributes{};
        if (file == INVALID_HANDLE_VALUE
            || !GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof(attributes))
            || (attributes.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            || !GetFileSizeEx(file, &size) || size.QuadPart != release.size) return false;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray buffer(256 * 1024, Qt::Uninitialized);
        qint64 bytes = 0;
        while (!QThread::currentThread()->isInterruptionRequested()) {
            DWORD read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) return false;
            if (read == 0) return bytes == release.size && hash.result() == release.sha256;
            bytes += read;
            if (bytes > release.size) return false;
            hash.addData(QByteArrayView(buffer.constData(), read));
        }
        return false;
    }
};

constexpr auto packageName = "MuckeBaby-Setup.exe";
constexpr auto cleanupName = "mucke-setup-cleanup";

std::wstring nativePath(const QString &path) {
    return QDir::toNativeSeparators(path).toStdWString();
}

quint64 processCreationTime(HANDLE process) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process, &creation, &exit, &kernel, &user)) return 0;
    return (static_cast<quint64>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
}

bool recordCacheOwner(const QString &directory, HANDLE process, DWORD pid) {
    const auto creation = processCreationTime(process);
    if (!creation) return false;
    QSaveFile marker(QDir(directory).filePath(cleanupName));
    const auto bytes = "mucke-setup-v1 " + QByteArray::number(static_cast<quint64>(pid))
        + ' ' + QByteArray::number(creation) + '\n';
    return marker.open(QIODevice::WriteOnly) && marker.write(bytes) == bytes.size() && marker.commit();
}

bool setupStillRunning(DWORD pid, quint64 creation) {
    const auto process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER;
    const auto actualCreation = processCreationTime(process);
    const bool running = (actualCreation == 0 || actualCreation == creation)
        && WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
    CloseHandle(process);
    return running;
}

bool plainPath(const QString &path, bool directory) {
    const auto attributes = GetFileAttributesW(nativePath(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0
        && ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
}

void cleanFinishedSetups(const QString &cache) {
    if (cache.isEmpty()) return;
    const QDir root(cache);
    for (const auto &entry : root.entryList({"update-*"}, QDir::Dirs | QDir::NoSymLinks)) {
        const QDir directory(root.filePath(entry));
        const auto markerPath = directory.filePath(cleanupName);
        if (!plainPath(directory.absolutePath(), true) || !plainPath(markerPath, false)) continue;
        QFile marker(markerPath);
        if (!marker.open(QIODevice::ReadOnly)) continue;
        const auto fields = marker.read(80).trimmed().split(' ');
        const bool complete = marker.atEnd();
        marker.close();
        if (!complete || fields.size() != 3 || fields[0] != "mucke-setup-v1") continue;
        bool pidOk = false, creationOk = false;
        const auto pid = fields[1].toUInt(&pidOk);
        const auto creation = fields[2].toULongLong(&creationOk);
        if (!pidOk || !creationOk || !pid || !creation || setupStillRunning(pid, creation)) continue;

        // Nur den nachweislich zu diesem Setup gehörenden Cache-Eintrag entfernen.
        const auto package = directory.filePath(packageName);
        if (QFileInfo::exists(package) && (!plainPath(package, false) || !QFile::remove(package))) continue;
        if (QFile::remove(markerPath)) root.rmdir(entry);
    }
}

struct InstalledLayout {
    QDir root;
    WindowsInstall::InstallState state;
};

std::optional<InstalledLayout> installedLayout() {
    QDir root(QCoreApplication::applicationDirPath());
    const auto directory = root.dirName().toStdString();
    if (WindowsInstall::directoryVersion(directory) != MUCKE_VERSION || !root.cdUp()
        || root.dirName() != QStringLiteral("versions") || !root.cdUp()
        || !root.exists(QStringLiteral("MuckeBabyLauncher.exe"))) return std::nullopt;
    QFile file(root.filePath(QStringLiteral("mucke-install.state")));
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    const auto bytes = file.read(128);
    if (!file.atEnd()) return std::nullopt;
    const auto state = WindowsInstall::decodeState(std::string_view(bytes.constData(), bytes.size()));
    if (!state || (state->active != directory && state->trial != directory)) return std::nullopt;
    return InstalledLayout{root, *state};
}

bool compatible(const Release &release, const InstalledLayout &layout) {
    const auto &state = layout.state;
    const auto &prepared = state.pending.empty() ? state.trial : state.pending;
    const auto version = WindowsInstall::directoryVersion(prepared);
    return newerThan(release, QStringLiteral(MUCKE_VERSION), QString::fromLatin1(version.data(), version.size()),
                     QOperatingSystemVersion::current().microVersion());
}

class UpdateDialog final : public QDialog {
    FeedConfig config = configuredFeed();
    QByteArray feedBytes;
    QByteArray signature;
    QBuffer feedBody{&feedBytes};
    QBuffer sigBody{&signature};
    QFile packageBody;
    BoundedDownload download;
    QTimer setupPoll;
    HANDLE setupProcess = nullptr;
    QThread *verifier = nullptr;
    std::unique_ptr<QTemporaryDir> temporary;
    std::unique_ptr<VerifiedInstaller> packageLease;
    Release release;
    QLabel *status;
    QPlainTextEdit *notes;
    QProgressBar *progress;
    QPushButton *install;
    QPushButton *restartNow;
    QPushButton *later;
    std::function<QString()> restart;
    bool quiet;

    void tell(const QString &message) {
        progress->hide();
        install->setEnabled(false);
        status->setText(message);
        if (quiet) deleteLater();
    }

    void finishInstallation(const QString &message) {
        packageBody.close();
        packageLease.reset();
        temporary.reset();
        later->setEnabled(true);
        tell(message);
    }

    QString installError() const {
        return germanOrEnglish("Das Update konnte nicht vorbereitet werden. Die bisherige Version bleibt verfügbar.",
                               "The update could not be prepared. The previous version remains available.");
    }

    bool offerPreparedRestart(const InstalledLayout &installed) {
        const auto version = WindowsInstall::directoryVersion(installed.state.pending);
        if (quiet || !restart || !WindowsInstall::newerVersion(version, MUCKE_VERSION)) return false;
        tell(germanOrEnglish("Version %1 ist vorbereitet.", "Version %1 is prepared.")
                 .arg(QString::fromLatin1(version.data(), version.size())));
        install->hide();
        restartNow->show();
        return true;
    }

    void restartPreparedUpdate() {
        const auto installed = installedLayout();
        if (!installed || !WindowsInstall::newerVersion(
                WindowsInstall::directoryVersion(installed->state.pending), MUCKE_VERSION)) {
            restartNow->setEnabled(false);
            tell(germanOrEnglish("Kein Update zum Neustart vorbereitet. Suche erneut nach Updates.",
                                 "No update is prepared for restart. Check for updates again."));
            return;
        }
        const auto blocked = restart();
        if (!blocked.isEmpty()) tell(blocked);
    }

    void feedError(const QString &message) {
        const auto installed = installedLayout();
        if (!installed || !offerPreparedRestart(*installed)) tell(message);
    }

    void receiveFeed() {
        install->setEnabled(false);
        install->show();
        restartNow->setEnabled(true);
        restartNow->hide();
        notes->hide();
        progress->setRange(0, 0);
        progress->show();
        status->setText(germanOrEnglish("Updates werden gesucht …", "Checking for updates …"));
        feedBody.close();
        sigBody.close();
        feedBytes.clear();
        signature.clear();
        if (!config.enabled()) {
            tell(germanOrEnglish("Für diesen Build ist kein Windows-Updatekanal eingerichtet.",
                                 "This build has no configured Windows update channel."));
            return;
        }
        if (!installedLayout()) {
            tell(germanOrEnglish("Updates sind für Installationen über das Windows-Setup verfügbar.",
                                 "Updates are available for installations made with Windows Setup."));
            return;
        }
        cleanFinishedSetups(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
        const auto hosts = QSet<QString>{config.feed.host().toLower()};
        feedBody.open(QIODevice::WriteOnly);
        download.start(config.feed, hosts, maximumFeedBytes, 30000, feedBody, [this, hosts](bool ok) {
            if (!ok) {
                feedError(germanOrEnglish("Der Updatefeed ist nicht erreichbar.", "The update feed is unavailable."));
                return;
            }
            auto url = config.feed;
            url.setPath(url.path(QUrl::FullyEncoded) + QStringLiteral(".sig"), QUrl::StrictMode);
            sigBody.open(QIODevice::WriteOnly);
            download.start(url, hosts, signatureBytes, 30000, sigBody, [this](bool success) {
                const auto result = success ? verifyFeed(feedBytes, signature, config) : std::nullopt;
                if (!result) {
                    feedError(germanOrEnglish("Der Updatefeed konnte nicht verifiziert werden.",
                                              "The update feed could not be verified."));
                    return;
                }
                const auto installed = installedLayout();
                if (!installed || !compatible(*result, *installed)) {
                    if (installed && offerPreparedRestart(*installed)) return;
                    const auto prepared = installed && (!installed->state.pending.empty() || !installed->state.trial.empty());
                    tell(prepared
                         ? germanOrEnglish("Ein Update ist bereits vorbereitet. Öffne die App nach dem Beenden neu.",
                                           "An update is already prepared. Quit and reopen the app.")
                         : germanOrEnglish("Für diese Installation ist kein neueres passendes Paket verfügbar.",
                                           "There is no newer compatible package for this installation."));
                    return;
                }
                release = *result;
                const bool reveal = std::exchange(quiet, false);
                tell(germanOrEnglish("Version %1 ist verfügbar (%2). Installiere das Update für den nächsten Appstart.",
                                     "Version %1 is available (%2). Install the update for the next app launch.")
                         .arg(release.version, QLocale().formattedDataSize(release.size)));
                // Bei einer Hintergrundsuche mit Treffer wird der Dialog sichtbar.
                notes->setPlainText(release.notes);
                notes->setVisible(!release.notes.isEmpty());
                install->setEnabled(true);
                if (reveal) show();
            });
        });
    }

    void startSetup() {
        const auto installed = installedLayout();
        if (!packageLease || !installed || !compatible(release, *installed)) {
            finishInstallation(installError());
            return;
        }
        progress->setRange(0, 0);
        status->setText(germanOrEnglish("Das Update wird für den nächsten Start vorbereitet …",
                                       "Preparing the update for the next launch …"));
        later->setEnabled(false);
        const auto program = nativePath(packageBody.fileName());
        const auto directory = nativePath(installed->root.absolutePath());
        auto command = WindowsInstall::quoteArgument(program);
        for (const auto option : {L"/SP-", L"/VERYSILENT", L"/SUPPRESSMSGBOXES", L"/NORESTART",
                                  L"/NOCLOSEAPPLICATIONS", L"/NORESTARTAPPLICATIONS"}) {
            command += L' ' + WindowsInstall::quoteArgument(option);
        }
        command += L' ' + WindowsInstall::quoteArgument(L"/DIR=" + directory);

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, directory.c_str(), &startup, &process)) {
            finishInstallation(installError());
            return;
        }
        CloseHandle(process.hThread);
        setupProcess = process.hProcess;
        // Bei einem Schreibfehler bleibt der App-Marker gültig. Das laufende
        // Setup selbst schützt seine EXE zusätzlich vor dem Löschen.
        if (!recordCacheOwner(temporary->path(), setupProcess, process.dwProcessId))
            qWarning("Cannot transfer update cache ownership to setup");
        setupPoll.start(200);
    }

    void checkSetupExit() {
        if (WaitForSingleObject(setupProcess, 0) != WAIT_OBJECT_0) return;
        setupPoll.stop();
        DWORD result = 1;
        GetExitCodeProcess(setupProcess, &result);
        CloseHandle(std::exchange(setupProcess, nullptr));
        const auto installed = installedLayout();
        if (result != 0 || !installed
            || WindowsInstall::directoryVersion(installed->state.pending) != release.version.toStdString()) {
            finishInstallation(installError());
            return;
        }
        finishInstallation(germanOrEnglish("Version %1 ist vorbereitet. Sie startet, wenn du die App beendest und neu öffnest.",
                                           "Version %1 is prepared. It starts when you quit and reopen the app.")
                               .arg(release.version));
        offerPreparedRestart(*installed);
    }

    void verifyPackage() {
        packageBody.close();
        progress->setRange(0, 0);
        status->setText(germanOrEnglish("Die Installationsdatei wird geprüft …", "Verifying the installer …"));
        verifier = QThread::create([this, path = packageBody.fileName(), candidate = release] {
            auto lease = std::make_unique<VerifiedInstaller>();
            if (lease->verify(path, candidate)) packageLease = std::move(lease);
        });
        connect(verifier, &QThread::finished, this, [this] {
            verifier->deleteLater();
            verifier = nullptr;
            startSetup();
        });
        verifier->start();
    }

    void installRelease() {
        const auto installed = installedLayout();
        if (!installed || !compatible(release, *installed)) {
            tell(installError());
            return;
        }
        install->setEnabled(false);
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (cache.isEmpty() || !QDir().mkpath(cache)) {
            finishInstallation(installError());
            return;
        }
        if (QStorageInfo(cache).bytesAvailable() < release.size) {
            finishInstallation(germanOrEnglish("Für den Update-Download ist zu wenig Speicherplatz frei.",
                                          "There is not enough free space for the update download."));
            return;
        }
        temporary = std::make_unique<QTemporaryDir>(QDir(cache).filePath("update-XXXXXX"));
        packageBody.setFileName(temporary->filePath(packageName));
        if (!temporary->isValid() || !recordCacheOwner(temporary->path(), GetCurrentProcess(), GetCurrentProcessId())
            || !packageBody.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            finishInstallation(installError());
            return;
        }
        progress->setRange(0, 100);
        progress->setValue(0);
        progress->show();
        status->setText(germanOrEnglish("Das Update wird heruntergeladen …", "Downloading the update …"));
        download.start(release.url, config.downloadHosts, release.size, 900000, packageBody,
                       [this](bool ok) {
            if (!ok || !packageBody.flush() || packageBody.size() != release.size) {
                finishInstallation(installError());
                return;
            }
            verifyPackage();
        }, [this](qint64 received) { progress->setValue(static_cast<int>(100 * received / release.size)); });
    }

public:
    UpdateDialog(QWidget *parent, bool silent, std::function<QString()> requestRestart)
        : QDialog(parent), restart(std::move(requestRestart)), quiet(silent) {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName("updateDialog");
        setWindowTitle(germanOrEnglish("Softwareupdate", "Software update"));
        resize(480, 260);
        auto *layout = new QVBoxLayout(this);
        status = new QLabel(germanOrEnglish("Updates werden gesucht …", "Checking for updates …"));
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        status->setObjectName("updateStatus");
        layout->addWidget(status);
        notes = new QPlainTextEdit;
        notes->setReadOnly(true);
        notes->setAccessibleName(germanOrEnglish("Änderungen in dieser Version", "Changes in this release"));
        notes->hide();
        layout->addWidget(notes, 1);
        progress = new QProgressBar;
        progress->setRange(0, 0);
        layout->addWidget(progress);
        auto *buttons = new QDialogButtonBox;
        install = buttons->addButton(germanOrEnglish("Installieren", "Install"), QDialogButtonBox::ActionRole);
        install->setEnabled(false);
        install->setObjectName("installUpdate");
        restartNow = buttons->addButton(germanOrEnglish("Jetzt neu starten", "Restart now"), QDialogButtonBox::ActionRole);
        restartNow->setObjectName("restartUpdate");
        restartNow->hide();
        later = buttons->addButton(germanOrEnglish("Später", "Later"), QDialogButtonBox::RejectRole);
        layout->addWidget(buttons);
        connect(later, &QPushButton::clicked, this, &QDialog::reject);
        connect(install, &QPushButton::clicked, this, [this] { installRelease(); });
        connect(restartNow, &QPushButton::clicked, this, [this] { restartPreparedUpdate(); });
        connect(&setupPoll, &QTimer::timeout, this, [this] { checkSetupExit(); });
        QTimer::singleShot(0, this, [this] { receiveFeed(); });
    }

    ~UpdateDialog() override {
        delete verifier; // QThread::create unterbricht einen laufenden Prüfvorgang beim Löschen.
        if (setupProcess) {
            // Der unabhängige Installer darf auch nach dem regulären App-Ende fertig werden.
            if (WaitForSingleObject(setupProcess, 0) != WAIT_OBJECT_0)
                temporary->setAutoRemove(false);
            CloseHandle(setupProcess);
        }
        packageBody.close();
    }

    void present() {
        quiet = false;
        show();
        raise();
        activateWindow();
    }

    void refresh() {
        if (progress->isHidden()) receiveFeed();
    }

    void reject() override {
        if (!setupProcess) QDialog::reject();
    }
};
}

void checkForUpdates(QWidget *parent, bool quiet, std::function<QString()> restart) {
    if (!parent || QStandardPaths::isTestModeEnabled()
        || QCoreApplication::arguments().contains(QStringLiteral("--screenshots"))
        || QCoreApplication::arguments().contains(QStringLiteral("--quit-after"))) return;
    if (auto *existing = parent->findChild<QDialog *>(QStringLiteral("updateDialog"))) {
        auto *dialog = static_cast<UpdateDialog *>(existing);
        if (quiet) dialog->refresh();
        else dialog->present();
        return;
    }
    auto *dialog = new UpdateDialog(parent, quiet, std::move(restart));
    if (!quiet) dialog->present();
}

}
