#pragma once
#include <QCoreApplication>
#include <QPainter>
#include <algorithm>
#include <cstdint>

namespace serialctl::qt {

// Use the same geometry for rendering and hit testing, including during resize.
struct RegisterCard {
    QRect bounds;
    int columns=0;

    static RegisterCard place(QSize viewport,QRect selection) {
        const QRect area=QRect(QPoint(),viewport).adjusted(6,6,-22,-6);
        if (!area.intersects(selection)) return {};
        const int columns=area.width()>=358 ? 2 : 1;
        const int width=columns==2 ? 358 : 186;
        const int height=columns==2 ? 122 : 212;
        if (width>area.width() || height>area.height()) return {};
        int left=std::clamp(selection.left(),area.left(),area.right()-width+1);
        int top=selection.bottom()+7;
        if (top+height-1>area.bottom()) {
            top=selection.top()-6-height;
            if (top<area.top()) {
                if (selection.right()+6+width<=area.right()) left=selection.right()+7;
                else if (selection.left()-6-width>=area.left()) left=selection.left()-6-width;
                else return {};
                top=std::clamp(selection.top(),area.top(),area.bottom()-height+1);
            }
        }
        return {{left,top,width,height},columns};
    }
    QRect group(int index) const {
        return {bounds.left()+10+(index%columns)*172,bounds.top()+28+(index/columns)*45,166,39};
    }
    QRect cell(int bit) const {
        const int index=31-bit;
        return {group(index/8).topLeft()+QPoint(3+index%8*20,2),QSize(20,34)};
    }
    int bitAt(QPoint point) const {
        if (bounds.contains(point))
            for (int bit=0;bit<32;++bit) if (cell(bit).contains(point)) return bit;
        return -1;
    }
    void paint(QPainter& p,std::uint32_t value,bool dark,bool warmKhaki = false) const {
        if (!columns) return;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const QColor ink(dark ? "#f5f5f7" : warmKhaki ? "#25352e" : "#1d1d1f");
        const QColor muted(dark ? "#b5b5bc" : warmKhaki ? "#4e5f56" : "#5b6069");
        p.setPen(QColor(dark ? "#505054" : warmKhaki ? "#d0c6b2" : "#cfd4dc"));
        p.setBrush(QColor(dark ? "#202023" : warmKhaki ? "#f2ebdc" : "#f0f1f4"));
        p.drawRoundedRect(bounds,10,10);
        const QString mono = QCoreApplication::instance() ? QCoreApplication::instance()->property("serialctlMonoFont").toString() : QString();
        QFont font(!mono.isEmpty() ? mono : QStringLiteral("Consolas"));
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(13);
        const auto summary=QStringLiteral("0x%1 = %2").arg(QString::number(value,16).toUpper().rightJustified(8,'0')).arg(value);
        const int pad=columns==2 ? 10 : 6;
        QRect title(bounds.x()+pad,bounds.y(),bounds.width()-2*pad,28);
        while (font.pixelSize()>8 && QFontMetrics(font).horizontalAdvance(summary)>title.width()-(columns==2?42:0))
            font.setPixelSize(font.pixelSize()-1);
        p.setFont(font);
        p.setPen(ink);
        p.drawText(title,Qt::AlignLeft|Qt::AlignVCenter,summary);
        p.setPen(muted);
        if (columns==2) p.drawText(title,Qt::AlignRight|Qt::AlignVCenter,QStringLiteral("32 位"));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(dark ? "#303033" : warmKhaki ? "#e5decb" : "#e2e5eb"));
        for (int i=0;i<4;++i) p.drawRoundedRect(group(i),6,6);
        font.setPixelSize(12);
        p.setFont(font);
        for (int bit=31;bit>=0;--bit) {
            const bool set=value & (std::uint32_t{1}<<bit);
            const auto column=cell(bit);
            p.setPen(muted);
            p.drawText(column.adjusted(0,0,0,-18),Qt::AlignCenter,QString::number(bit));
            const auto digit=column.adjusted(1,16,-1,0);
            if (set) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(dark ? "#154d3f" : "#cdebdc"));
                p.drawRoundedRect(digit,4,4);
            }
            p.setPen(set ? QColor(dark ? "#75f2bb" : "#066448") : ink);
            p.drawText(digit,Qt::AlignCenter,set ? "1" : "0");
        }
        p.restore();
    }
};
}
