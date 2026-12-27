#include "data/librarystore.h"
#include "i18n.h"
#include "data/catalogservice.h"
#include "media/mediaengine.h"
#include "ui/mainwindow.h"
#include "integration/cli.h"
#ifdef Q_OS_WIN
#include "winmedia.h"
#include "wincontrol.h"
#include "winsession.h"
#include "update/startup.h"
#include <QProcess>
#else
#include "integration/mpris.h"
#include "integration/sleepmonitor.h"
#endif
#include <QTemporaryDir>
#include "version.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <algorithm>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QPointer>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>
#include <QTranslator>
#include <QLibraryInfo>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace Mucke;
namespace {
QString stateName(PlaybackState value) {
    switch(value) {
    case PlaybackState::Stopped:return QStringLiteral("stopped");
    case PlaybackState::Resolving:return QStringLiteral("resolving");
    case PlaybackState::Buffering:return QStringLiteral("buffering");
    case PlaybackState::Playing:return QStringLiteral("playing");
    case PlaybackState::Paused:return QStringLiteral("paused");
    case PlaybackState::Error:return QStringLiteral("error");
    }
    return QStringLiteral("unknown");
}
QJsonObject statusObject(MediaEngine &engine, LibraryStore &store) {
    const auto s=engine.snapshot();
    return {{"version",MUCKE_VERSION},{"pid",double(QCoreApplication::applicationPid())},{"state",stateName(s.state)},
        {"stationID",s.stationID},{"station",s.stationName},{"title",s.heardTrack.raw},{"volume",s.volume},
        {"recordRequested",s.recordRequested},{"recordActive",s.recordActive},{"recordStatus",s.recordStatus},
        {"timeshiftAvailable",s.timeshiftAvailable},{"delaySeconds",s.delaySeconds},{"bufferSeconds",s.bufferSeconds},
        {"visualizerStatus",s.visualizerStatus},{"error",s.error},{"recordings",engine.recordings().size()},
        {"history",store.history().size()},{"at",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
}
class ClosePolicy : public QObject {
public:
    LibraryStore *store;
    QSystemTrayIcon *tray;
    ClosePolicy(LibraryStore *s,QSystemTrayIcon *t,QObject *parent):QObject(parent),store(s),tray(t){}
    bool eventFilter(QObject *object,QEvent *event) override {
        if(event->type()==QEvent::Close && tray->isVisible() && store->settings().value("closeToTray").toBool()) {
            if(auto *widget=qobject_cast<QWidget*>(object)) {widget->hide();event->ignore();return true;}
        }
        return false;
    }
};

void configureParser(QCommandLineParser &parser) {
    parser.setApplicationDescription(QStringLiteral("Mucke, Baby! — Internet radio\n"
        "Control a running app: find --name QUERY, find --group QUERY, play STATION_ID, current-title, stop, volume PERCENT, bookmark-current-title"));
    parser.addHelpOption();parser.addVersionOption();
    parser.addOption({"data-dir","Separate application data directory","directory"});
    parser.addOption({"recordings-dir","Recording directory (default: Music/MuckeBaby/Aufnahmen)","directory"});
    parser.addOption({"cache-dir","Separate cache directory","directory"});
    parser.addOption({"no-autoplay","Suppress saved startup playback"});
    parser.addOption({"no-window","Run without showing a window"});
    parser.addOption({"screenshots","Render synthetic theme screenshots","directory"});
    parser.addOption({"quit-after","Quit after the given number of milliseconds","milliseconds"});
    parser.addOption({"state-file","Write bounded diagnostic state snapshots to this file","file"});
    parser.addOption({"event-log","Write bounded diagnostic state transitions to this file","file"});
    parser.addOption({"play","Play a saved station ID or HTTP(S) stream URL","station"});
    parser.addOption({"stop","Stop an already running instance"});
    parser.addOption({"pause","Pause or resume an already running instance"});
    parser.addOption({"status","Print JSON status of an already running instance"});
    parser.addOption({"volume","Set volume, from 0 to 100","percent"});
    parser.addOption({"recording","Explicitly enable or disable stream recording","on|off"});
}

bool readCommand(const QCommandLineParser &parser, QJsonObject &command, int &duration) {
    if(parser.isSet("play")) command.insert("play",parser.value("play"));
    if(parser.isSet("stop")) command.insert("stop",true);
    if(parser.isSet("pause")) command.insert("pause",true);
    if(parser.isSet("volume")) {bool ok=false;int value=parser.value("volume").toInt(&ok);if(!ok||value<0||value>100){std::fprintf(stderr,"Volume must be 0..100\n");return false;}command.insert("volume",value);}
    if(parser.isSet("recording")) {const auto value=parser.value("recording");if(value!="on"&&value!="off"){std::fprintf(stderr,"Recording must be on or off\n");return false;}command.insert("recording",value=="on");}
    if(parser.isSet("status")) command.insert("status",true);
    if (parser.isSet("quit-after")) {
        bool ok = false;
        duration = parser.value("quit-after").toInt(&ok);
        if (!ok || duration < 1 || duration > 86400000) return false;
    }
    return true;
}

// Nur ein fehlender Empfänger erlaubt dem regulären Aufruf einen eigenen Start.
int forwardCommand(const QCommandLineParser &parser, const QString &dataDir, const QJsonObject &command) {
    const auto forwarded = command.isEmpty() ? QJsonObject{{"raise", true}} : command;
    const auto response = sendControlRequest(dataDir, QJsonDocument(forwarded).toJson(QJsonDocument::Compact) + '\n', 350);
    if (response.connected) {
        if (response.bytes.isEmpty() || QJsonDocument::fromJson(response.bytes).object().contains("controlError")) return 1;
        return parser.isSet("status") ? writeCLIOutput(response.bytes, 0) : 0;
    }
    if(parser.isSet("status")||parser.isSet("stop")||parser.isSet("pause")){std::fprintf(stderr,"No running MuckeBaby instance\n");return 1;}
    return -1;
}
}
int main(int argc,char **argv) {
#ifdef Q_OS_WIN
    if (argc > 1 && std::strcmp(argv[1], windowsUpdateRestartArgument) == 0) {
        QCoreApplication app(argc, argv);
        std::vector<std::wstring> arguments;
        const auto values = app.arguments().mid(2);
        for (const auto &value : values) arguments.push_back(value.toStdWString());
        return runWindowsUpdateRestart(arguments);
    }
#endif
    if (argc > 1 && argv[1][0] != '-') return runCLI(argc, argv);
    const bool version = argc == 2 && (std::strcmp(argv[1], "-v") == 0 || std::strcmp(argv[1], "--version") == 0);
    if (argc == 2 && (version || std::strcmp(argv[1], "-h") == 0 || std::strcmp(argv[1], "--help") == 0 ||
                      std::strcmp(argv[1], "--help-all") == 0)) {
#ifndef Q_OS_WIN
        std::signal(SIGPIPE, SIG_IGN);
#endif
        QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationName(QStringLiteral("MuckeBaby"));
        QCoreApplication::setApplicationVersion(QStringLiteral(MUCKE_VERSION));
        if (version) return writeCLIOutput(QByteArrayLiteral("MuckeBaby " MUCKE_VERSION "\n"), 0);
        QCommandLineParser parser;
        configureParser(parser);
        return writeCLIOutput(parser.helpText().toLocal8Bit(), 0);
    }
#ifdef Q_OS_WIN
    const bool validate = argc > 1 && std::strcmp(argv[1], "--mucke-validate-start") == 0;
    if (validate || (argc > 1 && std::strcmp(argv[1], "--mucke-ipc-only") == 0)) {
        QCoreApplication app(argc, argv);
        QCommandLineParser parser;
        configureParser(parser);
        auto args = app.arguments();
        args.removeAt(1);
        QJsonObject command;
        int duration = 0;
        if (!parser.parse(args)) return 2;
        if (parser.isSet("version")) return writeCLIOutput(QByteArrayLiteral("MuckeBaby " MUCKE_VERSION "\n"), 0);
        if (parser.isSet("help") || parser.isSet("help-all")) return writeCLIOutput(parser.helpText().toLocal8Bit(), 0);
        if (!readCommand(parser, command, duration)) return 2;
        if (validate) return 0;
        const auto directory = parser.isSet("data-dir")
            ? QDir::cleanPath(QFileInfo(parser.value("data-dir")).absoluteFilePath()) : controlDataDirectory();
        const int result = forwardCommand(parser, directory, command);
        return result < 0 ? 1 : result;
    }
    // Ein zweiter Aufruf des Starters darf während eines Versionswechsels
    // keine weitere, unbeaufsichtigte Instanz starten.
    if (argc == 2 && std::strcmp(argv[1], "--mucke-raise-existing") == 0) {
        QCoreApplication app(argc, argv);
        const auto result = sendControlRequest(controlDataDirectory(), QByteArrayLiteral("{\"raise\":true}\n"), 350);
        return result.connected && !result.bytes.isEmpty() ? 0 : 1;
    }
#endif
    QApplication app(argc,argv);
    QCoreApplication::setApplicationName(QStringLiteral("MuckeBaby"));
    QCoreApplication::setOrganizationName(QStringLiteral("MuckeBaby"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("de.danielmuller"));
    QCoreApplication::setApplicationVersion(QStringLiteral(MUCKE_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("de.danielmuller.muckebaby"));
    QApplication::setApplicationDisplayName(QStringLiteral("Mucke, Baby!"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    qRegisterMetaType<Station>();qRegisterMetaType<QVector<Station>>();qRegisterMetaType<Track>();qRegisterMetaType<PlaybackSnapshot>();
    QCommandLineParser parser;
    configureParser(parser);
    parser.process(app);
    QJsonObject command;
    int duration = 0;
    if (!readCommand(parser, command, duration)) return 2;
    const bool hidden=parser.isSet("no-window");
    // Referenzbilder dürfen keine vorhandenen Profile laden oder verändern.
    std::unique_ptr<QTemporaryDir> shots;
    if (parser.isSet("screenshots")) {
        shots = std::make_unique<QTemporaryDir>();
        if (!shots->isValid()) return 1;
    }
    const auto directory = [&](const QString &option, const QString &fallback) {
        if (shots) return shots->filePath(option);
        return QDir::cleanPath(parser.isSet(option) ? QFileInfo(parser.value(option)).absoluteFilePath() : fallback);
    };
    const QString dataDir = directory("data-dir", controlDataDirectory());
    if (const auto result = forwardCommand(parser, dataDir, command); result >= 0) return result;
    const QString cacheDir = directory("cache-dir", QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/MuckeBaby");
    QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (music.isEmpty()) music = QDir::homePath() + "/Music";
    const QString recordingsDir = directory("recordings-dir", music + "/MuckeBaby/Aufnahmen");
    if(!QDir().mkpath(dataDir)||!QDir().mkpath(cacheDir)) {std::fprintf(stderr,"Cannot create application directories\n");return 1;}
    if (shots && parser.isSet("data-dir")) {
        // Aus einer expliziten Referenzvorlage nur Sprache und Zoom übernehmen.
        QFile source(QDir(parser.value("data-dir")).filePath("settings.json"));
        if (source.open(QIODevice::ReadOnly) && source.size() <= 65536) {
            const auto settings = QJsonDocument::fromJson(source.read(65536)).object();
            QFile target(QDir(dataDir).filePath("settings.json"));
            const QJsonObject values{{"language", settings.value("language").toString()},
                                     {"uiZoom", settings.value("uiZoom").toInt()}, {"updateChecks", false}};
            const auto bytes = QJsonDocument(values).toJson();
            if (!target.open(QIODevice::WriteOnly) || target.write(bytes) != bytes.size()) return 1;
        }
    }
#ifdef Q_OS_WIN
    // Ein Taskleisten-Pin kann direkt auf die versionierte EXE zeigen.
    // Auch dieser Start muss die Installationssperre des Starters erben.
    const bool launched = qgetenv("MUCKE_WINDOWS_LAUNCH_LEASE") == "1";
    qunsetenv("MUCKE_WINDOWS_LAUNCH_LEASE");
    QDir package(QCoreApplication::applicationDirPath());
    if (!launched && package.cdUp() && package.dirName().compare("versions", Qt::CaseInsensitive) == 0 &&
        package.cdUp() && package.exists("mucke-install.state")) {
        const auto launcher = package.filePath("MuckeBabyLauncher.exe");
        if (shots) return QProcess::execute(launcher, app.arguments().mid(1));
        return QProcess::startDetached(launcher, app.arguments().mid(1)) ? 0 : 1;
    }
#endif
    QLockFile instanceLock(dataDir+QStringLiteral("/.instance.lock"));
    instanceLock.setStaleLockTime(0);
    if(!instanceLock.tryLock(0)){std::fprintf(stderr,"Application data are already in use\n");return 1;}
    LibraryStore store(dataDir);
    QObject::connect(&store,&LibraryStore::error,&app,[](const QString &message){std::fprintf(stderr,"Data: %s\n",qPrintable(message));});
    [[maybe_unused]] const bool libraryLoaded = store.load();
    const auto language=store.settings().value("language").toString();
    if(language=="de")QLocale::setDefault(QLocale(QLocale::German));
    else if(language=="en")QLocale::setDefault(QLocale(QLocale::English));
    QTranslator qtTranslator;
    if (qtTranslator.load(QLocale(), QStringLiteral("qtbase"), QStringLiteral("_"), QLibraryInfo::path(QLibraryInfo::TranslationsPath))) app.installTranslator(&qtTranslator);
    store.saveSettings({{"recordingsDirectory",recordingsDir}});
    CatalogService catalog(cacheDir+QStringLiteral("/catalog"));
    MediaEngine engine(recordingsDir,cacheDir);
    QObject::connect(&engine,&MediaEngine::receivedTrack,&store,&LibraryStore::receiveTrack);
    QObject::connect(&engine,&MediaEngine::receptionEnded,&store,&LibraryStore::endReception);
    QObject::connect(&engine,&MediaEngine::error,&app,[](const QString &message){std::fprintf(stderr,"Media: %s\n",qPrintable(message));});
    std::unique_ptr<MainWindow> window;
    if(!hidden) window=std::make_unique<MainWindow>(&store,&catalog,&engine);
#ifdef Q_OS_WIN
    if (window) {
        std::vector<std::wstring> restartArguments;
        if (parser.isSet("data-dir")) restartArguments.push_back((QStringLiteral("--data-dir=") + dataDir).toStdWString());
        if (parser.isSet("recordings-dir"))
            restartArguments.push_back((QStringLiteral("--recordings-dir=") + recordingsDir).toStdWString());
        if (parser.isSet("cache-dir")) restartArguments.push_back((QStringLiteral("--cache-dir=") + cacheDir).toStdWString());
        if (parser.isSet("no-autoplay")) restartArguments.emplace_back(L"--no-autoplay");
        window->setWindowsUpdateRestart([arguments = std::move(restartArguments)] {
            return scheduleWindowsUpdateRestart(arguments);
        });
    }
    using MediaBridge = WindowsMediaBridge;
#else
    SleepMonitor sleepMonitor(&engine, &app);
    using MediaBridge = MprisBridge;
#endif
    MediaBridge mediaControls(&engine, &store, window.get());
    QSystemTrayIcon tray(QIcon(QStringLiteral(":/icon.png")));
    QMenu trayMenu;
    auto *showAction=trayMenu.addAction(germanOrEnglish("Mucke, Baby! öffnen","Open Mucke, Baby!"));
    QObject::connect(showAction,&QAction::triggered,&app,[&]{if(window){window->showNormal();window->raise();window->activateWindow();}});
    trayMenu.addSeparator();
    QObject::connect(trayMenu.addAction(germanOrEnglish("Wiedergabe / Pause","Play / Pause")),&QAction::triggered,&mediaControls,&MediaBridge::playPause);
    QObject::connect(trayMenu.addAction(germanOrEnglish("Stoppen","Stop")),&QAction::triggered,&engine,&MediaEngine::stop);
    trayMenu.addSeparator();
    QObject::connect(trayMenu.addAction(germanOrEnglish("Beenden","Quit")),&QAction::triggered,&app,&QApplication::quit);
    tray.setContextMenu(&trayMenu);tray.setToolTip(QStringLiteral("Mucke, Baby!"));
    QObject::connect(&tray,&QSystemTrayIcon::activated,&app,[&](QSystemTrayIcon::ActivationReason why){if(why==QSystemTrayIcon::Trigger&&window){window->showNormal();window->raise();}});
    ClosePolicy closePolicy(&store,&tray,&app);if(window)window->installEventFilter(&closePolicy);
    QByteArray appliedAudio;
    auto applySettings=[&]{
        const auto settings=store.settings();
        const bool useTray=!hidden&&QSystemTrayIcon::isSystemTrayAvailable()&&(settings.value("showTrayIcon").toBool()||settings.value("closeToTray").toBool());
        tray.setVisible(useTray);app.setQuitOnLastWindowClosed(!hidden&&!useTray);
        QJsonObject audio;
        for(const auto &key:{"volume","equalizerEnabled","equalizerBands","equalizerPreamp","stationGains","recordingEnabled","timeshiftEnabled"})audio.insert(key,settings.value(key));
        const auto bytes=QJsonDocument(audio).toJson(QJsonDocument::Compact);
        if(bytes==appliedAudio)return;
        appliedAudio=bytes;
        engine.setVolume(settings.value("volume").toInt(70));
        engine.setRecordingEnabled(settings.value("recordingEnabled").toBool(false));
        engine.setTimeshiftEnabled(settings.value("timeshiftEnabled").toBool(false));
        QVector<double> bands;for(const auto &value:settings.value("equalizerBands").toArray())bands.append(value.toDouble());
        if(bands.size()!=10)bands=QVector<double>(10,0.0);
        engine.setEqualizer(settings.value("equalizerEnabled").toBool(),bands,settings.value("equalizerPreamp").toDouble());
        const auto gains=settings.value("stationGains").toObject();
        for(auto it=gains.begin();it!=gains.end();++it)engine.setStationGain(it.key(),it.value().toDouble());
    };
    QObject::connect(&store,&LibraryStore::settingsChanged,&app,applySettings);
    applySettings();
    QTimer settingsTimer;settingsTimer.setSingleShot(true);settingsTimer.setInterval(350);
    auto currentSettingsPatch=[&]{
        const auto settings=store.settings();
        const auto state=engine.snapshot();
        QJsonObject patch;
        if(state.volume!=settings.value("volume").toInt(70))patch.insert("volume",state.volume);
        if(state.recordRequested!=settings.value("recordingEnabled").toBool())patch.insert("recordingEnabled",state.recordRequested);
        if(!state.stationID.isEmpty()&&state.stationID!=settings.value("lastStationID").toString())patch.insert("lastStationID",state.stationID);
        return patch;
    };
    auto flushSettings=[&]{const auto patch=currentSettingsPatch();if(!patch.isEmpty())store.saveSettings(patch);};
    QObject::connect(&settingsTimer,&QTimer::timeout,&app,flushSettings);
    auto writeState=[&]{
        if(!parser.isSet("state-file"))return;
        QSaveFile target(parser.value("state-file"));
        const auto bytes=QJsonDocument(statusObject(engine,store)).toJson(QJsonDocument::Compact);
        if(target.open(QIODevice::WriteOnly)&&target.write(bytes)==bytes.size())target.commit();
    };
    QString lastTransition;
    QObject::connect(&engine,&MediaEngine::snapshotChanged,&app,[&](const PlaybackSnapshot &s){
        if(currentSettingsPatch().isEmpty())settingsTimer.stop();
        else if(!settingsTimer.isActive())settingsTimer.start();
        tray.setToolTip((s.stationName+QStringLiteral("\n")+s.heardTrack.raw).left(512));
        writeState();
        const QString transition=stateName(s.state)+s.stationID+s.heardTrack.raw+QString::number(s.recordActive);
        if(parser.isSet("event-log")&&transition!=lastTransition){QFile log(parser.value("event-log"));if(log.size()<256*1024&&log.open(QIODevice::Append))log.write(QJsonDocument(statusObject(engine,store)).toJson(QJsonDocument::Compact)+'\n');}
        lastTransition=transition;
    });
    QObject::connect(&engine,&MediaEngine::recordingsChanged,&app,writeState);
    bool closing = false;
    auto shutdown = [&] {
        if (closing) return;
        closing = true;
        settingsTimer.stop();
        flushSettings();
        catalog.cancel();
        engine.shutdown();
        store.endReception(QDateTime::currentDateTimeUtc());
        writeState();
    };
    QObject::connect(&app, &QApplication::aboutToQuit, &app, shutdown);
#ifdef Q_OS_WIN
    WindowsSessionMonitor session([&](bool asleep) { engine.prepareForSleep(asleep); }, shutdown);
#endif
    auto execute=[&](const QJsonObject &request){
        if(request.value("stop").toBool())engine.stop();
        if(request.value("pause").toBool())engine.togglePause();
        if(request.contains("volume"))engine.setVolume(std::clamp(request.value("volume").toInt(),0,100));
        if(request.contains("recording"))engine.setRecordingEnabled(request.value("recording").toBool());
        if(request.contains("play")){
            const auto name=request.value("play").toString();auto station=store.station(name);
            if(station.id.isEmpty()&&validStreamURL(name))station=Station{newID(),QUrl(name).host(),name,QString(),true,false};
            if(!station.id.isEmpty()&&station.enabled)engine.play(station);
        }
        if(request.value("raise").toBool()&&window){window->showNormal();window->raise();window->activateWindow();}
    };
#ifdef Q_OS_WIN
    WindowsControlServer server;
    if (!server.listen(dataDir, [&](const QJsonObject &request, WindowsControlServer::Reply reply) {
        if (request.contains("cli")) {
            executeCLI(request, store, engine, std::move(reply));
            return;
        }
        // Im normalen Profil sind Start und Mitschnitt nur über die UI
        // oder die enger geprüften CLI-Aktionen erreichbar.
        if (!parser.isSet("data-dir") && (request.contains("recording") || request.contains("play"))) {
            reply({{"controlError", true}});
            return;
        }
        execute(request);
        reply(statusObject(engine, store));
    })) {
        std::fprintf(stderr, "Cannot create local control pipe\n");
        return 1;
    }
#else
    const QString serverName = controlSocketName(dataDir);
    QLocalServer server;server.setSocketOptions(QLocalServer::UserAccessOption);QLocalServer::removeServer(serverName);
    if(!server.listen(serverName)){std::fprintf(stderr,"Cannot create local control socket\n");return 1;}
    QObject::connect(&server,&QLocalServer::newConnection,&app,[&]{
        while(auto *socket=server.nextPendingConnection()){
            socket->setReadBufferSize(cliRequestLimit + 1);
            auto buffer=std::make_shared<QByteArray>();
            auto read=[&,socket,buffer]{
                buffer->append(socket->readAll());
                if(buffer->size() > cliRequestLimit){socket->disconnectFromServer();return;}
                if(!buffer->contains('\n'))return;
                const auto document=QJsonDocument::fromJson(buffer->left(buffer->indexOf('\n')));
                const auto request = document.object();
                const bool cli = request.contains("cli");
                auto reply = [socket = QPointer<QLocalSocket>(socket), cli](QJsonObject response) {
                    if (!socket || socket->state() != QLocalSocket::ConnectedState) return;
                    if (cli) response.insert("cli", 1);
                    auto bytes = QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n';
                    if (cli && bytes.size() > cliReplyLimit) bytes = "{\"cli\":1,\"error\":\"result_too_large\"}\n";
                    socket->write(bytes);
                    socket->flush();
                    socket->disconnectFromServer();
                };
                if (cli) {
                    QObject::disconnect(socket, &QLocalSocket::readyRead, &app, nullptr);
                    executeCLI(request, store, engine, std::move(reply));
                } else {
                    if(document.isObject())execute(request);
                    reply(statusObject(engine,store));
                }
            };
            QObject::connect(socket,&QLocalSocket::readyRead,&app,read);
            QObject::connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
            QTimer::singleShot(5000,socket,[socket]{socket->disconnectFromServer();});
            read();
        }
    });
#endif
    if(window){window->show();if(!store.lastError().isEmpty())QTimer::singleShot(0,window.get(),[&]{QMessageBox::warning(window.get(),germanOrEnglish("Daten geschützt","Protected data"),store.lastError());});}
#ifdef Q_OS_WIN
    if (!parser.isSet("screenshots") && qEnvironmentVariableIsSet("MUCKE_WINDOWS_STARTUP_EVENT")) {
        // Ein Hinweis auf erfolgreich wiederhergestellte Daten ist kein
        // Startfehler. Erst den Store, die Pipe und den echten Player abwarten.
        engine.checkStartup([&](bool ready) {
            if (closing) return;
            if (libraryLoaded && ready) signalWindowsUpdateReady();
            else app.exit(1);
        });
    }
#endif
    if(parser.isSet("screenshots")){
        if(hidden||!window){std::fprintf(stderr,"Screenshots require a window\n");return 2;}
        QTimer::singleShot(100,window.get(),[&]{QApplication::exit(window->captureScreenshots(parser.value("screenshots")) ? 0 : 1);});
    }else if(!command.isEmpty())QTimer::singleShot(0,&app,[&]{execute(command);});
    else if(!parser.isSet("no-autoplay")){
        const auto settings=store.settings();const auto mode=settings.value("autostart").toString("none");
        const auto target=store.station(settings.value(mode=="selected"?"selectedStationID":"lastStationID").toString());
        if(mode!="none"&&!target.id.isEmpty()&&target.enabled)QTimer::singleShot(0,&app,[&,target]{engine.play(target);});
    }
    if (duration) QTimer::singleShot(duration, &app, &QApplication::quit);
    writeState();
    return app.exec();
}
