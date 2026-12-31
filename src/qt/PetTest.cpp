#include <QTemporaryDir>
#include "PetController.h"
#include <QCoreApplication>
#include <QDebug>
#include <QImage>
#include <QMap>
#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    using namespace serialctl;
    QTemporaryDir root;
    CHECK(root.isValid());
    qputenv("SERIALCTL_PET_PACKS_DIR",root.path().toLocal8Bit());
    qt::PetController controller;
    CHECK(controller.characters().size() == 5);
    QMap<QString,int> sizes;
    for (auto file : {"","-actions","-cat","-red-cat","-lulu-v2","-whale-v2","-kitty-classic"}) {
        const auto path = QString(":/pets/ai-pet%1.png").arg(file);
        QImage atlas(path);
        CHECK(!atlas.isNull() && atlas.hasAlphaChannel() && atlas.width()%8 == 0);
        sizes.insert(path,atlas.height()/(atlas.width()/8)*8);
    }
    controller.configure(4,true,true,true,false,false);
    const auto start = controller.elapsed();
    auto opening = controller.sample(start,true,false);
    CHECK(opening["cell"].toInt()==32 && opening["atlas"].toString().endsWith("-red-cat.png"));
    CHECK(controller.sample(start+1201,true,false)["cell"].toInt()==39);
    CHECK(controller.sample(start+2001,true,false)["cell"].toInt()<4);
    int tested = 0;
    for (int character=0; character<5; ++character) {
        controller.configure(character,true,true,false,false,false);
        const auto count = controller.actions().size();
        for (int i=0; i<count; ++i) {
            controller.play(i);
            const auto at = controller.elapsed();
            ++tested;
            for (int t=0; t<8100; t+=40) {
                const auto frame = controller.sample(at+t,true,false);
                const int cell = frame["cell"].toInt();
                CHECK(cell >= 0 && cell < sizes.value(frame["atlas"].toString().mid(3)));
            }
        }
    }
    CHECK(tested == 54);
    qInfo() << "PASS embedded atlases, red cat opening and" << tested << "actions";
    const auto dir = root.filePath("red-scarf-cat");
    CHECK(QDir().mkdir(dir));
    QImage dot(16,16,QImage::Format_ARGB32);
    dot.fill(Qt::red);
    CHECK(dot.save(dir+"/a.png"));
    dot.fill(Qt::green);
    CHECK(dot.save(dir+"/b.png") && dot.save(root.filePath("outside.png")));
    QFile manifest(dir+"/serialctl-pet-assets.json");
    CHECK(manifest.open(QIODevice::WriteOnly));
    manifest.write(R"({"groundAnchor":[128,219],"actions":[
        {"id":"idle","frames":["a.png","b.png"],"frameMs":1},
        {"id":"gift","frames":["b.png","a.png"],"frameMs":100,"loop":false},
        {"id":"sleep","frames":["b.png","missing.png"]},
        {"id":"walk","frames":["../outside.png"]}
    ]})");
    manifest.close();
    qt::PetPacks pack;
    double anchor = 0;
    CHECK(pack.sample(4,"idle",0,anchor)==0 && anchor==219);
    CHECK(pack.sample(4,"idle",19,anchor)==0 && pack.sample(4,"idle",20,anchor)==1);
    CHECK(pack.sample(4,"idle",40,anchor)==0);
    CHECK(pack.sample(4,"gift",50,anchor)==2 && pack.sample(4,"gift",250,anchor)==3);
    CHECK(pack.sample(4,"sleep",260,anchor)==0 && pack.sample(4,"walk",300,anchor)==0);
    CHECK(pack.image(4).isNull());
    qt::PetController custom;
    custom.configure(4,true,true,true,false,false);
    const auto gift = custom.sample(custom.elapsed(),true,false);
    CHECK(gift["atlas"]=="image://petpack/2" && gift["external"].toBool());
    CHECK(custom.packImage(2).pixelColor(0,0)==QColor(Qt::green));
    CHECK(manifest.open(QIODevice::WriteOnly));
    manifest.write(R"({"assets":[{"id":"gift","frames":["b.png"]}]})");
    manifest.close();
    qt::PetController fallback;
    fallback.configure(4,true,true,true,false,false);
    CHECK(fallback.sample(fallback.elapsed(),true,false)["atlas"].toString().endsWith("-red-cat.png"));
    CHECK(manifest.open(QIODevice::WriteOnly));
    manifest.write(R"({"anchor":[0,300],"assets":[{"id":"idle","frames":["b.png"]}]})");
    manifest.close();
    qt::PetPacks legacy;
    CHECK(legacy.sample(4,"gift",0,anchor)==0 && anchor==256);
    qInfo() << "PASS external opening, legacy manifest, anchor, timing, missing frame, traversal and fallback";

    // Custom pet import (manifest directory, PNG-only directory, direct images, persistence, traversal reject, removal)
    QTemporaryDir dataDir;
    QTemporaryDir importRoot;
    CHECK(dataDir.isValid() && importRoot.isValid());
    const auto packDir = importRoot.filePath("fox-pack");
    CHECK(QDir().mkpath(packDir));
    QImage blue(32,32,QImage::Format_ARGB32);
    blue.fill(Qt::blue);
    QImage yellow(32,32,QImage::Format_ARGB32);
    yellow.fill(Qt::yellow);
    CHECK(blue.save(packDir + "/idle_0.png") && yellow.save(packDir + "/wave_0.png"));
    QFile packManifest(packDir + "/manifest.json");
    CHECK(packManifest.open(QIODevice::WriteOnly));
    packManifest.write(R"({"name":"小狐狸","groundAnchor":[128,220],"actions":[
        {"id":"idle","frames":["idle_0.png"],"frameMs":150,"loop":true},
        {"id":"wave","frames":["wave_0.png"],"frameMs":120,"loop":false}
    ]})");
    packManifest.close();

    qt::PetController imported(dataDir.path());
    CHECK(imported.characters().size() == 5);
    const int foxIdx = imported.importPackDirectory(packDir);
    CHECK(foxIdx == 5);
    CHECK(imported.characters().size() == 6 && imported.characters().at(5) == QStringLiteral("小狐狸"));
    imported.configure(foxIdx, true, true, false, false, false);
    CHECK(imported.customSelected() && !imported.currentCustomId().isEmpty());
    const QString foxId = imported.currentCustomId();
    CHECK(imported.actions().size() == 2 && imported.actions().at(0) == QStringLiteral("待机") &&
          imported.actions().at(1) == QStringLiteral("挥手"));
    const auto foxIdle = imported.sample(imported.elapsed(), true, false);
    CHECK(foxIdle["external"].toBool() && foxIdle["atlas"].toString().startsWith("image://petpack/"));
    const int idleFrameIdx = foxIdle["atlas"].toString().section('/', -1).toInt();
    CHECK(imported.packImage(idleFrameIdx).pixelColor(16,16) == QColor(Qt::blue));
    imported.play(1);
    const auto foxWave = imported.sample(imported.elapsed(), true, false);
    const int waveFrameIdx = foxWave["atlas"].toString().section('/', -1).toInt();
    CHECK(imported.packImage(waveFrameIdx).pixelColor(16,16) == QColor(Qt::yellow));

    // Traversal manifest must be rejected
    const auto badDir = importRoot.filePath("bad-pack");
    CHECK(QDir().mkpath(badDir));
    QFile badManifest(badDir + "/manifest.json");
    CHECK(badManifest.open(QIODevice::WriteOnly));
    badManifest.write(R"({"name":"bad","actions":[{"id":"idle","frames":["../fox-pack/idle_0.png"]}]})");
    badManifest.close();
    CHECK(imported.importPackDirectory(badDir) == -1);
    CHECK(imported.characters().size() == 6);

    // PNG-only folder import (no manifest)
    const auto pngDir = importRoot.filePath("shiba");
    CHECK(QDir().mkpath(pngDir));
    CHECK(blue.save(pngDir + "/idle_01.png") && yellow.save(pngDir + "/walk_01.png"));
    const int shibaIdx = imported.importPackDirectory(pngDir);
    CHECK(shibaIdx == 6 && imported.characters().at(6) == QStringLiteral("shiba"));

    // Direct PNG images import
    const int imgIdx = imported.importPackImages({packDir + "/idle_0.png"}, QStringLiteral("蓝团子"));
    CHECK(imgIdx == 7 && imported.characters().at(7) == QStringLiteral("蓝团子"));

    // Persistence across restart
    qt::PetController reloaded(dataDir.path());
    CHECK(reloaded.characters().size() == 8);
    const int restoredFox = reloaded.characterIndexForCustomId(foxId);
    CHECK(restoredFox >= 5 && reloaded.characters().at(restoredFox) == QStringLiteral("小狐狸"));
    reloaded.configure(restoredFox, true, true, false, false, false);
    CHECK(reloaded.removeCurrentCustom() == 4);
    CHECK(reloaded.characters().size() == 7);
    CHECK(reloaded.characterIndexForCustomId(foxId) == -1);
#ifdef Q_OS_WIN
    CHECK(!qt::PetController::usesWindowMask());
#else
    CHECK(qt::PetController::usesWindowMask());
#endif
    reloaded.shape(nullptr, foxIdle, 180);
    qInfo() << "PASS custom pet import (manifest, png-dir, images), traversal rejection, persistence and removal";
}
