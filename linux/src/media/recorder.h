#pragma once
#include "../types.h"
#include <QByteArray>
#include <QJsonArray>
#include <functional>
#include <memory>
#ifdef Q_OS_WIN
#include "../../../windows/storage/ntfsfiles.h"
#endif
#include <optional>
namespace Mucke::MediaPrivate {
class Recorder {
public:
    explicit Recorder(QString directory, std::function<QDateTime()> clock = {});
    ~Recorder();
    void initialize();
    QVector<Recording> list() const { return entries; }
    QString directory() const { return root; }
    QString status() const { return message; }
    bool active() const { return hasOpenFile() && activeIndex >= 0 && entries[activeIndex].bytes > 0; }
    bool needsFreshHeader() const { return headerRequired && (extension == "ogg" || extension == "flac"); }
    bool rolloverNeedsHeader() const { return rolloverHeaderPending; }
    QVector<RecordingBoundary> songBoundaries() const { return boundaries; }
    void beginSession(QString station, QString session);
    void setEnabled(bool);
    void audio(const QByteArray &);
    void title(const QString &);
    void title(const Track &);
    void finish();
    void checkDisk();
    bool remove(QString id);
    QString checkedPath(QString id) const;
#ifdef Q_OS_WIN
    // Das Handle hält die Quelle schreib- und löschgeschützt, solange sie gelesen wird.
    Ntfs::Handle openReadHandle(QString id, QString *path = nullptr) const;
#else
    // Der Aufrufer besitzt den zurückgegebenen Descriptor und muss ihn schließen.
    int openReadFD(QString id) const;
#endif
    std::function<void()> changed;
private:
    bool persist();
    bool startFile(bool partialStart = true);
    void appendBoundary(RecordingBoundary);
    RecordingBoundary boundary(const Track &, qint64 offset, bool captureStart, bool partialStart) const;
    QDateTime now() const;
    void fail(QString);
    struct IndexContents;
    bool load();
    bool decodeIndex(const QByteArray &, IndexContents &) const;
    bool hasOpenFile() const;
    bool storageReady() const;
    QString root, station, session, extension, message;
#ifdef Q_OS_WIN
    struct Storage;
    std::unique_ptr<Storage> storage;
    bool retryIndex = false;
#else
    int rootFD = -1, fileFD = -1;
#endif
    int activeIndex = -1;
    bool requested = false, initialAudio = true, headerRequired = false, indexReady = false;
    qint64 sinceDiskCheck = 0;
    QByteArray prefix;
    QVector<Recording> entries;
    QVector<RecordingBoundary> boundaries;
    Track currentTrack;
    bool firstTitle = true;
    bool rolloverHeaderPending = false;
    std::optional<RecordingBoundary> pendingCapture;
    std::function<QDateTime()> clock;
};
}
