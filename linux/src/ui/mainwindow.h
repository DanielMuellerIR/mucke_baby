#pragma once
#include <QMainWindow>
#include <functional>
#include <memory>
namespace Mucke {
class LibraryStore;
class CatalogService;
class MediaEngine;
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(LibraryStore*, CatalogService*, MediaEngine*, QWidget *parent = nullptr);
    ~MainWindow() override;
    void showMiniPlayer();
    void showVisualizer();
    void applyTheme(QString id);
    bool captureScreenshots(QString directory);
#ifdef Q_OS_WIN
    void setWindowsUpdateRestart(std::function<bool()> restart);
#endif
private:
    class Impl;
    std::unique_ptr<Impl> d;
};
}
