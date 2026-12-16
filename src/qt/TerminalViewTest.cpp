#include "TerminalView.h"
#include "RegisterCard.h"
#include <QApplication>
#include <QClipboard>
#include <QQuickWindow>
#include <QMouseEvent>
#include <QDebug>

using namespace serialctl::qt;
#define CHECK(expr) do { if (!(expr)) { qCritical()<<__LINE__<<#expr; return 1; } } while(false)

class TestView : public TerminalView {
public:
    void mouse(QEvent::Type type,QPoint pos) {
        QMouseEvent event(type,pos,type==QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type==QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,Qt::NoModifier);
        if (type==QEvent::MouseButtonDblClick) mouseDoubleClickEvent(&event);
        else if (type==QEvent::MouseButtonPress) mousePressEvent(&event);
        else if (type==QEvent::MouseButtonRelease) mouseReleaseEvent(&event);
        else mouseMoveEvent(&event);
    }
    void click(QPoint pos,bool twice=false) {
        mouse(twice ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress,pos);
        mouse(QEvent::MouseButtonRelease,pos);
    }
    void shift(int key) {
        QKeyEvent event(QEvent::KeyPress,key,Qt::ShiftModifier);
        keyPressEvent(&event);
    }
    QImage image() {
        QImage content(int(width()),int(height()),QImage::Format_ARGB32_Premultiplied);
        content.fill(Qt::transparent);
        QPainter p(&content);
        paint(&p);
        return content;
    }
};

int main(int argc,char** argv) {
    qputenv("QT_QPA_PLATFORM","offscreen");
    QQuickWindow::setSceneGraphBackend("software");
    QApplication app(argc,argv);
    const QRect selection(14,16,90,26);
    const auto wide=RegisterCard::place({640,344},selection);
    CHECK(wide.columns==2 && wide.bounds.top()>selection.bottom());
    const auto narrow=RegisterCard::place({226,344},selection);
    CHECK(narrow.columns==1);
    CHECK(!RegisterCard::place({200,120},selection).columns);
    CHECK(RegisterCard::place({640,344},{500,300,80,26}).bounds.bottom()<300);
    CHECK(RegisterCard::place({640,160},{10,70,70,26}).bounds.left()>80);
    for (const auto& card : {wide,narrow}) {
        CHECK(card.bitAt(card.bounds.topLeft())==-1);
        for (int i=0;i<32;++i) {
            CHECK(card.bounds.contains(card.cell(i)));
            CHECK(card.bitAt(card.cell(i).center())==i);
        }
    }

    TerminalSession session,other;
    QQuickWindow window;
    window.resize(640,344);
    TestView view;
    view.setParentItem(window.contentItem());
    view.setSize({640,344});
    view.setSession(&session);
    view.setTimestamps(false);
    window.show();
    window.requestActivate();
    app.processEvents();
    view.forceActiveFocus();
    CHECK(view.hasActiveFocus());
    session.resize(66,12);
    // Feed the real view model without opening a device or network connection.
    auto& model=const_cast<serialctl::TerminalModel&>(session.model());
    model.Feed(L"0x80000001 bad-value",L"");
    view.click({38,25},true);
    CHECK(view.selectionText()=="0x80000001");
    CHECK(app.clipboard()->text()=="0x80000001");
    auto lit=[&](int bit) {
        return view.image().pixelColor(wide.cell(bit).topLeft()+QPoint(4,24))==QColor("#cdebdc");
    };
    CHECK(lit(31) && lit(0) && !lit(1));
    const auto original=view.image();
    app.clipboard()->setText("unchanged");
    view.click(wide.cell(31).center());
    CHECK(!lit(31) && lit(0));
    view.click(wide.cell(0).center());
    CHECK(!lit(31) && !lit(0));
    view.click(wide.cell(0).center(),true);
    view.click(wide.cell(31).center());
    CHECK(view.image()==original && app.clipboard()->text()=="unchanged");
    CHECK(view.selectionText()=="0x80000001");
    view.click({140,26},true);
    CHECK(!lit(0) && view.selectionText()=="bad-value");
    view.mouse(QEvent::MouseButtonPress,{15,20});
    view.mouse(QEvent::MouseMove,{96,20});
    view.mouse(QEvent::MouseButtonRelease,{96,20});
    CHECK(lit(31));
    view.shift(Qt::Key_End);
    CHECK(!lit(31));
    view.click({42,20},true);
    CHECK(lit(0));
    model.Feed(L"\rnew",L"");
    emit session.modelChanged();
    CHECK(!lit(0));
    for (int i=1;i<=30;++i) model.Feed(L"\r\nrow"+std::to_wstring(i),L"");
    view.shift(Qt::Key_Home);
    view.shift(Qt::Key_PageDown);
    view.click({22,23},true);
    CHECK(view.selectionText()=="row11");
    view.shift(Qt::Key_PageUp);
    view.click({22,23},true);
    CHECK(view.selectionText().startsWith("new"));
    view.setSession(&other);
    CHECK(view.selectionText().isEmpty());
    qInfo()<<"PASS register preview, bit toggle, selection, clipboard, invalidation and page overlap";
}
