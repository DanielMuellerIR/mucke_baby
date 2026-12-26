#include "../src/data/librarystore.h"
#include "data_fixture_p.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QDir>
#include <iostream>
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    const auto args = app.arguments();
    if(args.size()!=3)return 2;
    QTemporaryDir root;
    const auto data=root.filePath("library");QDir().mkpath(data);
    QFile file(data+"/library.json");
    if(!file.open(QIODevice::WriteOnly))return 3;
    const auto empty = QByteArray::fromStdString(Mucke::DataTest::emptyLibrary().dump());
    if (file.write(empty) != empty.size()) return 3;
    file.close();
    Mucke::LibraryStore store(data);
    QObject::connect(&store,&Mucke::LibraryStore::error,[](const QString &error){std::cerr<<error.toStdString()<<'\n';});
    if(!store.load())return 4;
    const auto preview=store.previewImport(args[1]);
    if(preview.isEmpty()||!store.applyImport(preview,{}))return 5;
    if(!store.exportLibrary(args[2]))return 6;
    return 0;
}
