#include "ui/updatedialog.h"

#include <QDialog>
#include <cstdlib>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QTest>

class UpdateDialogIntegration final : public QObject {
    Q_OBJECT

    QString cache;
    QString caseName;
    QDir fixtureRoot;
    QByteArray originalState;

    QByteArray readState() const {
        QFile state(fixtureRoot.filePath("mucke-install.state"));
        return state.open(QIODevice::ReadOnly) ? state.readAll() : QByteArray{};
    }

private slots:
    void initTestCase() {
        caseName = qEnvironmentVariable("MUCKE_FIXTURE_UPDATE_CASE");
        QVERIFY(!caseName.isEmpty());
        QVERIFY(fixtureRoot.cd(qEnvironmentVariable("MUCKE_FIXTURE_UPDATE_ROOT")));
        QVERIFY(fixtureRoot.exists("mucke-update-fixture"));
        originalState = readState();
        QVERIFY(!originalState.isEmpty());

        QLocale::setDefault(QLocale(QLocale::English));
        QCoreApplication::setOrganizationName({});
        const auto id = qEnvironmentVariable("MUCKE_FIXTURE_UPDATE_ID");
        QVERIFY(QRegularExpression(QStringLiteral("^[a-f0-9]{32}$")).match(id).hasMatch());
        QCoreApplication::setApplicationName(QStringLiteral("MuckeBaby-update-fixture-") + id);
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        QVERIFY2(QSslSocket::setActiveBackend("schannel"), "Qt Schannel is required");
        QVERIFY(QSslSocket::supportsSsl());
        auto tls = QSslConfiguration::defaultConfiguration();
        const auto roots = QSslCertificate::fromPath(qEnvironmentVariable("MUCKE_FIXTURE_UPDATE_CA"));
        QCOMPARE(roots.size(), 1);
        tls.setCaCertificates(caseName == "wrong-ca" ? QList<QSslCertificate>{} : roots);
        tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        QSslConfiguration::setDefaultConfiguration(tls);
        cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        const QDir applicationCacheRoot = QFileInfo(cache).dir();
        // Der Test räumt ausschließlich das für diesen Prozess generierte Verzeichnis auf.
        QCOMPARE(applicationCacheRoot.dirName(), QCoreApplication::applicationName());
        if (caseName == "cleanup-finished-setup" || caseName == "cleanup-download") {
            QVERIFY(applicationCacheRoot.exists());
            QVERIFY(!QDir(cache).entryList({"update-*"}, QDir::Dirs).isEmpty());
        } else {
            QVERIFY(!applicationCacheRoot.exists());
        }
    }

    void update() {
        QWidget window;
        bool restartAllowed = false;
        int restartRequests = 0;
        Mucke::checkForUpdates(&window, false, caseName == "valid" ? std::function<QString()>([&] {
            ++restartRequests;
            return restartAllowed ? QString{} : QStringLiteral("Wait for the export to finish.");
        }) : std::function<QString()>{});
        auto *dialog = window.findChild<QDialog *>("updateDialog");
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        auto *install = dialog->findChild<QPushButton *>("installUpdate");
        auto *restart = dialog->findChild<QPushButton *>("restartUpdate");
        auto *status = dialog->findChild<QLabel *>("updateStatus");
        auto *progress = dialog->findChild<QProgressBar *>();
        QVERIFY(install);
        QVERIFY(restart);
        QVERIFY(status);
        QVERIFY(progress);
        QVERIFY(!install->isEnabled());
        QVERIFY(restart->isHidden());
        if (caseName == "cleanup-finished-setup") {
            QVERIFY(fixtureRoot.exists("mucke-setup-started"));
            QTRY_VERIFY_WITH_TIMEOUT(progress->isHidden(), 10000);
            QCOMPARE(status->text(), QStringLiteral("An update is already prepared. Quit and reopen the app."));
            QVERIFY(QDir(cache).entryList({"update-*"}, QDir::Dirs).isEmpty());
            return;
        }
        QVERIFY(!fixtureRoot.exists("mucke-setup-started"));

        if (caseName == "wrong-ca" || caseName == "bad-signature") {
            QTRY_VERIFY_WITH_TIMEOUT(progress->isHidden(), 10000);
            QVERIFY(!install->isEnabled());
            QCOMPARE(status->text(), caseName == "wrong-ca" ? QStringLiteral("The update feed is unavailable.")
                : QStringLiteral("The update feed could not be verified."));
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(install->isEnabled(), 10000);
            auto *notes = dialog->findChild<QPlainTextEdit *>();
            QVERIFY(notes);
            QCOMPARE(notes->toPlainText(), QStringLiteral("Locally signed fixture"));
            QVERIFY(!fixtureRoot.exists("mucke-setup-started"));
            if (caseName == "cleanup-download") {
                QVERIFY(QDir(cache).entryList({"update-*"}, QDir::Dirs).isEmpty());
                return;
            }
            if (caseName == "later") {
                dialog->reject();
            } else {
                QTest::mouseClick(install, Qt::LeftButton);
                if (caseName == "abort-download") {
                    const auto entries = QDir(cache).entryList({"update-*"}, QDir::Dirs);
                    QCOMPARE(entries.size(), 1);
                    const QDir folder(QDir(cache).filePath(entries.first()));
                    QVERIFY(folder.exists("mucke-setup-cleanup"));
                    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(folder.filePath("MuckeBaby-Setup.exe")).size() > 0, 10000);
                    // Ohne Destruktoren abbrechen, wie bei einem Prozessabsturz.
                    std::_Exit(42);
                }
                if (caseName == "quit-during-setup") {
                    QTRY_VERIFY_WITH_TIMEOUT(fixtureRoot.exists("mucke-setup-armed"), 15000);
                    QVERIFY(!fixtureRoot.exists("mucke-setup-started"));
                    QCOMPARE(readState(), originalState);
                    // Der lokale Parent und der Dialog werden zerstört, das Hilfsprogramm wartet weiter.
                    return;
                }
                QTRY_VERIFY_WITH_TIMEOUT(progress->isHidden(), 15000);
                if (caseName == "valid") {
                    QVERIFY2(fixtureRoot.exists("mucke-setup-started"), qPrintable(status->text()));
                    QFile prepared(fixtureRoot.filePath("mucke-update-fixture"));
                    QVERIFY(prepared.open(QIODevice::ReadOnly));
                    QCOMPARE(readState(), prepared.readAll());
                    QVERIFY(status->text().contains("is prepared"));
                    QVERIFY(install->isHidden());
                    QVERIFY(restart->isVisible());
                    QCOMPARE(restartRequests, 0);
                    QTest::mouseClick(restart, Qt::LeftButton);
                    QCOMPARE(restartRequests, 1);
                    QCOMPARE(status->text(), QStringLiteral("Wait for the export to finish."));
                    QVERIFY(restart->isEnabled());
                    restartAllowed = true;
                    QTest::mouseClick(restart, Qt::LeftButton);
                    QCOMPARE(restartRequests, 2);
                    return;
                }
                QCOMPARE(caseName, QStringLiteral("tampered-package"));
                QCOMPARE(status->text(),
                    QStringLiteral("The update could not be prepared. The previous version remains available."));
            }
        }
        QVERIFY(!fixtureRoot.exists("mucke-setup-started"));
        QCOMPARE(readState(), originalState);
    }

    void cleanupTestCase() {
        if (caseName == "quit-during-setup") return;
        const QDir applicationCacheRoot = QFileInfo(cache).dir();
        if (applicationCacheRoot.dirName() == QCoreApplication::applicationName() && applicationCacheRoot.exists())
            QVERIFY(QDir(applicationCacheRoot).removeRecursively());
    }
};

QTEST_MAIN(UpdateDialogIntegration)
#include "updatedialog_integration.moc"
