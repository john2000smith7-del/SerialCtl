#include "PetController.h"
#include <QCoreApplication>
#include <QDebug>
#include <QImage>
#include <QMap>
#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    using namespace serialctl;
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
}
