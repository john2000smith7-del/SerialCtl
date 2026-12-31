#include "TerminalView.h"
#include "RegisterCard.h"
#include <QApplication>
#include <QClipboard>
#include <QQuickWindow>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QDebug>
#include <cmath>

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
    void wheel(QPoint pos, QPoint angleDelta, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QWheelEvent event(pos, pos, QPoint(), angleDelta, Qt::NoButton, mods, Qt::NoScrollPhase, false);
        wheelEvent(&event);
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
    CHECK(!view.scrolledUp());
    view.shift(Qt::Key_Home);
    CHECK(view.scrolledUp());
    model.Feed(L"\r\nrow31",L"");
    emit session.modelChanged();
    CHECK(view.scrolledUp());
    view.shift(Qt::Key_PageDown);
    view.click({22,23},true);
    CHECK(view.selectionText()=="row11");
    view.shift(Qt::Key_PageUp);
    view.click({22,23},true);
    CHECK(view.selectionText().startsWith("new"));
    view.scrollToBottom();
    CHECK(!view.scrolledUp());
    view.setSession(&other);
    CHECK(view.selectionText().isEmpty());

    // Long-line view unwraps soft-wrapped lines into single horizontally scrollable rows while keeping the timestamp gutter fixed.
    other.resize(30, 8);
    auto& otherModel = const_cast<serialctl::TerminalModel&>(other.model());
    const std::wstring longLine = std::wstring(60, L'a') + L" tailtoken";
    otherModel.Feed(longLine, L"13:51:25.663");
    view.setSize({360, 240});
    view.setTimestamps(true);
    view.setLongLines(false);
    CHECK(other.model().DisplayLine(0).cells.size() == 30);
    CHECK(other.model().LineText(0).find(L"tailtoken") == std::wstring::npos);
    CHECK(view.maxHorizontalOffset() == 0);
    view.setLongLines(true);
    CHECK(other.model().DisplayLine(0).cells.size() >= 70);
    CHECK(other.model().LineText(0).find(L"tailtoken") != std::wstring::npos);
    CHECK(view.maxHorizontalOffset() > 0);
    view.scrollHorizontalTo(55);
    CHECK(view.horizontalOffset() > 0);
    CHECK(!view.image().isNull());
    view.click({104 + (62 - view.horizontalOffset()) * 9, 25}, true);
    CHECK(view.selectionText() == "tailtoken");
    // Shift + mouse wheel pans horizontally in long-line view without changing vertical scroll.
    view.scrollHorizontalTo(0);
    CHECK(view.horizontalOffset() == 0);
    view.wheel({180, 80}, {0, -120}, Qt::ShiftModifier);
    CHECK(view.horizontalOffset() > 0);
    const int panned = view.horizontalOffset();
    view.wheel({180, 80}, {0, 120}, Qt::ShiftModifier);
    CHECK(view.horizontalOffset() < panned);
    view.setLongLines(false);
    CHECK(view.horizontalOffset() == 0 && other.model().DisplayLine(0).cells.size() == 30);
    view.wheel({180, 80}, {0, -120}, Qt::ShiftModifier);
    CHECK(view.horizontalOffset() == 0);

    // Ctrl + mouse wheel zooms terminal font size (clamped 10..32) and recalculates grid immediately.
    const int startFont = view.fontSize();
    CHECK(startFont == 16);
    const int colsAt16 = other.model().Columns();
    view.wheel({180, 80}, {0, 120}, Qt::ControlModifier);
    CHECK(view.fontSize() == 17 && view.horizontalOffset() == 0);
    view.wheel({180, 80}, {0, -240}, Qt::ControlModifier);
    CHECK(view.fontSize() == 15);
    view.setFontSize(100);
    CHECK(view.fontSize() == 32 && other.model().Columns() < colsAt16);
    view.setFontSize(2);
    CHECK(view.fontSize() == 10 && other.model().Columns() > colsAt16);
    view.setFontSize(16);
    CHECK(view.fontSize() == 16);

    // WCAG contrast check: chmod 777 (ow=34;42 blue on green) and pale CLI text across all 3 themes.
    auto lum = [](const QColor& c) {
        auto lin = [](int v) {
            const double s = v / 255.0;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * lin(c.red()) + 0.7152 * lin(c.green()) + 0.0722 * lin(c.blue());
    };
    auto cr = [&](const QColor& a, const QColor& b) {
        const double la = lum(a), lb = lum(b);
        return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
    };
    serialctl::TerminalColor blueIdx{serialctl::TerminalColor::Kind::Indexed, 4, 0, 0, 0};
    serialctl::TerminalColor greenIdx{serialctl::TerminalColor::Kind::Indexed, 2, 0, 0, 0};
    for (bool darkMode : {false, true}) {
        const QColor bg777 = TerminalView::resolveAnsiColor(greenIdx, QColor(darkMode ? "#141416" : "#ece5d5"), darkMode, false, true);
        const QColor rawFg = TerminalView::resolveAnsiColor(blueIdx, QColor(darkMode ? "#f5f5f7" : "#25352e"), darkMode, false, false);
        const QColor adjFg = TerminalView::resolveContrastForeground(rawFg, bg777, 5.5);
        CHECK(cr(adjFg, bg777) >= 5.5);
    }
    for (const QColor& lightBg : {QColor("#ebedf0"), QColor("#ece5d5")}) {
        for (const QColor& paleFg : {QColor("#e8d89c"), QColor("#cccccc"), QColor("#9ae6b4"), QColor("#ffffff")}) {
            const QColor adj = TerminalView::resolveContrastForeground(paleFg, lightBg, 4.5);
            CHECK(cr(adj, lightBg) >= 4.5);
        }
    }

    // Cursor style property: default 0 (underline / 横杠), 1 (vertical bar / 竖线), invalid values clamp to 0.
    CHECK(view.cursorStyle() == 0);
    view.setCursorStyle(1);
    CHECK(view.cursorStyle() == 1);
    view.setCursorStyle(99);
    CHECK(view.cursorStyle() == 0);
    // Arrow and navigation keys must generate standard VT escape sequences for remote shells & serial devices.
    CHECK(other.model().KeySequence("Up") == "\x1b[A");
    CHECK(other.model().KeySequence("Down") == "\x1b[B");
    CHECK(other.model().KeySequence("Right") == "\x1b[C");
    CHECK(other.model().KeySequence("Left") == "\x1b[D");
    CHECK(other.model().KeySequence("Home") == "\x1b[H");
    CHECK(other.model().KeySequence("End") == "\x1b[F");

    // TestHelper-only 2B local line editor: active by default only for TestHelper, bypassed on password prompt & alt screen.
    CHECK(!other.testHelper() && !other.lineEditor() && !other.usesLineEditor());
    otherModel.Feed(L"\r\nlogin: root\r\nPassword: ", L"");
    CHECK(other.isPasswordPrompt());
    otherModel.Feed(L"\r\nroot@board:~# ", L"");
    CHECK(!other.isPasswordPrompt());
    // Verify CmdLineEditor history recall & editing directly.
    serialctl::CmdLineEditor editor;
    serialctl::CmdLineEditor::PastePlan plan;
    CHECK(editor.PreparePaste(L"uname -a", plan));
    editor.CommitPaste(plan);
    CHECK(editor.Text() == L"uname -a");
    editor.Submitted();
    CHECK(editor.Text().empty());
    CHECK(editor.PreparePaste(L"dmesg | tail", plan));
    editor.CommitPaste(plan);
    editor.Submitted();
    editor.Edit(serialctl::CmdLineEditor::Key::Up);
    CHECK(editor.Text() == L"dmesg | tail");
    editor.Edit(serialctl::CmdLineEditor::Key::Up);
    CHECK(editor.Text() == L"uname -a");
    editor.Edit(serialctl::CmdLineEditor::Key::Down);
    CHECK(editor.Text() == L"dmesg | tail");

    // SSH TUI mouse wheel forwarding: primary-screen SGR mouse capture (Codex CLI inline TUI) + alternate screen.
    view.setTimestamps(false);
    other.resize(80, 24);
    for (int i = 0; i < 40; ++i) otherModel.Feed(L"\r\nline" + std::to_wstring(i), L"");
    otherModel.Feed(L"\x1b[?1000h\x1b[?1006h", L"");
    CHECK(!other.model().AlternateScreen() && other.model().MouseCaptured());
    // Cursor at cell (col=10, row=5): x = 14 + 10*9 + 2 = 106, y = 16 + 5*26 + 4 = 150
    CHECK(view.wheelSequenceFor({106, 150}, 120, Qt::NoModifier) == QByteArray("\x1b[<64;11;6M"));
    CHECK(view.wheelSequenceFor({106, 150}, -120, Qt::NoModifier) == QByteArray("\x1b[<65;11;6M"));
    // Wheel in mouse-captured primary screen must NOT scroll local scrollback buffer.
    view.scrollToBottom();
    CHECK(!view.scrolledUp());
    view.wheel({106, 150}, {0, 120}, Qt::NoModifier);
    CHECK(!view.scrolledUp());
    // Disable mouse capture -> alternate screen uses arrow fallback even if ?1007l was sent.
    otherModel.Feed(L"\x1b[?1006l\x1b[?1000l\x1b[?1049h\x1b[?1007l", L"");
    CHECK(other.model().AlternateScreen() && !other.model().MouseCaptured());
    CHECK(view.wheelSequenceFor({106, 150}, 120, Qt::NoModifier) == QByteArray("\x1b[A"));
    CHECK(view.wheelSequenceFor({106, 150}, -120, Qt::NoModifier) == QByteArray("\x1b[B"));
    otherModel.Feed(L"\x1b[?1049l", L"");
    CHECK(!other.model().AlternateScreen() && view.wheelSequenceFor({106, 150}, 120, Qt::NoModifier).isEmpty());

    // Wrapped prompt logical-line reconstruction (SFTP terminal-follow and wrapped password prompts on narrow terminals).
    {
        other.resize(44, 12);
        otherModel.Clear();
        // GNU Readline flushes an exact-width (44-col) prompt onto row 2 via an extra space + CR ("$  \r").
        otherModel.Feed(L"prev output\r\nlinux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp$  \r", L"");
        CHECK(otherModel.CurrentLineText().empty());
        CHECK(otherModel.CurrentLogicalLineText() == L"linux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp$");
        otherModel.Feed(L"\r\nlinux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp/深层目录/sub_dir$ ", L"");
        CHECK(otherModel.CurrentLogicalLineText() == L"linux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp/深层目录/sub_dir$");
        // GNU Readline emits "\r\n\r" before a 2-column CJK glyph when column 43/44 has only 1 cell left.
        otherModel.Feed(L"\r\nlinux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp/\r\n\r深层子目录_测试$ ", L"");
        CHECK(otherModel.CurrentLogicalLineText(true, 64, false) == L"深层子目录_测试$");
        CHECK(otherModel.CurrentLogicalLineText(true, 64, true) == L"linux@JJGDZC-01-21-1704:/tmp/sctl_e2e_sftp/深层子目录_测试$");
        otherModel.Feed(L"\r\nEnter passphrase for key '/home/linux/.ssh/very_long_key_name': ", L"");
        CHECK(other.isPasswordPrompt());
        otherModel.Feed(L"\r\n" + std::wstring(44 * 70, L'a') + L"$ ", L"");
        CHECK(otherModel.CurrentLogicalLineText(true, 64).empty());
    }

    qInfo()<<"PASS register preview, bit toggle, selection, clipboard, invalidation, page overlap, zoom, long-line pan, cursor style, keys, TestHelper 2B editor, TUI wheel, wrapped prompt and WCAG contrast";
}
