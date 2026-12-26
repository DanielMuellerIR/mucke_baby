#include "ui/updatedialog.h"

#include <QDialog>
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
#include <QTest>
#include <QUuid>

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
        QCoreApplication::setApplicationName("MuckeBaby-update-fixture-"
                                              + QUuid::createUuid().toString(QUuid::Id128));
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
        QVERIFY(!QFileInfo::exists(applicationCacheRoot.absolutePath()));
    }

    void update() {
        QWidget window;
        Mucke::checkForUpdates(&window);
        auto *dialog = window.findChild<QDialog *>("updateDialog");
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        auto *install = dialog->findChild<QPushButton *>("installUpdate");
        auto *status = dialog->findChild<QLabel *>("updateStatus");
        auto *progress = dialog->findChild<QProgressBar *>();
        QVERIFY(install);
        QVERIFY(status);
        QVERIFY(progress);
        QVERIFY(!install->isEnabled());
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
            if (caseName == "later") {
                dialog->reject();
            } else {
                QTest::mouseClick(install, Qt::LeftButton);
                QTRY_VERIFY_WITH_TIMEOUT(progress->isHidden(), 15000);
                if (caseName == "valid") {
                    QVERIFY2(fixtureRoot.exists("mucke-setup-started"), qPrintable(status->text()));
                    QFile prepared(fixtureRoot.filePath("mucke-update-fixture"));
                    QVERIFY(prepared.open(QIODevice::ReadOnly));
                    QCOMPARE(readState(), prepared.readAll());
                    QVERIFY(status->text().contains("is prepared"));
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
        const QDir applicationCacheRoot = QFileInfo(cache).dir();
        if (applicationCacheRoot.dirName() == QCoreApplication::applicationName() && applicationCacheRoot.exists())
            QVERIFY(QDir(applicationCacheRoot).removeRecursively());
    }
};

QTEST_MAIN(UpdateDialogIntegration)
#include "updatedialog_integration.moc"
