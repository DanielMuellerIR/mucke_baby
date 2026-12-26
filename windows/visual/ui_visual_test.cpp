#include "../../linux/src/data/catalogservice.h"
#include "../../linux/src/data/librarystore.h"
#include "../../linux/src/media/mediaengine.h"
#include "../../linux/src/ui/mainwindow.h"
#include <QAccessible>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <QtWidgets>
#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

using namespace Mucke;

class VisualTest final : public QObject {
    Q_OBJECT

private slots:
#ifdef Q_OS_WIN
    void nativeTitleBars() {
        if (QGuiApplication::platformName() != "windows") QSKIP("Windows-Desktop erforderlich");
        HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
        QVERIFY(SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0));
        if (contrast.dwFlags & HCF_HIGHCONTRASTON) QSKIP("Systemkontrast hat Vorrang");

        QTemporaryDir directory;
        LibraryStore store(directory.filePath("data"));
        QVERIFY(store.load());
        CatalogService catalog(directory.filePath("cache"));
        MediaEngine media(directory.filePath("recordings"), directory.filePath("cache"));
        MainWindow window(&store, &catalog, &media);
        window.show();
        window.showMiniPlayer();
        auto *mini = window.findChild<QDialog *>("miniPlayer");
        QVERIFY(mini);
        // Windows lässt den Modus der nativen Fensterknöpfe auslesen.
        // Die beiden Farbwerte selbst unterstützt DwmGetWindowAttribute nicht.
        const auto check = [](QWidget *widget, BOOL expected) {
            const auto hwnd = reinterpret_cast<HWND>(widget->winId());
            BOOL dark = FALSE;
            QCOMPARE(DwmGetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark)), S_OK);
            QCOMPARE(dark, expected);
        };
        QApplication::processEvents();
        check(&window, TRUE);
        check(mini, TRUE);
        window.applyTheme("danish");
        check(&window, FALSE);
        check(mini, FALSE);
        window.applyTheme("midi");
        check(&window, TRUE);
        check(mini, TRUE);
        media.shutdown();
    }
#endif
    void quickSelection() {
        QTemporaryDir directory;
        LibraryStore store(directory.filePath("data"));
        QVERIFY(store.load());
        for (const auto &station : store.stations())
            QVERIFY(store.removeStation(station.id));
        const Station jazz{newID(), "Jazz Café & Blues", "http://127.0.0.1:1/saved-jazz", {}, true, true};
        const Station pop{newID(), "Pop", "http://127.0.0.1:1/pop", {}, true, false};
        const Station disabled{newID(), "Jazz inactive", "http://127.0.0.1:1/inactive", {}, false, true};
        for (const auto &station : {jazz, pop, disabled})
            QVERIFY(store.saveStation(station));
        QVERIFY(store.saveGroup({newID(), "Jazz", {jazz.id}}));
        QVERIFY(store.saveSettings({{"language", "en"},
                                    {"quickSlots", QJsonArray{jazz.id, disabled.id, QJsonValue::Null,
                                                               QJsonValue::Null, QJsonValue::Null}}}));
        CatalogService catalog(directory.filePath("cache"));
        MediaEngine media(directory.filePath("recordings"), directory.filePath("cache"));
        MainWindow window(&store, &catalog, &media);
        window.show();
        auto *open = window.findChild<QAction *>("quickStationAction");
        QVERIFY(open);
        QCOMPARE(open->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_K));
        auto *slot1 = window.findChild<QAction *>("stationQuickSlot1");
        auto *slot2 = window.findChild<QAction *>("stationQuickSlot2");
        QVERIFY(slot1 && slot1->isEnabled());
        QVERIFY(slot2 && !slot2->isEnabled());
        auto *quickButton = window.findChild<QPushButton *>("quickStationOpen");
        QVERIFY(quickButton);
        auto *quickInterface = QAccessible::queryAccessibleInterface(quickButton);
        QVERIFY(quickInterface);
        QVERIFY(!quickInterface->text(QAccessible::Name).isEmpty());
        QVERIFY(quickInterface->actionInterface());
        QVERIFY(quickInterface->actionInterface()->actionNames().contains(QAccessibleActionInterface::pressAction()));

        QObject timeout;
        QTimer::singleShot(3000, &timeout, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        bool completed = false;
        QTimer::singleShot(0, &timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *query = dialog->findChild<QLineEdit *>("quickStationSearch");
            auto *scope = dialog->findChild<QComboBox *>("quickStationScope");
            auto *list = dialog->findChild<QListWidget *>("quickStationList");
            auto *play = dialog->findChild<QPushButton *>("quickStationPlay");
            QVERIFY(query && scope && list && play);
            QCOMPARE(dialog->focusWidget(), query);
            QCOMPARE(list->count(), 2);
            query->setText(QString::fromUtf8("ＣＡＦＥ saved-jazz"));
            QCOMPARE(list->count(), 1);
            QCOMPARE(list->currentItem()->text(), jazz.name);
            scope->setCurrentIndex(2);
            QCOMPARE(list->count(), 0);
            QVERIFY(!play->isEnabled());
            query->clear();
            QCOMPARE(list->count(), 1);
            QCOMPARE(list->currentItem()->text(), pop.name);
            scope->setCurrentIndex(1);
            QCOMPARE(list->count(), 1);
            QCOMPARE(list->currentItem()->text(), jazz.name);
            scope->setCurrentIndex(3);
            QCOMPARE(list->count(), 1);
            QTest::keyClick(query, Qt::Key_Escape);
            completed = true;
        });
        quickButton->click();
        QVERIFY(completed);
        QCOMPARE(media.snapshot().state, PlaybackState::Stopped);
        QTimer::singleShot(0, &timeout, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *query = dialog->findChild<QLineEdit *>("quickStationSearch");
            QVERIFY(query);
            query->setText("pop");
            QTest::keyClick(query, Qt::Key_Return);
        });
        open->trigger();
        QTRY_COMPARE(media.snapshot().stationID, pop.id);
        media.shutdown();
    }

    void zoomAndGeometry() {
        QTemporaryDir directory;
        CatalogService catalog(directory.filePath("cache"));
        MediaEngine media(directory.filePath("recordings"), directory.filePath("cache"));
        {
            LibraryStore store(directory.filePath("data"));
            QVERIFY(store.load());
            QVERIFY(store.saveStation({newID(), "Example radio with a long station name",
                                       "http://127.0.0.1:1/fixture", {}, true, false}));
            QCOMPARE(store.settings()["uiZoom"].toInt(), 0);
            MainWindow window(&store, &catalog, &media);
            window.show();
            window.resize(780, 420);
            auto *in = window.findChild<QAction *>("zoomIn");
            auto *out = window.findChild<QAction *>("zoomOut");
            auto *reset = window.findChild<QAction *>("zoomReset");
            auto *search = window.findChild<QLineEdit *>("stationSearch");
            auto *stations = window.findChild<QTableView *>("stations");
            auto *stage = window.findChild<QWidget *>("mainVisualizer");
            QVERIFY(in && out && reset && search && stations && stage);
            window.ensurePolished();
            const auto fontSize = search->font().pixelSize();
            const auto rowHeight = stations->rowHeight(0);
            for (int step = 0; step < 5; ++step)
                in->trigger();
            QVERIFY(!in->isEnabled());
            QVERIFY(reset->isEnabled());
            QVERIFY(search->font().pixelSize() > fontSize);
            QVERIFY(stations->rowHeight(0) > rowHeight);
            QCOMPARE(store.settings()["uiZoom"].toInt(), 5);
            for (const auto *theme : {"schlicht", "acid", "retro", "fanzine", "stack", "danish", "midi"}) {
                window.applyTheme(theme);
                for (const int width : {620, 779, 780, 940}) {
                    window.resize(width, 420);
                    QCoreApplication::processEvents();
                    QCOMPARE(window.width(), width);
                    QCOMPARE(window.height(), 420);
                    QCOMPARE(stage->isVisible(), width >= 780);
                    QCOMPARE(stage->width(), width < 780 ? 0 : 300);
                    for (const auto *name : {"consoleHeader", "stationPanel", "historyPanel", "consoleFooter"}) {
                        const auto *panel = window.findChild<QWidget *>(name);
                        QVERIFY(panel);
                        for (auto *control : panel->findChildren<QAbstractButton *>()) {
                            if (control->isVisible())
                                QVERIFY2(panel->rect().contains(QRect(control->mapTo(panel, QPoint()), control->size())),
                                         qPrintable(QString("%1 %2 %3 %4").arg(theme).arg(width).arg(name, control->objectName())));
                        }
                    }
                }
            }
        }
        LibraryStore reloaded(directory.filePath("data"));
        QVERIFY(reloaded.load());
        MainWindow window(&reloaded, &catalog, &media);
        auto *out = window.findChild<QAction *>("zoomOut");
        auto *reset = window.findChild<QAction *>("zoomReset");
        QVERIFY(out && reset && reset->isEnabled());
        for (int step = 0; step < 8; ++step)
            out->trigger();
        QCOMPARE(reloaded.settings()["uiZoom"].toInt(), -3);
        QVERIFY(!out->isEnabled());
        reset->trigger();
        QCOMPARE(reloaded.settings()["uiZoom"].toInt(), 0);
        QVERIFY(!reset->isEnabled());
        media.shutdown();
    }

    void screenshotMatrix() {
        QTemporaryDir directory;
        LibraryStore store(directory.filePath("data"));
        QVERIFY(store.load());
        QVERIFY(store.saveGroup({newID(), "Personal test text", {}}));
        CatalogService catalog(directory.filePath("cache"));
        MediaEngine media(directory.filePath("recordings"), directory.filePath("cache"));
        MainWindow window(&store, &catalog, &media);
        window.show();
        const auto previousSize = window.size();
        qputenv("MUCKE_SHOT_MATRIX", "1");
        qputenv("MUCKE_SHOT_EXTRA", "1");
        QVERIFY(window.captureScreenshots(directory.filePath("shots")));
        qunsetenv("MUCKE_SHOT_MATRIX");
        qunsetenv("MUCKE_SHOT_EXTRA");
        QCOMPARE(window.size(), previousSize);
        QFile file(directory.filePath("shots/manifest.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto images = QJsonDocument::fromJson(file.readAll()).object()["images"].toArray();
        QCOMPARE(images.size(), 64);
        QSet<QString> files;
        for (const auto &entry : images) {
            const auto image = entry.toObject();
            const auto filename = image["file"].toString();
            files.insert(filename);
            const auto bitmap = QImage(directory.filePath("shots/" + filename));
            QVERIFY(!bitmap.isNull());
            QCOMPARE(bitmap.width(), image["pixelWidth"].toInt());
            QCOMPARE(bitmap.height(), image["pixelHeight"].toInt());
            const auto view = image["view"].toString();
            if (view == "normal") {
                QCOMPARE(image["width"].toInt(), 940);
                QCOMPARE(image["height"].toInt(), 620);
                QCOMPARE(image["stageWidth"].toInt(), 300);
            } else if (view == "narrow") {
                QCOMPARE(image["width"].toInt(), 620);
                QCOMPARE(image["height"].toInt(), 420);
                QCOMPARE(image["stageWidth"].toInt(), 0);
            } else if (view == "mini") {
                QCOMPARE(image["width"].toInt(), 420);
                QCOMPARE(image["height"].toInt(), 240);
            } else if (view == "779" || view == "780" || view == "1920") {
                QCOMPARE(image["width"].toInt(), view.toInt());
                QCOMPARE(image["height"].toInt(), 420);
                QCOMPARE(image["stageWidth"].toInt(), view == "779" ? 0 : view == "780" ? 300 : 520);
            } else if (view == "history-hidden") {
                QVERIFY(!image["historyVisible"].toBool());
                QCOMPARE(image["historyWidth"].toInt(), 0);
                QCOMPARE(image["stationWidth"].toInt(), 479);
            }
        }
        QCOMPARE(files.size(), 64);
        media.shutdown();
    }
};

QTEST_MAIN(VisualTest)
#include "ui_visual_test.moc"
