#pragma once

#include "../storage/ntfsfiles.h"
#include "tooljob.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <atomic>
#include <QUuid>

namespace Mucke::WindowsFile {
// Die Werkzeuge starten im Paket. Weder Arbeitsverzeichnis noch PATH können
// den Decoder austauschen. Die Eingabe bleibt über die gesamte Laufzeit gesperrt.
inline QString tool(const QString &name) {
    return QDir(QCoreApplication::applicationDirPath()).filePath(name + ".exe");
}
inline QString revision(const Ntfs::FileStamp &s) {
    if (!s) return {};
    QByteArray bytes = QByteArray::number(qulonglong(s.id.VolumeSerialNumber)) + ':';
    bytes.append(reinterpret_cast<const char *>(s.id.FileId.Identifier), sizeof(s.id.FileId.Identifier));
    bytes += ':' + QByteArray::number(qlonglong(s.size)) + ':' + QByteArray::number(qlonglong(s.modified))
           + ':' + QByteArray::number(qlonglong(s.changed));
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
struct Source {
    Ntfs::Directory directory;
    Ntfs::Handle file;
    QString input, rev;
    qint64 size = 0;
    bool unchanged() const { return file && !rev.isEmpty() && revision(Ntfs::stamp(file.get())) == rev; }
    bool open(const QString &root, const QString &name) {
        directory = Ntfs::Directory::open(root.toStdWString());
        file = directory.openRead(name.toStdWString());
        if (!file) return false;
        const auto info = Ntfs::stamp(file.get());
        if (!info || info.size <= 0) return false;
        input = QString::fromStdWString(directory.childPath(name.toStdWString()));
        rev = revision(info);
        size = info.size;
        return true;
    }
};
// Kopieren und Veröffentlichen bleiben getrennt. Auch ein konkurrierender
// Speichervorgang kann dadurch keine bestehende Datei ersetzen.
inline QString publishCopy(const QString &source, const Ntfs::Directory &target, const QString &name,
                           const std::atomic_bool *cancel = nullptr) {
    const QFileInfo path(source);
    Source held;
    if (!target || !Ntfs::validName(name.toStdWString()) || !held.open(path.absolutePath(), path.fileName()))
        return {};
    const auto temp = QUuid::createUuid().toString(QUuid::WithoutBraces) + ".part";
    auto file = target.openFile(temp.toStdWString(), GENERIC_WRITE | GENERIC_READ | DELETE, 0, CREATE_NEW);
    if (!file) return {};
    struct Cleanup {
        HANDLE handle;
        ~Cleanup() { if (handle) Ntfs::remove(handle); }
    } cleanup{file.get()};
    QByteArray data(256 * 1024, Qt::Uninitialized);
    for (qint64 left = held.size; left > 0;) {
        if (cancel && cancel->load()) return {};
        const auto count = size_t(qMin<qint64>(left, data.size()));
        if (!Ntfs::readAll(held.file.get(), data.data(), count) || !Ntfs::writeAll(file.get(), data.constData(), count))
            return {};
        left -= count;
    }
    if (!held.unchanged() || !FlushFileBuffers(file.get())) return {};
    const int dot = name.lastIndexOf('.');
    for (int n = 1; n <= (cancel ? 100000 : 1); ++n) {
        if (cancel && cancel->load()) return {};
        const QString candidate = n == 1 ? name : name.left(dot) + QString(" (%1)").arg(n) + name.mid(dot);
        if (Ntfs::publish(file.get(), target, candidate.toStdWString())) {
            cleanup.handle = nullptr;
            return QDir::fromNativeSeparators(QString::fromStdWString(target.childPath(candidate.toStdWString())));
        }
        const auto error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) break;
    }
    return {};
}
}
