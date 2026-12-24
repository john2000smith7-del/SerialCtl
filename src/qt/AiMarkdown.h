#pragma once
#include "AiReplyMarkup.h"
#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>

namespace serialctl::qt {

class AiMarkdown : public QObject {
    Q_OBJECT

    struct Colors {
        QString ink;
        QString muted;
        QString accent;
        QString border;
        QString codeBg;
        QString codeHeaderBg;
        QString inlineCodeBg;
        QString inlineCodeFg;
        QString quoteBg;
        QString tableHeaderBg;
        QString keyword;
        QString string;
        QString number;
        QString comment;
        QString name;
        QString markBg;
        QString kbdBg;
        QString warning;
        QString danger;
        QString success;
    };

    static Colors paletteFor(bool dark, bool christmas) {
        if (dark) {
            return {
                QStringLiteral("#f5f5f7"), QStringLiteral("#98989d"), QStringLiteral("#6ca0ff"),
                QStringLiteral("#383942"), QStringLiteral("#18191d"), QStringLiteral("#20222a"),
                QStringLiteral("#2a2d36"), QStringLiteral("#93c5fd"), QStringLiteral("#20232b"),
                QStringLiteral("#24262e"), QStringLiteral("#c792ea"), QStringLiteral("#98e08e"),
                QStringLiteral("#f7b267"), QStringLiteral("#7f8594"), QStringLiteral("#82cfff"),
                QStringLiteral("#5c4a12"), QStringLiteral("#2f323b"), QStringLiteral("#f5b951"),
                QStringLiteral("#ff7b72"), QStringLiteral("#56d684")
            };
        }
        if (christmas) {
            return {
                QStringLiteral("#25352e"), QStringLiteral("#52635a"), QStringLiteral("#235a47"),
                QStringLiteral("#d8d1c2"), QStringLiteral("#f2ece0"), QStringLiteral("#e8e0cf"),
                QStringLiteral("#ebe3d3"), QStringLiteral("#1c4e3d"), QStringLiteral("#f5efe2"),
                QStringLiteral("#ece5d5"), QStringLiteral("#7b2cbf"), QStringLiteral("#1d6f42"),
                QStringLiteral("#b45309"), QStringLiteral("#78857d"), QStringLiteral("#16588c"),
                QStringLiteral("#f7e59b"), QStringLiteral("#e7dfd0"), QStringLiteral("#a86900"),
                QStringLiteral("#a63844"), QStringLiteral("#197c48")
            };
        }
        return {
            QStringLiteral("#1d1d1f"), QStringLiteral("#6e6e73"), QStringLiteral("#1f4fd8"),
            QStringLiteral("#dcdce2"), QStringLiteral("#f3f4f7"), QStringLiteral("#eaecf1"),
            QStringLiteral("#eceef3"), QStringLiteral("#1d44b8"), QStringLiteral("#f4f6fa"),
            QStringLiteral("#eef0f5"), QStringLiteral("#7c2ae8"), QStringLiteral("#16794b"),
            QStringLiteral("#b45309"), QStringLiteral("#7d8590"), QStringLiteral("#0f5ea8"),
            QStringLiteral("#fff1a8"), QStringLiteral("#e9ebf0"), QStringLiteral("#b45309"),
            QStringLiteral("#cc2929"), QStringLiteral("#16794b")
        };
    }

    static QString escapeHtml(const QString& text, bool preserveSpaces) {
        QString out;
        out.reserve(text.size() + 16);
        for (int i = 0; i < text.size(); ++i) {
            const QChar ch = text.at(i);
            if (ch == QLatin1Char('&')) out += QStringLiteral("&amp;");
            else if (ch == QLatin1Char('<')) out += QStringLiteral("&lt;");
            else if (ch == QLatin1Char('>')) out += QStringLiteral("&gt;");
            else if (ch == QLatin1Char('"')) out += QStringLiteral("&quot;");
            else if (ch == QLatin1Char(' ') && preserveSpaces) out += QStringLiteral("&nbsp;");
            else if (ch == QLatin1Char('\t')) out += preserveSpaces ? QStringLiteral("&nbsp;&nbsp;&nbsp;&nbsp;") : QStringLiteral("    ");
            else out += ch;
        }
        return out;
    }

    static QString inkColor(serialctl::ai::markup::Ink ink, const Colors& c) {
        using serialctl::ai::markup::Ink;
        switch (ink) {
        case Ink::Keyword: return c.keyword;
        case Ink::String: return c.string;
        case Ink::Number: return c.number;
        case Ink::Comment: return c.comment;
        case Ink::Name: return c.name;
        case Ink::InlineCode: return c.inlineCodeFg;
        case Ink::Link: return c.accent;
        case Ink::Muted: return c.muted;
        case Ink::Math: return c.name;
        default: return QString();
        }
    }

    static QString renderRichText(const serialctl::ai::markup::Text& text, const Colors& c, bool codeMode) {
        using namespace serialctl::ai::markup;
        const QString full = QString::fromStdWString(text.value);
        if (full.isEmpty()) return codeMode ? QStringLiteral("&nbsp;") : QString();
        if (text.spans.empty() && text.links.empty()) return escapeHtml(full, codeMode);

        std::vector<size_t> cuts;
        cuts.reserve(text.spans.size() * 2 + text.links.size() * 2 + 2);
        cuts.push_back(0);
        cuts.push_back(text.value.size());
        for (const auto& s : text.spans) {
            const size_t a = std::min(s.start, text.value.size());
            const size_t b = std::min(s.start + s.length, text.value.size());
            if (b > a) { cuts.push_back(a); cuts.push_back(b); }
        }
        for (const auto& l : text.links) {
            const size_t a = std::min(l.start, text.value.size());
            const size_t b = std::min(l.start + l.length, text.value.size());
            if (b > a) { cuts.push_back(a); cuts.push_back(b); }
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

        QString out;
        out.reserve(full.size() * 2);
        for (size_t idx = 0; idx + 1 < cuts.size(); ++idx) {
            const size_t a = cuts[idx];
            const size_t b = cuts[idx + 1];
            if (b <= a) continue;
            unsigned flags = 0;
            Ink ink = Ink::Plain;
            for (const auto& s : text.spans) {
                if (s.start <= a && s.start + s.length >= b) {
                    flags |= s.flags;
                    if (s.ink != Ink::Plain) ink = s.ink;
                }
            }
            QString href;
            for (const auto& l : text.links) {
                if (l.start <= a && l.start + l.length >= b) {
                    href = QString::fromStdWString(l.url);
                    break;
                }
            }
            const bool isInlineCode = (flags & InlineCodeFlag) != 0 || (!codeMode && ink == Ink::InlineCode);
            const QString chunk = escapeHtml(QString::fromStdWString(text.value.substr(a, b - a)),
                                             codeMode || isInlineCode);

            QString style;
            const QString fg = inkColor(ink, c);
            if (!fg.isEmpty()) style += QStringLiteral("color:%1;").arg(fg);
            if (isInlineCode) {
                style += QStringLiteral("font-family:Consolas,'Cascadia Mono',monospace;font-size:13.5px;font-weight:500;");
                if (fg.isEmpty()) style += QStringLiteral("color:%1;").arg(c.inlineCodeFg);
            } else if ((flags & KbdFlag) != 0) {
                style += QStringLiteral("font-family:Consolas,'Cascadia Mono',monospace;font-size:12.5px;font-weight:600;");
                if (fg.isEmpty()) style += QStringLiteral("color:%1;").arg(c.inlineCodeFg);
            } else if ((flags & MarkFlag) != 0) {
                style += QStringLiteral("background-color:%1;").arg(c.markBg);
            } else if ((flags & MathFlag) != 0) {
                style += QStringLiteral("font-family:Consolas,'Cascadia Mono',monospace;");
            }
            if ((flags & BoldFlag) != 0 || ink == Ink::Bold || ink == Ink::BoldItalic)
                style += QStringLiteral("font-weight:600;");
            if ((flags & ItalicFlag) != 0 || ink == Ink::Italic || ink == Ink::BoldItalic)
                style += QStringLiteral("font-style:italic;");
            // Avoid CSS text-decoration:underline/line-through in Qt 5.15 Software+NativeTextRendering:
            // QPainter::drawGlyphRun double-transforms pre-transformed glyph decorations at HiDPI (>100%),
            // painting ghost horizontal lines across the viewport.
            if ((flags & StrikeFlag) != 0 || ink == Ink::Strike)
                style += QStringLiteral("color:%1;").arg(c.muted);
            else if ((flags & UnderlineFlag) != 0 || ink == Ink::Underline)
                style += QStringLiteral("font-weight:600;");

            QString piece = chunk;
            if ((flags & SubFlag) != 0) piece = QStringLiteral("<sub>") + piece + QStringLiteral("</sub>");
            if ((flags & SupFlag) != 0) piece = QStringLiteral("<sup>") + piece + QStringLiteral("</sup>");
            if (!style.isEmpty()) piece = QStringLiteral("<span style=\"%1\">%2</span>").arg(style, piece);
            if (!href.isEmpty()) {
                piece = QStringLiteral("<a href=\"%1\" style=\"color:%2;text-decoration:none;font-weight:500;\">%3</a>")
                            .arg(escapeHtml(href, false), c.accent, piece);
            }
            out += piece;
        }
        return out;
    }

    static QString alertTitle(serialctl::ai::markup::AlertKind kind) {
        using serialctl::ai::markup::AlertKind;
        switch (kind) {
        case AlertKind::Note: return QStringLiteral("说明");
        case AlertKind::Tip: return QStringLiteral("提示");
        case AlertKind::Important: return QStringLiteral("重要");
        case AlertKind::Warning: return QStringLiteral("警告");
        case AlertKind::Caution: return QStringLiteral("注意");
        default: return QString();
        }
    }

    static QString alertColor(serialctl::ai::markup::AlertKind kind, const Colors& c) {
        using serialctl::ai::markup::AlertKind;
        switch (kind) {
        case AlertKind::Tip: return c.success;
        case AlertKind::Warning: return c.warning;
        case AlertKind::Caution: return c.danger;
        default: return c.accent;
        }
    }

    static QString renderBlocks(const std::vector<serialctl::ai::markup::Block>& blocks, const Colors& c) {
        using namespace serialctl::ai::markup;
        QString out;
        for (size_t b = 0; b < blocks.size(); ++b) {
            const auto& block = blocks[b];
            const QString bottomMargin = (b + 1 < blocks.size()) ? QStringLiteral("8px") : QStringLiteral("0px");
            switch (block.kind) {
            case Kind::Heading: {
                const int px = block.headingLevel <= 1 ? 19 : block.headingLevel == 2 ? 17 : block.headingLevel == 3 ? 16 : 15;
                QString body;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) body += QStringLiteral("<br/>");
                    body += renderRichText(block.lines[i], c, false);
                }
                out += QStringLiteral("<div style=\"font-size:%1px;font-weight:600;margin-top:%2;margin-bottom:%3;line-height:135%;\">%4</div>")
                           .arg(px)
                           .arg(b == 0 ? QStringLiteral("0px") : QStringLiteral("6px"), bottomMargin, body);
                break;
            }
            case Kind::Prose: {
                QString body;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) body += QStringLiteral("<br/>");
                    body += renderRichText(block.lines[i], c, false);
                }
                out += QStringLiteral("<div style=\"margin-top:0px;margin-bottom:%1;line-height:142%;\">%2</div>")
                           .arg(bottomMargin, body);
                break;
            }
            case Kind::List: {
                out += QStringLiteral("<div style=\"margin-top:0px;margin-bottom:%1;\">").arg(bottomMargin);
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    const auto meta = i < block.lineMeta.size() ? block.lineMeta[i] : LineMeta{};
                    const int indentPx = std::min(meta.indent, 6) * 14 + 4;
                    QString lineHtml = renderRichText(block.lines[i], c, false);
                    out += QStringLiteral("<div style=\"margin-left:%1px;margin-bottom:3px;line-height:142%;\">%2</div>")
                               .arg(indentPx)
                               .arg(lineHtml);
                }
                out += QStringLiteral("</div>");
                break;
            }
            case Kind::Quote: {
                const QString barColor = alertColor(block.alert, c);
                const QString title = alertTitle(block.alert);
                QString inner;
                if (!title.isEmpty()) {
                    inner += QStringLiteral("<div style=\"font-weight:600;font-size:13px;color:%1;margin-bottom:4px;\">%2</div>")
                                 .arg(barColor, title);
                }
                if (!block.children.empty()) {
                    inner += renderBlocks(block.children, c);
                } else {
                    for (size_t i = 0; i < block.lines.size(); ++i) {
                        if (i > 0) inner += QStringLiteral("<br/>");
                        inner += renderRichText(block.lines[i], c, false);
                    }
                }
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:2px;margin-bottom:%1;\">"
                                      "<tr><td width=\"3\" style=\"background-color:%2;\"></td>"
                                      "<td style=\"background-color:%3;padding:6px 10px;color:%4;\">%5</td></tr></table>")
                           .arg(bottomMargin, barColor, c.quoteBg, c.ink, inner);
                break;
            }
            case Kind::Rule: {
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:6px;margin-bottom:%1;\">"
                                      "<tr><td style=\"border-bottom:1px solid %2;font-size:1px;line-height:1px;\">&nbsp;</td></tr></table>")
                           .arg(bottomMargin, c.border);
                break;
            }
            case Kind::Code: {
                const QString lang = QString::fromStdWString(block.language).trimmed();
                QString codeRows;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) codeRows += QStringLiteral("<br/>");
                    codeRows += renderRichText(block.lines[i], c, true);
                }
                QString headerRow;
                if (!lang.isEmpty()) {
                    headerRow = QStringLiteral("<tr><td style=\"background-color:%1;color:%2;padding:3px 10px;"
                                               "font-family:Consolas,'Cascadia Mono',monospace;font-size:11px;"
                                               "border-bottom:1px solid %3;\">%4</td></tr>")
                                    .arg(c.codeHeaderBg, c.muted, c.border, escapeHtml(lang, false));
                }
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                      "style=\"margin-top:2px;margin-bottom:%1;border:1px solid %2;background-color:%3;\">"
                                      "%4<tr><td style=\"padding:8px 10px;font-family:Consolas,'Cascadia Mono',monospace;"
                                      "font-size:13px;line-height:138%;color:%5;\">%6</td></tr></table>")
                           .arg(bottomMargin, c.border, c.codeBg, headerRow, c.ink, codeRows);
                break;
            }
            case Kind::Table: {
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                      "style=\"margin-top:2px;margin-bottom:%1;border-collapse:collapse;border:1px solid %2;\">")
                           .arg(bottomMargin, c.border);
                for (size_t r = 0; r < block.rows.size(); ++r) {
                    out += QStringLiteral("<tr>");
                    const bool header = (r == 0);
                    for (size_t col = 0; col < block.rows[r].size(); ++col) {
                        QString align = QStringLiteral("left");
                        if (col < block.alignment.size()) {
                            if (block.alignment[col] == Alignment::Center) align = QStringLiteral("center");
                            else if (block.alignment[col] == Alignment::Right) align = QStringLiteral("right");
                        }
                        out += QStringLiteral("<td align=\"%1\" style=\"border:1px solid %2;padding:5px 8px;%3font-size:13px;\">%4</td>")
                                   .arg(align, c.border,
                                        header ? QStringLiteral("background-color:%1;font-weight:600;").arg(c.tableHeaderBg) : QString(),
                                        renderRichText(block.rows[r][col], c, false));
                    }
                    out += QStringLiteral("</tr>");
                }
                out += QStringLiteral("</table>");
                break;
            }
            case Kind::Details: {
                QString inner = renderBlocks(block.children, c);
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                      "style=\"margin-top:2px;margin-bottom:%1;border:1px solid %2;background-color:%3;\">"
                                      "<tr><td style=\"padding:6px 10px;\">"
                                      "<div style=\"font-weight:600;margin-bottom:4px;\">%4</div>%5</td></tr></table>")
                           .arg(bottomMargin, c.border, c.quoteBg, renderRichText(block.summary, c, false), inner);
                break;
            }
            case Kind::Math: {
                QString lines;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) lines += QStringLiteral("<br/>");
                    lines += escapeHtml(QString::fromStdWString(block.lines[i].value), true);
                }
                out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                                      "style=\"margin-top:2px;margin-bottom:%1;border:1px solid %2;background-color:%3;\">"
                                      "<tr><td style=\"padding:6px 10px;font-family:Consolas,'Cascadia Mono',monospace;"
                                      "font-size:13px;color:%4;\">%5</td></tr></table>")
                           .arg(bottomMargin, c.border, c.codeBg, c.name, lines);
                break;
            }
            }
        }
        return out;
    }

    static QString renderCodeLineWithSearch(const serialctl::ai::markup::Text& text, const Colors& c,
                                            const QString& queryLower, int activeStart, bool dark) {
        using namespace serialctl::ai::markup;
        const QString full = QString::fromStdWString(text.value);
        if (full.isEmpty()) return QStringLiteral("&nbsp;");
        const QString hay = queryLower.isEmpty() ? QString() : full.toLower();
        const bool hasQuery = !queryLower.isEmpty() && hay.contains(queryLower);
        if (!hasQuery) return renderRichText(text, c, true);

        const QString normBg = dark ? QStringLiteral("#604812") : QStringLiteral("#ffe68a");
        const QString actBg = dark ? QStringLiteral("#c46c18") : QStringLiteral("#ffae34");

        std::vector<size_t> cuts;
        cuts.push_back(0);
        cuts.push_back(text.value.size());
        for (const auto& s : text.spans) {
            const size_t a = std::min(s.start, text.value.size());
            const size_t b = std::min(s.start + s.length, text.value.size());
            if (b > a) { cuts.push_back(a); cuts.push_back(b); }
        }
        std::vector<std::pair<size_t, size_t>> hits;
        int pos = 0;
        while ((pos = hay.indexOf(queryLower, pos)) >= 0) {
            const size_t a = static_cast<size_t>(pos);
            const size_t b = std::min(a + static_cast<size_t>(queryLower.size()), text.value.size());
            hits.push_back({a, b});
            cuts.push_back(a);
            cuts.push_back(b);
            pos += queryLower.size();
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

        QString out;
        out.reserve(full.size() * 2 + 32);
        for (size_t idx = 0; idx + 1 < cuts.size(); ++idx) {
            const size_t a = cuts[idx];
            const size_t b = cuts[idx + 1];
            if (b <= a) continue;
            Ink ink = Ink::Plain;
            for (const auto& s : text.spans) {
                if (s.start <= a && s.start + s.length >= b && s.ink != Ink::Plain) ink = s.ink;
            }
            bool inHit = false, isAct = false;
            for (const auto& h : hits) {
                if (h.first <= a && h.second >= b) {
                    inHit = true;
                    if (activeStart >= 0 && h.first == static_cast<size_t>(activeStart)) isAct = true;
                    break;
                }
            }
            const QString chunk = escapeHtml(QString::fromStdWString(text.value.substr(a, b - a)), true);
            QString style;
            const QString fg = inkColor(ink, c);
            if (!fg.isEmpty()) style += QStringLiteral("color:%1;").arg(fg);
            if (inHit) style += QStringLiteral("background-color:%1;").arg(isAct ? actBg : normBg);
            if (!style.isEmpty()) out += QStringLiteral("<span style=\"%1\">%2</span>").arg(style, chunk);
            else out += chunk;
        }
        return out;
    }

public:
    using QObject::QObject;

    Q_INVOKABLE QString toHtml(const QString& markdown, bool dark, bool christmas) const {
        if (markdown.isEmpty()) return {};
        const auto c = paletteFor(dark, christmas);
        const auto blocks = serialctl::ai::markup::Parse(markdown.toStdWString(), true, false);
        if (blocks.empty()) return escapeHtml(markdown, false);
        return renderBlocks(blocks, c);
    }

    Q_INVOKABLE QVariantList toBlocks(const QString& markdown, bool dark, bool christmas) const {
        QVariantList result;
        if (markdown.isEmpty()) return result;
        const auto c = paletteFor(dark, christmas);
        const auto blocks = serialctl::ai::markup::Parse(markdown.toStdWString(), true, false);
        if (blocks.empty()) {
            result.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("rich")},
                                      {QStringLiteral("html"), escapeHtml(markdown, false)}});
            return result;
        }
        std::vector<serialctl::ai::markup::Block> pendingRich;
        auto flushRich = [&]() {
            if (pendingRich.empty()) return;
            result.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("rich")},
                                      {QStringLiteral("html"), renderBlocks(pendingRich, c)}});
            pendingRich.clear();
        };
        auto visualWidth = [](const std::wstring& s) -> double {
            double w = 0.0;
            for (wchar_t ch : s) {
                w += (ch > 0x2E7F) ? 1.85 : 1.0;
                if (w >= 48.0) break;
            }
            return std::clamp(w, 4.0, 48.0);
        };
        for (const auto& block : blocks) {
            if (block.kind == serialctl::ai::markup::Kind::Code) {
                flushRich();
                const QString lang = QString::fromStdWString(block.language).trimmed();
                QString rawCode;
                QString codeHtml;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) {
                        rawCode += QLatin1Char('\n');
                        codeHtml += QStringLiteral("<br/>");
                    }
                    rawCode += QString::fromStdWString(block.lines[i].value);
                    codeHtml += renderRichText(block.lines[i], c, true);
                }
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("code")},
                    {QStringLiteral("language"), lang},
                    {QStringLiteral("raw"), rawCode},
                    {QStringLiteral("html"), codeHtml}
                });
            } else if (block.kind == serialctl::ai::markup::Kind::Table && !block.rows.empty()) {
                flushRich();
                size_t colCount = block.alignment.size();
                for (const auto& row : block.rows) colCount = std::max(colCount, row.size());
                if (colCount == 0) continue;
                std::vector<double> colWanted(colCount, 8.0);
                for (size_t r = 0; r < std::min<size_t>(block.rows.size(), 24); ++r) {
                    for (size_t col = 0; col < block.rows[r].size(); ++col)
                        colWanted[col] = std::max(colWanted[col], visualWidth(block.rows[r][col].value) + 3.0);
                }
                double sum = 0.0;
                for (double w : colWanted) sum += w;
                const double minFrac = colCount <= 3 ? 0.17 : colCount == 4 ? 0.14 : 0.08;
                std::vector<double> fracs(colCount, 1.0 / double(colCount));
                if (sum > 0.0) {
                    double adjSum = 0.0;
                    for (size_t col = 0; col < colCount; ++col) {
                        fracs[col] = std::max(minFrac, colWanted[col] / sum);
                        adjSum += fracs[col];
                    }
                    for (size_t col = 0; col < colCount; ++col) fracs[col] /= adjSum;
                }
                QVariantList alignments, weights, rowsVar;
                for (size_t col = 0; col < colCount; ++col) {
                    QString al = QStringLiteral("left");
                    if (col < block.alignment.size()) {
                        if (block.alignment[col] == serialctl::ai::markup::Alignment::Center) al = QStringLiteral("center");
                        else if (block.alignment[col] == serialctl::ai::markup::Alignment::Right) al = QStringLiteral("right");
                    }
                    alignments.append(al);
                    weights.append(fracs[col]);
                }
                for (size_t r = 0; r < block.rows.size(); ++r) {
                    QVariantList rowCells;
                    for (size_t col = 0; col < colCount; ++col) {
                        const QString cellHtml = col < block.rows[r].size()
                            ? renderRichText(block.rows[r][col], c, false)
                            : QString();
                        rowCells.append(cellHtml);
                    }
                    rowsVar.append(QVariant(rowCells));
                }
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("table")},
                    {QStringLiteral("colCount"), int(colCount)},
                    {QStringLiteral("alignments"), alignments},
                    {QStringLiteral("weights"), weights},
                    {QStringLiteral("rows"), rowsVar}
                });
            } else if (block.kind == serialctl::ai::markup::Kind::Quote) {
                flushRich();
                QString inner;
                if (!block.children.empty()) {
                    inner = renderBlocks(block.children, c);
                } else {
                    for (size_t i = 0; i < block.lines.size(); ++i) {
                        if (i > 0) inner += QStringLiteral("<br/>");
                        inner += renderRichText(block.lines[i], c, false);
                    }
                }
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("quote")},
                    {QStringLiteral("alertTitle"), alertTitle(block.alert)},
                    {QStringLiteral("alertColor"), alertColor(block.alert, c)},
                    {QStringLiteral("html"), inner}
                });
            } else if (block.kind == serialctl::ai::markup::Kind::Math) {
                flushRich();
                QString mathLines;
                for (size_t i = 0; i < block.lines.size(); ++i) {
                    if (i > 0) mathLines += QLatin1Char('\n');
                    mathLines += QString::fromStdWString(block.lines[i].value);
                }
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("math")},
                    {QStringLiteral("text"), mathLines}
                });
            } else if (block.kind == serialctl::ai::markup::Kind::Details) {
                flushRich();
                QString inner;
                if (!block.children.empty()) {
                    inner = renderBlocks(block.children, c);
                } else {
                    for (size_t i = 0; i < block.lines.size(); ++i) {
                        if (i > 0) inner += QStringLiteral("<br/>");
                        inner += renderRichText(block.lines[i], c, false);
                    }
                }
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("details")},
                    {QStringLiteral("summary"), renderRichText(block.summary, c, false)},
                    {QStringLiteral("defaultOpen"), block.detailsOpen},
                    {QStringLiteral("html"), inner}
                });
            } else if (block.kind == serialctl::ai::markup::Kind::Rule) {
                flushRich();
                result.append(QVariantMap{
                    {QStringLiteral("type"), QStringLiteral("rule")}
                });
            } else {
                pendingRich.push_back(block);
            }
        }
        flushRich();
        return result;
    }

    Q_INVOKABLE QStringList highlightLines(const QStringList& lines, const QString& language,
                                           bool dark, bool christmas,
                                           const QString& searchQuery = QString(),
                                           int activeRow = -1, int activeCol = -1) const {
        QStringList out;
        out.reserve(lines.size());
        if (lines.isEmpty()) return out;
        const auto c = paletteFor(dark, christmas);
        const QString queryLower = searchQuery.toLower();
        if (language.isEmpty() || language == QStringLiteral("plain")) {
            for (int i = 0; i < lines.size(); ++i) {
                serialctl::ai::markup::Text t{lines[i].toStdWString(), {}, {}};
                out.append(renderCodeLineWithSearch(t, c, queryLower, i == activeRow ? activeCol : -1, dark));
            }
            return out;
        }
        size_t maxTicks = 2;
        for (const auto& line : lines) {
            size_t run = 0;
            for (const QChar ch : line) {
                if (ch == QLatin1Char('`')) {
                    if (++run > maxTicks) maxTicks = run;
                } else {
                    run = 0;
                }
            }
        }
        const QString fence(int(maxTicks + 1), QLatin1Char('`'));
        QString doc = fence + language + QLatin1Char('\n');
        for (int i = 0; i < lines.size(); ++i) {
            if (i > 0) doc += QLatin1Char('\n');
            doc += lines[i];
        }
        doc += QLatin1Char('\n') + fence;
        const auto blocks = serialctl::ai::markup::Parse(doc.toStdWString(), false, false);
        const std::vector<serialctl::ai::markup::Text>* parsed = nullptr;
        for (const auto& block : blocks) {
            if (block.kind == serialctl::ai::markup::Kind::Code) {
                parsed = &block.lines;
                break;
            }
        }
        for (int i = 0; i < lines.size(); ++i) {
            if (parsed && static_cast<size_t>(i) < parsed->size()) {
                out.append(renderCodeLineWithSearch((*parsed)[static_cast<size_t>(i)], c, queryLower,
                                                    i == activeRow ? activeCol : -1, dark));
            } else {
                serialctl::ai::markup::Text t{lines[i].toStdWString(), {}, {}};
                out.append(renderCodeLineWithSearch(t, c, queryLower, i == activeRow ? activeCol : -1, dark));
            }
        }
        return out;
    }

    Q_INVOKABLE QString languageForPath(const QString& path) const {
        const QFileInfo fi(path);
        const QString name = fi.fileName().toLower();
        if (name == QStringLiteral("cmakelists.txt") || name == QStringLiteral("makefile") || name.endsWith(QStringLiteral(".cmake")) || name.endsWith(QStringLiteral(".mk")))
            return QStringLiteral("cmake");
        const QString ext = fi.suffix().toLower();
        if (ext == QStringLiteral("c") || ext == QStringLiteral("h") || ext == QStringLiteral("cpp") ||
            ext == QStringLiteral("cc") || ext == QStringLiteral("cxx") || ext == QStringLiteral("hpp") || ext == QStringLiteral("hh"))
            return QStringLiteral("cpp");
        if (ext == QStringLiteral("qml") || ext == QStringLiteral("js") || ext == QStringLiteral("mjs") || ext == QStringLiteral("jsx"))
            return QStringLiteral("js");
        if (ext == QStringLiteral("ts") || ext == QStringLiteral("tsx")) return QStringLiteral("ts");
        if (ext == QStringLiteral("py")) return QStringLiteral("py");
        if (ext == QStringLiteral("sh") || ext == QStringLiteral("bash") || ext == QStringLiteral("zsh") ||
            ext == QStringLiteral("ps1") || ext == QStringLiteral("bat") || ext == QStringLiteral("cmd"))
            return QStringLiteral("bash");
        if (ext == QStringLiteral("json") || ext == QStringLiteral("jsonc")) return QStringLiteral("json");
        if (ext == QStringLiteral("yml") || ext == QStringLiteral("yaml")) return QStringLiteral("yaml");
        if (ext == QStringLiteral("ini") || ext == QStringLiteral("toml") || ext == QStringLiteral("cfg") || ext == QStringLiteral("conf"))
            return QStringLiteral("ini");
        if (ext == QStringLiteral("html") || ext == QStringLiteral("xml") || ext == QStringLiteral("qrc") || ext == QStringLiteral("svg"))
            return QStringLiteral("html");
        if (ext == QStringLiteral("css") || ext == QStringLiteral("scss")) return QStringLiteral("css");
        if (ext == QStringLiteral("sql")) return QStringLiteral("sql");
        if (ext == QStringLiteral("java")) return QStringLiteral("java");
        if (ext == QStringLiteral("cs")) return QStringLiteral("cs");
        if (ext == QStringLiteral("dts") || ext == QStringLiteral("dtsi")) return QStringLiteral("dts");
        if (ext == QStringLiteral("diff") || ext == QStringLiteral("patch")) return QStringLiteral("diff");
        return QStringLiteral("plain");
    }

    Q_INVOKABLE QVariantMap fileBadge(const QString& path, bool dark) const {
        const QFileInfo fi(path);
        const QString name = fi.fileName().toLower();
        const QString ext = fi.suffix().toLower();
        auto make = [](const char* label, const char* darkColor, const char* lightColor, bool isDark) {
            return QVariantMap{{QStringLiteral("label"), QString::fromLatin1(label)},
                               {QStringLiteral("color"), QString::fromLatin1(isDark ? darkColor : lightColor)}};
        };
        if (ext == QStringLiteral("h") || ext == QStringLiteral("hpp") || ext == QStringLiteral("hh"))
            return make("h", "#c792ea", "#7b2cbf", dark);
        if (ext == QStringLiteral("c"))
            return make("C", "#6ca0ff", "#1f4fd8", dark);
        if (ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") || ext == QStringLiteral("cxx"))
            return make("C++", "#6ca0ff", "#1f4fd8", dark);
        if (ext == QStringLiteral("qml"))
            return make("QML", "#56d684", "#16794b", dark);
        if (ext == QStringLiteral("py"))
            return make("PY", "#f5b951", "#b45309", dark);
        if (ext == QStringLiteral("sh") || ext == QStringLiteral("bash") || ext == QStringLiteral("ps1"))
            return make("SH", "#56d684", "#16794b", dark);
        if (ext == QStringLiteral("js") || ext == QStringLiteral("ts"))
            return make(ext == QStringLiteral("ts") ? "TS" : "JS", "#f5b951", "#b45309", dark);
        if (ext == QStringLiteral("json") || ext == QStringLiteral("yml") || ext == QStringLiteral("yaml") || ext == QStringLiteral("ini"))
            return make("CFG", "#82cfff", "#0f5ea8", dark);
        if (name == QStringLiteral("cmakelists.txt") || ext == QStringLiteral("cmake") || name == QStringLiteral("makefile"))
            return make("MK", "#f78c6c", "#b8431e", dark);
        if (ext == QStringLiteral("md") || ext == QStringLiteral("txt"))
            return make("MD", "#98989d", "#52635a", dark);
        return make("FILE", "#98989d", "#52635a", dark);
    }

    Q_INVOKABLE QString formatCommand(const QString& raw) const {
        QString s = raw;
        s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        s = s.trimmed();
        if (s.size() >= 2 && s.front() == QLatin1Char('\'') && s.back() == QLatin1Char('\'')) {
            QString inner = s.mid(1, s.size() - 2);
            inner.replace(QStringLiteral("'\\''"), QStringLiteral("'"));
            s = inner.trimmed();
        }
        return s;
    }

    Q_INVOKABLE QString commandSummary(const QString& raw) const {
        QString s = formatCommand(raw);
        const int nl = s.indexOf(QLatin1Char('\n'));
        if (nl >= 0) s = s.left(nl).trimmed() + QStringLiteral(" …");
        s = s.simplified();
        if (s.size() > 96) s = s.left(95) + QStringLiteral("…");
        return s;
    }

    Q_INVOKABLE void copyToClipboard(const QString& text) const {
        QString normalized = text;
        normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        normalized.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
        if (auto* cb = QGuiApplication::clipboard()) cb->setText(normalized);
    }
};

} // namespace serialctl::qt
