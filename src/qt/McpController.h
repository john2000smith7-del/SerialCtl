#pragma once
#include "AuditStore.h"
#include "LocalInterfaces.h"
#include "McpToolPolicy.h"
#include "McpSecurity.h"
#include "SessionList.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <functional>

namespace serialctl::qt {
class McpController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int port READ port NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool autoStart READ autoStart WRITE setAutoStart NOTIFY changed)
    Q_PROPERTY(bool readOnly READ readOnly WRITE setReadOnly NOTIFY changed)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY changed)
    Q_PROPERTY(QString activeToken READ activeToken NOTIFY changed)
    Q_PROPERTY(int sessionCount READ sessionCount NOTIFY changed)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString preferredAddress READ preferredAddress NOTIFY changed)
    Q_PROPERTY(int preferredPort READ preferredPort NOTIFY changed)
    SessionList& sessions_;
    QSettings* settings_;
    QProcess worker_;
    QTimer deadline_;
    int port_ = 0, nextId_ = 0;
    bool stopping_ = false;
    bool autoStart_ = true;
    bool readOnly_ = false;
    bool restartAfterStop_ = false;
    bool customBind_ = false;
    bool nextStartCustom_ = true;
    int sessionCount_ = 0;
    QString status_;
    QString bindIp_;
    QString activeToken_;
    QString cachedToken_;
    QString preferredAddress_;
    int preferredPort_ = 7080, requestedPort_ = 7080;
    QByteArray last_;
    std::function<QJsonObject(const QString&, const QJsonObject&)> extraExecutor_;
    std::function<bool(const QString&, const QJsonObject&, std::function<void(QJsonObject)>)> asyncExecutor_;
    std::function<QJsonObject()> powerContextProvider_;
    std::function<QJsonObject()> uiStatusProvider_;

    static constexpr const char* kTokenPurpose = "SerialCtl.Qt.MCP.Token.v1";

    static bool validToken(const QString& token) {
        return token.contains(QRegularExpression(QStringLiteral("\\A[A-Za-z0-9._~-]{16,128}\\z")));
    }

    QString tokenFilePath() const {
        if (!settings_) return {};
        const QFileInfo info(settings_->fileName());
        if (info.fileName().isEmpty()) return {};
        return info.absolutePath() + QStringLiteral("/mcp-token.dat");
    }

    QString loadSavedToken() const {
        const auto path = tokenFilePath();
        if (path.isEmpty()) return {};
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        const auto blob = file.read(16384);
        if (blob.isEmpty()) return {};
        const auto plain = unprotectLocalSecret(blob, kTokenPurpose);
        const auto text = QString::fromLatin1(plain);
        return validToken(text) ? text : QString();
    }

    void saveToken(const QString& token) {
        if (!validToken(token)) return;
        cachedToken_ = token;
        const auto path = tokenFilePath();
        if (path.isEmpty()) return;
        const auto blob = protectLocalSecret(token.toLatin1(), kTokenPurpose);
        if (blob.isEmpty()) return;
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.write(blob) == blob.size()) file.commit();
    }

    static QString makeRandomToken() {
        QByteArray raw(16, Qt::Uninitialized);
        auto* rng = QRandomGenerator::system();
        for (int i = 0; i < raw.size(); i += 4) {
            const quint32 value = rng->generate();
            raw[i] = char(value & 0xff);
            raw[i + 1] = char((value >> 8) & 0xff);
            raw[i + 2] = char((value >> 16) & 0xff);
            raw[i + 3] = char((value >> 24) & 0xff);
        }
        return QString::fromLatin1(raw.toHex());
    }

    int ensureSessionNumericId(TerminalSession* item) {
        if (!item) return 0;
        if (!item->property("mcpId").isValid()) item->setProperty("mcpId", ++nextId_);
        return item->property("mcpId").toInt();
    }

    QString ensureSessionId(TerminalSession* item) {
        const int id = ensureSessionNumericId(item);
        return id > 0 ? QStringLiteral("session-%1").arg(id) : QString();
    }

    TerminalSession* findSession(const QString& id, int* outRow = nullptr) {
        if (outRow) *outRow = -1;
        if (id.isEmpty()) {
            const int row = sessions_.selected();
            if (row < 0 || row >= sessions_.rowCount()) return nullptr;
            if (outRow) *outRow = row;
            return sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
        }
        for (int row = 0; row < sessions_.rowCount(); ++row) {
            auto* item = sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
            if (!item || item->address().isEmpty()) continue;
            if (ensureSessionId(item) == id) {
                if (outRow) *outRow = row;
                return item;
            }
        }
        return nullptr;
    }

    TerminalSession* findSshSession(const QString& id) {
        if (!id.isEmpty()) {
            auto* item = findSession(id);
            return (item && item->ssh() && item->connected()) ? item : nullptr;
        }
        if (auto* selected = findSession(QString()); selected && selected->ssh() && selected->connected())
            return selected;
        for (int row = 0; row < sessions_.rowCount(); ++row) {
            auto* item = sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
            if (item && item->ssh() && item->connected()) return item;
        }
        return nullptr;
    }

    static bool validRemotePath(const QString& path, bool allowRoot = true) {
        if (path.isEmpty() || !path.startsWith(QLatin1Char('/')) || path.toUtf8().size() > 4096) return false;
        if (!allowRoot && path == QStringLiteral("/")) return false;
        for (QChar ch : path)
            if (ch.unicode() < 32 || ch.unicode() == 127) return false;
        return true;
    }

    static QString normalizeChmodMode(const QJsonValue& value) {
        if (value.isString()) {
            const QString s = value.toString().trimmed();
            if (s.contains(QRegularExpression(QStringLiteral("\\A[0-7]{3,4}\\z")))) return s;
            return {};
        }
        if (value.isDouble()) {
            const double d = value.toDouble(-1.0);
            const int bits = int(d);
            if (d == double(bits) && bits >= 0 && bits <= 0777)
                return QStringLiteral("%1").arg(bits, 4, 8, QLatin1Char('0'));
        }
        return {};
    }

    QJsonArray sessionRowsJson() {
        QJsonArray rows;
        const int activeRow = sessions_.selected();
        for (int row = 0; row < sessions_.rowCount(); ++row) {
            auto* item = sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
            if (!item || item->address().isEmpty()) continue;
            ensureSessionId(item);
            auto summary = item->mcpSummary(item->property("mcpId").toInt());
            summary[QStringLiteral("active")] = (row == activeRow);
            rows.append(summary);
        }
        return rows;
    }

    static bool decodeHex(const QString& hex, QByteArray& out) {
        QString compact;
        compact.reserve(hex.size());
        for (QChar ch : hex) {
            if (ch.isSpace()) continue;
            compact.append(ch);
        }
        if (compact.isEmpty() || (compact.size() % 2) != 0 || compact.size() > 131072) return false;
        out.clear();
        out.reserve(compact.size() / 2);
        for (int i = 0; i < compact.size(); i += 2) {
            bool ok = false;
            const int val = compact.mid(i, 2).toInt(&ok, 16);
            if (!ok) return false;
            out.append(char(val));
        }
        return true;
    }

    QJsonObject executeTool(const QString& method, const QJsonObject& args) {
        if (method == QStringLiteral("internal.power_context")) {
            return powerContextProvider_ ? powerContextProvider_()
                                         : QJsonObject{{QStringLiteral("testUnlocked"), false},
                                                       {QStringLiteral("selectedChannels"), QJsonArray{}}};
        }
        if (method == QStringLiteral("session.list")) {
            const auto rows = sessionRowsJson();
            QString selectedId;
            if (auto* cur = findSession({})) selectedId = ensureSessionId(cur);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("selected"), selectedId},
                    {QStringLiteral("sessions"), rows}};
        }
        if (method == QStringLiteral("session.connect_serial")) {
            const int prevRow = sessions_.selected();
            const bool preserve = args.value(QStringLiteral("preserveSelection")).toBool(false);
            const QString port = args.value(QStringLiteral("port")).toString().trimmed();
            const int baud = args.value(QStringLiteral("baudRate")).toInt(115200);
            const int bits = args.value(QStringLiteral("dataBits")).toInt(8);
            const int parity = args.value(QStringLiteral("parity")).toInt(0);
            const int stop = args.value(QStringLiteral("stopBits")).toInt(0);
            const int flow = args.value(QStringLiteral("flowControl")).toInt(0);
            auto* item = sessions_.openSerialByName(port, baud, bits, parity, stop, flow, 3, 0, false);
            if (!item) return {{QStringLiteral("error"), QStringLiteral("串口参数无效或端口名错误")}};
            if (preserve && prevRow >= 0 && prevRow < sessions_.rowCount()) sessions_.select(prevRow);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()}};
        }
        if (method == QStringLiteral("session.connect_shared_serial")) {
            const int prevRow = sessions_.selected();
            const bool preserve = args.value(QStringLiteral("preserveSelection")).toBool(false);
            const QString host = args.value(QStringLiteral("host")).toString().trimmed();
            const int port = args.value(QStringLiteral("port")).toInt(7000);
            const QString remoteCom = args.value(QStringLiteral("remoteCom")).toString().trimmed();
            const QString instance = args.value(QStringLiteral("instance")).toString().trimmed();
            auto* item = sessions_.openSharedByParams(host, port, remoteCom, instance, 3, 0, false);
            if (!item) return {{QStringLiteral("error"), QStringLiteral("远程共享串口参数无效")}};
            if (preserve && prevRow >= 0 && prevRow < sessions_.rowCount()) sessions_.select(prevRow);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()}};
        }
        if (method == QStringLiteral("session.connect_ssh")) {
            const int prevRow = sessions_.selected();
            const bool preserve = args.value(QStringLiteral("preserveSelection")).toBool(false);
            const QString host = args.value(QStringLiteral("host")).toString().trimmed();
            const int port = args.value(QStringLiteral("port")).toInt(22);
            const QString user = args.value(QStringLiteral("username")).toString().trimmed();
            const QString password = args.value(QStringLiteral("password")).toString();
            if (host.isEmpty() || host.startsWith('-') || port < 1 || port > 65535 || user.isEmpty())
                return {{QStringLiteral("error"), QStringLiteral("SSH 主机、端口或用户名无效")}};
            const int before = sessions_.rowCount();
            const bool save = args.value(QStringLiteral("save")).toBool(password.isEmpty());
            sessions_.openSsh(host, port, user, password, save, nullptr);
            if (sessions_.rowCount() <= before)
                return {{QStringLiteral("error"), QStringLiteral("无法创建 SSH 会话")}};
            auto* item = sessions_.current();
            if (preserve && prevRow >= 0 && prevRow < sessions_.rowCount()) sessions_.select(prevRow);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()}};
        }
        if (method == QStringLiteral("session.connect_telnet")) {
            const int prevRow = sessions_.selected();
            const bool preserve = args.value(QStringLiteral("preserveSelection")).toBool(false);
            const QString host = args.value(QStringLiteral("host")).toString().trimmed();
            const int port = args.value(QStringLiteral("port")).toInt(23);
            if (host.isEmpty() || host.startsWith('-') || port < 1 || port > 65535)
                return {{QStringLiteral("error"), QStringLiteral("Telnet 主机或端口无效")}};
            const int before = sessions_.rowCount();
            sessions_.openTelnet(host, port);
            if (sessions_.rowCount() <= before)
                return {{QStringLiteral("error"), QStringLiteral("无法创建 Telnet 会话")}};
            auto* item = sessions_.current();
            if (preserve && prevRow >= 0 && prevRow < sessions_.rowCount()) sessions_.select(prevRow);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()}};
        }
        if (method == QStringLiteral("session.connect_cmd")) {
            const int prevRow = sessions_.selected();
            const bool preserve = args.value(QStringLiteral("preserveSelection")).toBool(false);
            const int before = sessions_.rowCount();
            sessions_.openCmd();
            if (sessions_.rowCount() <= before)
                return {{QStringLiteral("error"), QStringLiteral("无法创建 CMD 会话")}};
            auto* item = sessions_.current();
            if (preserve && prevRow >= 0 && prevRow < sessions_.rowCount()) sessions_.select(prevRow);
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()}};
        }
        if (method == QStringLiteral("session.switch")) {
            int row = -1;
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString(), &row);
            if (!item || row < 0) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            sessions_.select(row);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("session.reconnect")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            if (item->boardOwned()) return {{QStringLiteral("error"), QStringLiteral("板卡测试正在占用该会话")}};
            if (item->connected() || item->connecting())
                return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                        {QStringLiteral("note"), QStringLiteral("会话已连接或正在连接")}};
            item->reconnect();
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("session.disconnect")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            if (item->boardOwned()) return {{QStringLiteral("error"), QStringLiteral("板卡测试正在占用该会话")}};
            item->disconnectSession();
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("session.close")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            const auto info = sessions_.cardInfo(item);
            const auto err = sessions_.cardAction(item, info.value(QStringLiteral("stamp")).toString(),
                                                  QStringLiteral("close"), {}, true);
            if (!err.isEmpty()) return {{QStringLiteral("error"), err}};
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), args.value(QStringLiteral("sessionId")).toString()}};
        }
        if (method == QStringLiteral("session.disconnect_all")) {
            const auto info = sessions_.groupInfo();
            const auto err = sessions_.groupAction(info.value(QStringLiteral("stamp")).toString(), true, true);
            if (!err.isEmpty()) return {{QStringLiteral("error"), err}};
            return {{QStringLiteral("ok"), true}};
        }
        if (method == QStringLiteral("terminal.screen")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            item->flushOutput();
            const auto& m = item->model();
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("connected"), item->connected()},
                    {QStringLiteral("columns"), m.Columns()},
                    {QStringLiteral("rows"), m.Rows()},
                    {QStringLiteral("text"), QString::fromStdWString(m.PlainText(false))}};
        }
        if (method == QStringLiteral("terminal.read")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            item->flushOutput();
            const auto& m = item->model();
            int effectiveCount = int(m.DisplayLineCount());
            while (effectiveCount > 0 && m.LineText(size_t(effectiveCount - 1)).empty()) --effectiveCount;
            const int limit = qBound(1, args.value(QStringLiteral("lines")).toInt(200), 2000);
            int start = std::max(0, effectiveCount - limit);
            if (args.contains(QStringLiteral("after"))) {
                const int after = args.value(QStringLiteral("after")).toInt(0);
                if (after >= 0 && after <= effectiveCount) {
                    start = std::max(after, effectiveCount - limit);
                }
            }
            QStringList out;
            out.reserve(std::max(0, effectiveCount - start));
            for (int i = start; i < effectiveCount; ++i) out.append(QString::fromStdWString(m.LineText(size_t(i))));
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("totalLines"), effectiveCount},
                    {QStringLiteral("cursor"), effectiveCount},
                    {QStringLiteral("returnedLines"), out.size()},
                    {QStringLiteral("text"), out.join(QLatin1Char('\n'))}};
        }
        if (method == QStringLiteral("terminal.observe")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            item->flushOutput();
            const auto& m = item->model();
            int effectiveCount = int(m.DisplayLineCount());
            while (effectiveCount > 0 && m.LineText(size_t(effectiveCount - 1)).empty()) --effectiveCount;
            const int limit = qBound(1, args.value(QStringLiteral("lines")).toInt(80), 500);
            int start = std::max(0, effectiveCount - limit);
            const bool hasAfter = args.contains(QStringLiteral("after"));
            const int after = hasAfter ? args.value(QStringLiteral("after")).toInt(0) : -1;
            if (hasAfter && after >= 0 && after <= effectiveCount) {
                start = std::max(after, effectiveCount - limit);
            }
            QStringList out;
            out.reserve(std::max(0, effectiveCount - start));
            for (int i = start; i < effectiveCount; ++i) out.append(QString::fromStdWString(m.LineText(size_t(i))));
            const QString currentLine = effectiveCount > 0
                ? QString::fromStdWString(m.LineText(size_t(effectiveCount - 1)))
                : QString();
            const int mode = item->ssh() ? 0 : item->localSerial() ? 1 : item->serial() ? 3 : item->cmd() ? 4 : 2;
            static const char* const kinds[] = {"ssh", "serial", "telnet", "remoteSerial", "cmd"};
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("address"), item->address()},
                    {QStringLiteral("kind"), QString::fromLatin1(kinds[mode])},
                    {QStringLiteral("connected"), item->connected()},
                    {QStringLiteral("totalLines"), effectiveCount},
                    {QStringLiteral("cursor"), effectiveCount},
                    {QStringLiteral("hasNewOutput"), hasAfter ? (effectiveCount > after) : (effectiveCount > 0)},
                    {QStringLiteral("returnedLines"), out.size()},
                    {QStringLiteral("currentLine"), currentLine},
                    {QStringLiteral("text"), out.join(QLatin1Char('\n'))}};
        }
        if (method == QStringLiteral("terminal.send_text")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->connected()) return {{QStringLiteral("error"), QStringLiteral("会话不存在或未连接")}};
            const QString text = args.value(QStringLiteral("text")).toString();
            const QByteArray utf8 = text.toUtf8();
            if (utf8.isEmpty() || utf8.size() > 65536)
                return {{QStringLiteral("error"), QStringLiteral("发送文本不能为空且不超过 65536 字节")}};
            if (item->cmd()) item->insertCmd(text);
            else item->sendText(utf8);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("bytes"), utf8.size()}};
        }
        if (method == QStringLiteral("terminal.send_bytes")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->connected()) return {{QStringLiteral("error"), QStringLiteral("会话不存在或未连接")}};
            if (item->cmd()) return {{QStringLiteral("error"), QStringLiteral("CMD 会话不支持原始十六进制字节发送")}};
            QByteArray raw;
            if (!decodeHex(args.value(QStringLiteral("hex")).toString(), raw))
                return {{QStringLiteral("error"), QStringLiteral("十六进制字节格式无效")}};
            item->send(raw);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("bytes"), raw.size()}};
        }
        if (method == QStringLiteral("terminal.send_key")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->connected()) return {{QStringLiteral("error"), QStringLiteral("会话不存在或未连接")}};
            const QString key = args.value(QStringLiteral("key")).toString().trimmed();
            const QString lower = key.toLower();
            if (lower == QStringLiteral("enter") || lower == QStringLiteral("return")) {
                if (item->cmd()) item->cmdKey(Qt::Key_Return, QStringLiteral("\r"), Qt::NoModifier);
                else item->sendEnter();
            } else if (lower == QStringLiteral("ctrl+c")) {
                if (item->cmd()) item->cmdKey(Qt::Key_C, {}, Qt::ControlModifier);
                else item->send(QByteArray(1, '\x03'));
            } else if (lower.startsWith(QStringLiteral("ctrl+")) && lower.size() == 6 &&
                       lower.at(5) >= QLatin1Char('a') && lower.at(5) <= QLatin1Char('z')) {
                if (item->cmd()) return {{QStringLiteral("error"), QStringLiteral("CMD 仅支持 Enter 与 Ctrl+C")}};
                item->send(QByteArray(1, char(lower.at(5).toLatin1() - 'a' + 1)));
            } else {
                if (item->cmd()) return {{QStringLiteral("error"), QStringLiteral("CMD 仅支持 Enter 与 Ctrl+C")}};
                static const QHash<QString, std::string> named{
                    {QStringLiteral("tab"), "Tab"}, {QStringLiteral("escape"), "Escape"},
                    {QStringLiteral("esc"), "Escape"}, {QStringLiteral("backspace"), "Backspace"},
                    {QStringLiteral("delete"), "Delete"}, {QStringLiteral("up"), "Up"},
                    {QStringLiteral("down"), "Down"}, {QStringLiteral("left"), "Left"},
                    {QStringLiteral("right"), "Right"}, {QStringLiteral("home"), "Home"},
                    {QStringLiteral("end"), "End"}, {QStringLiteral("pageup"), "PageUp"},
                    {QStringLiteral("pagedown"), "PageDown"}
                };
                if (!named.contains(lower))
                    return {{QStringLiteral("error"), QStringLiteral("不支持的按键名：%1").arg(key)}};
                const auto seq = item->model().KeySequence(named.value(lower), 0);
                if (seq.empty()) return {{QStringLiteral("error"), QStringLiteral("无法生成按键序列")}};
                item->send(QByteArray::fromStdString(seq));
            }
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("key"), key}};
        }
        if (method == QStringLiteral("terminal.command")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->connected()) return {{QStringLiteral("error"), QStringLiteral("会话不存在或未连接")}};
            const QString cmd = args.value(QStringLiteral("command")).toString();
            if (cmd.toUtf8().size() > 65536)
                return {{QStringLiteral("error"), QStringLiteral("命令内容过长")}};
            if (item->cmd()) {
                item->insertCmd(cmd + QStringLiteral("\r\n"));
            } else {
                if (!cmd.isEmpty()) item->sendText(cmd.toUtf8());
                item->sendEnter();
            }
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("command"), cmd}};
        }
        if (method == QStringLiteral("terminal.clear")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            item->clearScreen();
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("terminal.settings")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("会话不存在")}};
            int encoding = item->encoding();
            int ending = item->ending();
            bool echo = item->localEcho();
            bool mutate = false;
            if (args.contains(QStringLiteral("codePage"))) {
                const int cp = args.value(QStringLiteral("codePage")).toInt(-1);
                if (cp == 65001) encoding = 0;
                else if (cp == 936) encoding = 1;
                else if (cp == 20936) encoding = 2;
                else if (cp == 0) encoding = 3;
                else return {{QStringLiteral("error"), QStringLiteral("不支持的 codePage（可选 65001/936/20936/0）")}};
                mutate = true;
            }
            if (args.contains(QStringLiteral("lineEnding"))) {
                ending = args.value(QStringLiteral("lineEnding")).toInt(-1);
                mutate = true;
            }
            if (args.contains(QStringLiteral("echo"))) {
                echo = args.value(QStringLiteral("echo")).toBool();
                mutate = true;
            }
            if (mutate && !item->setTextOptions(encoding, ending, echo))
                return {{QStringLiteral("error"), QStringLiteral("无法应用终端选项（会话可能繁忙或参数不适用）")}};
            static constexpr int pages[] = {65001, 936, 20936, 0};
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("encoding"), item->encoding()},
                    {QStringLiteral("detectedEncoding"), item->detectedEncoding()},
                    {QStringLiteral("codePage"), pages[qBound(0, item->encoding(), 3)]},
                    {QStringLiteral("lineEnding"), item->ending()},
                    {QStringLiteral("echo"), item->localEcho()}};
        }
        if (method == QStringLiteral("sftp.list")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            const QString path = args.value(QStringLiteral("path")).toString().trimmed();
            if (!path.isEmpty()) {
                const bool isHome = path == QStringLiteral("~") || path.startsWith(QStringLiteral("~/"));
                if (!isHome && !validRemotePath(path, true))
                    return {{QStringLiteral("error"), QStringLiteral("远端目录路径无效，请使用绝对路径或 ~/ 路径")}};
                if (path != item->sftp().value(QStringLiteral("path")).toString())
                    item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpNavigate")}, {QStringLiteral("target"), path}});
            }
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("sftp"), QJsonObject::fromVariantMap(item->sftp())},
                    {QStringLiteral("files"), QJsonArray::fromVariantList(item->files())}};
        }
        if (method == QStringLiteral("sftp.cd")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString path = args.value(QStringLiteral("path")).toString().trimmed();
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            const bool isHome = path == QStringLiteral("~") || path.startsWith(QStringLiteral("~/"));
            if (path.isEmpty() || (!isHome && !validRemotePath(path, true)))
                return {{QStringLiteral("error"), QStringLiteral("目录路径无效，请使用绝对路径或 ~/ 路径")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpNavigate")}, {QStringLiteral("target"), path}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("path"), path}};
        }
        if (method == QStringLiteral("sftp.mkdir")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString remotePath = args.value(QStringLiteral("remotePath")).toString().trimmed();
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (!validRemotePath(remotePath, false))
                return {{QStringLiteral("error"), QStringLiteral("远端目录路径无效（须为非根目录的绝对路径）")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpMkdir")}, {QStringLiteral("remotePath"), remotePath}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)}, {QStringLiteral("remotePath"), remotePath}};
        }
        if (method == QStringLiteral("sftp.rename")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString oldPath = args.value(QStringLiteral("oldPath")).toString().trimmed();
            const QString newPath = args.value(QStringLiteral("newPath")).toString().trimmed();
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (!validRemotePath(oldPath, false) || !validRemotePath(newPath, false))
                return {{QStringLiteral("error"), QStringLiteral("远端源路径或目标路径无效")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpRename")},
                              {QStringLiteral("oldPath"), oldPath}, {QStringLiteral("newPath"), newPath}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("oldPath"), oldPath}, {QStringLiteral("newPath"), newPath}};
        }
        if (method == QStringLiteral("sftp.delete")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString remotePath = args.value(QStringLiteral("remotePath")).toString().trimmed();
            if (!args.value(QStringLiteral("confirm")).toBool(false))
                return {{QStringLiteral("error"), QStringLiteral("删除远端文件或目录必须显式传 confirm=true")}};
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (!validRemotePath(remotePath, false))
                return {{QStringLiteral("error"), QStringLiteral("远端删除路径无效（禁止删除根目录或非法路径）")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpDelete")},
                              {QStringLiteral("remotePath"), remotePath},
                              {QStringLiteral("directory"), args.value(QStringLiteral("directory")).toBool(false)}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)}, {QStringLiteral("remotePath"), remotePath}};
        }
        if (method == QStringLiteral("sftp.chmod")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString remotePath = args.value(QStringLiteral("remotePath")).toString().trimmed();
            const QString mode = normalizeChmodMode(args.value(QStringLiteral("mode")));
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (!validRemotePath(remotePath, false))
                return {{QStringLiteral("error"), QStringLiteral("远端文件路径无效")}};
            if (mode.isEmpty())
                return {{QStringLiteral("error"), QStringLiteral("权限格式无效（需 3-4 位八进制字符串或 0..511 整数）")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpChmod")},
                              {QStringLiteral("remotePath"), remotePath}, {QStringLiteral("mode"), mode}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("remotePath"), remotePath}, {QStringLiteral("mode"), mode}};
        }
        if (method == QStringLiteral("sftp.upload")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString localPath = args.value(QStringLiteral("localPath")).toString().trimmed();
            QString remotePath = args.value(QStringLiteral("remotePath")).toString().trimmed();
            const bool allowOverwrite = args.value(QStringLiteral("allowOverwrite")).toBool(false);
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            const QFileInfo localInfo(localPath);
            if (localPath.isEmpty() || !localInfo.exists() || !localInfo.isFile())
                return {{QStringLiteral("error"), QStringLiteral("本地源文件不存在或不是普通文件")}};
            if (!validRemotePath(remotePath, true))
                return {{QStringLiteral("error"), QStringLiteral("远端目标路径无效（须为绝对路径）")}};
            QString remoteDir = remotePath;
            const QString leaf = localInfo.fileName();
            if (!leaf.isEmpty() && remoteDir.endsWith(QLatin1Char('/') + leaf)) {
                remoteDir.chop(leaf.size() + 1);
                if (remoteDir.isEmpty()) remoteDir = QStringLiteral("/");
            }
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpUpload")},
                              {QStringLiteral("local"), localInfo.absoluteFilePath()},
                              {QStringLiteral("remote"), remoteDir},
                              {QStringLiteral("replace"), allowOverwrite}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("localPath"), localInfo.absoluteFilePath()},
                    {QStringLiteral("remoteDirectory"), remoteDir}};
        }
        if (method == QStringLiteral("sftp.download")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const QString remotePath = args.value(QStringLiteral("remotePath")).toString().trimmed();
            const QString localPath = args.value(QStringLiteral("localPath")).toString().trimmed();
            const bool allowOverwrite = args.value(QStringLiteral("allowOverwrite")).toBool(false);
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (!validRemotePath(remotePath, false))
                return {{QStringLiteral("error"), QStringLiteral("远端源文件路径无效")}};
            if (localPath.isEmpty())
                return {{QStringLiteral("error"), QStringLiteral("本地目标文件路径不能为空")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("mcpDownload")},
                              {QStringLiteral("remote"), remotePath},
                              {QStringLiteral("local"), localPath},
                              {QStringLiteral("replace"), allowOverwrite}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("queued"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("remotePath"), remotePath}, {QStringLiteral("localPath"), localPath}};
        }
        if (method == QStringLiteral("sftp.transfers")) {
            const QString sid = args.value(QStringLiteral("sessionId")).toString();
            if (!sid.isEmpty()) {
                auto* item = findSshSession(sid);
                if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
                return {{QStringLiteral("ok"), true},
                        {QStringLiteral("sessionId"), ensureSessionId(item)},
                        {QStringLiteral("tasks"), QJsonArray::fromVariantList(item->sftp().value(QStringLiteral("tasks")).toList())}};
            }
            QJsonArray all;
            for (int row = 0; row < sessions_.rowCount(); ++row) {
                auto* item = sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
                if (!item || !item->ssh() || !item->connected()) continue;
                const QString id = ensureSessionId(item);
                for (const auto& v : item->sftp().value(QStringLiteral("tasks")).toList()) {
                    auto obj = QJsonObject::fromVariantMap(v.toMap());
                    obj[QStringLiteral("sessionId")] = id;
                    all.append(obj);
                }
            }
            return {{QStringLiteral("ok"), true}, {QStringLiteral("tasks"), all}};
        }
        if (method == QStringLiteral("sftp.cancel_transfer")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            const qint64 transferId = qint64(args.value(QStringLiteral("transferId")).toDouble(0));
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            if (transferId <= 0) return {{QStringLiteral("error"), QStringLiteral("无效的传输任务 ID")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("cancel")}, {QStringLiteral("number"), transferId}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("transferId"), transferId}};
        }
        if (method == QStringLiteral("sftp.clear_transfers")) {
            auto* item = findSshSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("未找到已连接的 SSH 会话")}};
            item->fileAction({{QStringLiteral("op"), QStringLiteral("clear")}});
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("xfer.status")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("ok"), true}, {QStringLiteral("transfer"), QJsonObject{}}};
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("transfer"), QJsonObject::fromVariantMap(item->transfer())}};
        }
        if (method == QStringLiteral("xfer.start")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->serial() || !item->connected())
                return {{QStringLiteral("error"), QStringLiteral("未找到已连接的串口会话")}};
            if (!item->transfer().value(QStringLiteral("supported")).toBool())
                return {{QStringLiteral("error"), QStringLiteral("该串口连接不支持文件传输")}};
            if (item->transferring() || item->running())
                return {{QStringLiteral("error"), QStringLiteral("当前串口正忙于其他传输或命令发送")}};
            const QString proto = args.value(QStringLiteral("protocol")).toString().trimmed().toLower();
            const int protoIdx = proto == QStringLiteral("raw") ? 0
                : proto == QStringLiteral("xmodem") ? 1
                : proto == QStringLiteral("ymodem") ? 2
                : proto == QStringLiteral("zmodem") ? 3 : -1;
            if (protoIdx < 0)
                return {{QStringLiteral("error"), QStringLiteral("不支持的串口传输协议（可选 raw/xmodem/ymodem/zmodem）")}};
            const QString dir = args.value(QStringLiteral("direction")).toString().trimmed().toLower();
            if (dir != QStringLiteral("send") && dir != QStringLiteral("receive"))
                return {{QStringLiteral("error"), QStringLiteral("传输方向必须为 send 或 receive")}};
            const bool isReceive = (dir == QStringLiteral("receive"));
            const QString filePath = args.value(QStringLiteral("filePath")).toString().trimmed();
            if (filePath.isEmpty())
                return {{QStringLiteral("error"), QStringLiteral("文件路径 filePath 不能为空")}};
            const QFileInfo fi(filePath);
            if (!isReceive && (!fi.exists() || !fi.isFile()))
                return {{QStringLiteral("error"), QStringLiteral("本地源文件不存在：%1").arg(filePath)}};
            if (isReceive && !fi.isAbsolute())
                return {{QStringLiteral("error"), QStringLiteral("接收文件路径必须是本地绝对路径")}};
            const qint64 expectedSize = qint64(
                args.contains(QStringLiteral("expectedSize")) ? args.value(QStringLiteral("expectedSize")).toDouble(0)
                : args.contains(QStringLiteral("expectedBytes")) ? args.value(QStringLiteral("expectedBytes")).toDouble(0)
                : args.value(QStringLiteral("length")).toDouble(0));
            if (expectedSize < 0 || expectedSize > 4294967296LL)
                return {{QStringLiteral("error"), QStringLiteral("expectedSize 超出有效范围")}};
            item->transferAction(QStringLiteral("start"), fi.absoluteFilePath(), protoIdx, isReceive,
                                 (isReceive && protoIdx < 2) ? expectedSize : 0);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("started"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("protocol"), proto}, {QStringLiteral("direction"), dir},
                    {QStringLiteral("filePath"), fi.absoluteFilePath()}};
        }
        if (method == QStringLiteral("xfer.finish_raw")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->serial()) return {{QStringLiteral("error"), QStringLiteral("未找到活动串口会话")}};
            item->transferAction(QStringLiteral("finish"));
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("xfer.cancel")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->serial()) return {{QStringLiteral("error"), QStringLiteral("未找到活动串口会话")}};
            item->transferAction(QStringLiteral("cancel"));
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("log.status")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("ok"), true}, {QStringLiteral("logging"), false}};
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("logging"), item->logging()},
                    {QStringLiteral("tracing"), item->tracing()},
                    {QStringLiteral("exporting"), item->exporting()},
                    {QStringLiteral("label"), item->logLabel()}};
        }
        if (method == QStringLiteral("log.start")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            const QString filePath = args.value(QStringLiteral("filePath")).toString().trimmed();
            if (!item || !item->connected())
                return {{QStringLiteral("error"), QStringLiteral("未找到已连接的目标会话")}};
            if (filePath.isEmpty() || !QFileInfo(filePath).isAbsolute())
                return {{QStringLiteral("error"), QStringLiteral("日志路径 filePath 必须是绝对路径")}};
            if (item->logging())
                return {{QStringLiteral("ok"), true}, {QStringLiteral("alreadyLogging"), true},
                        {QStringLiteral("sessionId"), ensureSessionId(item)}};
            if (!item->startLog(filePath))
                return {{QStringLiteral("error"), QStringLiteral("无法启动持续日志保存，请检查路径权限或是否被占用")}};
            return {{QStringLiteral("ok"), true}, {QStringLiteral("logging"), true},
                    {QStringLiteral("sessionId"), ensureSessionId(item)},
                    {QStringLiteral("filePath"), QFileInfo(filePath).absoluteFilePath()}};
        }
        if (method == QStringLiteral("log.stop")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (!item) return {{QStringLiteral("error"), QStringLiteral("目标会话不存在")}};
            item->stopLog();
            return {{QStringLiteral("ok"), true}, {QStringLiteral("logging"), false},
                    {QStringLiteral("sessionId"), ensureSessionId(item)}};
        }
        if (method == QStringLiteral("macro.stop")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            if (item) item->stopSelection();
            else {
                for (int r = 0; r < sessions_.rowCount(); ++r) {
                    if (auto* s = sessions_.data(sessions_.index(r), Qt::UserRole).value<TerminalSession*>())
                        s->stopSelection();
                }
            }
            return {{QStringLiteral("ok"), true}};
        }
        if (method == QStringLiteral("macro.status")) {
            auto* item = findSession(args.value(QStringLiteral("sessionId")).toString());
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), item ? ensureSessionId(item) : QString()},
                    {QStringLiteral("running"), item && item->running()},
                    {QStringLiteral("status"), item ? item->status() : QString()}};
        }
        if (method == QStringLiteral("ui.status")) {
            QJsonObject base = uiStatusProvider_ ? uiStatusProvider_() : QJsonObject{};
            base[QStringLiteral("ok")] = true;
            base[QStringLiteral("sessionCount")] = sessions_.rowCount();
            base[QStringLiteral("mcpActive")] = active();
            base[QStringLiteral("mcpReadOnly")] = readOnly_;
            base[QStringLiteral("mcpEndpoint")] = endpoint();
            return base;
        }
        if (extraExecutor_) return extraExecutor_(method, args);
        return {{QStringLiteral("error"), QStringLiteral("Unsupported Qt MCP operation: %1").arg(method)}};
    }

    void publish() {
        if (!port_ || stopping_) return;
        const auto rows = sessionRowsJson();
        auto data = QJsonDocument(rows).toJson(QJsonDocument::Compact) + '\n';
        if (data != last_) {
            if (worker_.write(data) != data.size()) { stop(); return; }
            last_ = data;
            if (sessionCount_ != rows.size()) {
                sessionCount_ = rows.size();
                emit changed();
            }
        }
    }

    bool startInternal(int port, QString address, QString token, bool userSelected) {
        if (active() || port < 0 || port > 65535) return false;
        const bool local = address == QStringLiteral("127.0.0.1");
        if (!interfaces().contains(address) || (!local && !validToken(token))) {
            status_ = tr("监听地址或访问令牌无效");
            emit changed();
            return false;
        }
        nextStartCustom_ = userSelected;
        bindIp_ = address;
        requestedPort_ = port;
        activeToken_ = local ? QString() : token;
        if (!local) saveToken(token);
        auto env = QProcessEnvironment::systemEnvironment();
        AuditStore::attach(worker_, env, true);
        worker_.setProcessEnvironment(env);
        status_ = tr("正在启动…");
        last_.clear();
        deadline_.start(10000);
        TerminalSession::launch(worker_, {QStringLiteral("--mcp-server"), QString::number(port),
                                          address, readOnly_ ? QStringLiteral("ro") : QStringLiteral("rw")});
        auto initial = local ? QByteArray("\n") : token.toLatin1() + '\n';
        if (worker_.write(initial) != initial.size()) stop();
        initial.fill(0);
        emit changed();
        return true;
    }

public:
    explicit McpController(SessionList& sessions, QSettings* settings = nullptr)
        : sessions_(sessions), settings_(settings) {
        const auto available = interfaces();
        const auto outbound = available.isEmpty() ? QStringLiteral("127.0.0.1") : available.first();
        preferredAddress_ = outbound;
        if (settings_) {
            customBind_ = settings_->value("mcp/customBind", false).toBool();
            const auto address = settings_->value("mcp/bindAddress").toString();
            if (customBind_ && available.contains(address)) preferredAddress_ = address;
            else customBind_ = false;
            bool valid = false;
            const int port = settings_->value("mcp/port", 7080).toInt(&valid);
            if (valid && port >= 0 && port <= 65535) preferredPort_ = port;
            autoStart_ = settings_->value("mcp/autoStart", true).toBool();
            readOnly_ = settings_->value("mcp/readOnly", false).toBool();
        }
        connect(&sessions_, &SessionList::availabilityChanged, this, &McpController::publish);
        connect(&sessions_, &SessionList::rowsRemoved, this, &McpController::publish);
        connect(&sessions_, &SessionList::modelReset, this, &McpController::publish);
        deadline_.setSingleShot(true);
        connect(&deadline_, &QTimer::timeout, this, [this] { worker_.kill(); });
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto message = QJsonDocument::fromJson(worker_.readLine()).object();
                if (message.contains(QStringLiteral("rpc"))) {
                    const qint64 seq = message.value(QStringLiteral("rpc")).toVariant().toLongLong();
                    const QString method = message.value(QStringLiteral("method")).toString();
                    const QJsonObject args = message.value(QStringLiteral("args")).toObject();
                    auto sendReply = [this, seq](const QJsonObject& result) {
                        const auto line = QJsonDocument(QJsonObject{
                            {QStringLiteral("rpcReply"), seq},
                            {QStringLiteral("result"), result}
                        }).toJson(QJsonDocument::Compact) + '\n';
                        if (worker_.state() == QProcess::Running) worker_.write(line);
                    };
                    if (asyncExecutor_ && asyncExecutor_(method, args, sendReply)) continue;
                    sendReply(executeTool(method, args));
                    continue;
                }
                if (message.contains(QStringLiteral("auditCleared"))) {
                    AuditStore::ack(worker_, message[QStringLiteral("auditCleared")].toBool());
                    continue;
                }
                const int announced = message[QStringLiteral("port")].toInt();
                if (stopping_ || !active() || port_ || announced <= 0 || announced > 65535 ||
                    (requestedPort_ && announced != requestedPort_)) continue;
                deadline_.stop();
                port_ = announced;
                preferredAddress_ = bindIp_;
                preferredPort_ = requestedPort_;
                status_ = tr("运行中");
                if (settings_) {
                    customBind_ = nextStartCustom_ && (bindIp_ != defaultAddress());
                    settings_->setValue("mcp/customBind", customBind_);
                    settings_->setValue("mcp/bindAddress", preferredAddress_);
                    settings_->setValue("mcp/port", preferredPort_);
                    settings_->sync();
                }
                publish();
                emit changed();
            }
        });
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                deadline_.stop();
                stopping_ = false;
                restartAfterStop_ = false;
                activeToken_.clear();
                status_ = tr("无法启动 MCP 助手");
                emit changed();
            }
        });
        connect(&worker_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code) {
            deadline_.stop();
            const bool shouldRestart = restartAfterStop_;
            const QString prevBind = bindIp_;
            const int prevPort = requestedPort_;
            const bool prevCustom = nextStartCustom_;
            const QString prevToken = activeToken_;
            restartAfterStop_ = false;
            port_ = sessionCount_ = 0;
            last_.clear();
            activeToken_.clear();
            status_ = stopping_ ? tr("已停止") : code == 3 ? tr("监听失败，请检查端口是否占用") : tr("MCP 助手已退出");
            stopping_ = false;
            emit changed();
            if (shouldRestart && !prevBind.isEmpty()) {
                startInternal(prevPort, prevBind, prevBind == QStringLiteral("127.0.0.1") ? QString() : prevToken, prevCustom);
            }
        });
    }
    ~McpController() override {
        restartAfterStop_ = false;
        stopAndWait(2000);
    }

    void setExtraExecutor(std::function<QJsonObject(const QString&, const QJsonObject&)> fn) {
        extraExecutor_ = std::move(fn);
    }
    void setAsyncExecutor(std::function<bool(const QString&, const QJsonObject&, std::function<void(QJsonObject)>)> fn) {
        asyncExecutor_ = std::move(fn);
    }
    void setPowerContextProvider(std::function<QJsonObject()> fn) {
        powerContextProvider_ = std::move(fn);
    }
    void setUiStatusProvider(std::function<QJsonObject()> fn) {
        uiStatusProvider_ = std::move(fn);
    }

    TerminalSession* sessionForMcpId(const QString& id) { return findSession(id); }
    int sessionNumericId(TerminalSession* item) { return ensureSessionNumericId(item); }
    QString mcpIdForSession(TerminalSession* item) { return ensureSessionId(item); }
    QJsonArray connectedSessionsJson(TerminalSession* selectedMonitor = nullptr) {
        QJsonArray rows;
        const int activeRow = sessions_.selected();
        for (int row = 0; row < sessions_.rowCount(); ++row) {
            auto* item = sessions_.data(sessions_.index(row), Qt::UserRole).value<TerminalSession*>();
            if (!item || item->address().isEmpty() || !item->connected()) continue;
            const int id = ensureSessionNumericId(item);
            auto summary = item->mcpSummary(id);
            summary[QStringLiteral("sessionId")] = QStringLiteral("session-%1").arg(id);
            summary[QStringLiteral("address")] = item->address();
            summary[QStringLiteral("active")] = (row == activeRow);
            summary[QStringLiteral("selected")] = (item == selectedMonitor);
            rows.append(summary);
        }
        return rows;
    }

    QJsonObject invokeTool(const QString& method, const QJsonObject& args) {
        const std::string name = method.toStdString();
        if (!mcpAllowedTool(name, readOnly_)) {
            return {{QStringLiteral("error"),
                     readOnly_ ? tr("MCP 服务当前处于仅只读模式，已拒绝写入操作：%1").arg(method)
                               : tr("当前不支持或未开放该 MCP 工具：%1").arg(method)}};
        }
        if (method == QStringLiteral("app.health")) {
            return {{QStringLiteral("ok"), true}, {QStringLiteral("serviceRunning"), active()}, {QStringLiteral("guiRunning"), true}};
        }
        if (method == QStringLiteral("app.status")) {
            return {{QStringLiteral("ok"), true}, {QStringLiteral("serviceRunning"), active()}, {QStringLiteral("guiRunning"), true},
                    {QStringLiteral("readOnly"), readOnly_}, {QStringLiteral("endpoint"), endpoint()}};
        }
        if (method == QStringLiteral("app.service_status")) {
            return {{QStringLiteral("ok"), true}, {QStringLiteral("serviceRunning"), active()},
                    {QStringLiteral("autoStart"), autoStart_}, {QStringLiteral("bindIp"), bindIp_},
                    {QStringLiteral("port"), port_}, {QStringLiteral("readOnly"), readOnly_}};
        }
        if (method == QStringLiteral("session.ports")) {
            QJsonArray ports;
            const auto names = sessions_.portNames();
            const auto labels = sessions_.ports();
            for (int i = 0; i < names.size(); ++i) {
                ports.append(QJsonObject{
                    {QStringLiteral("port"), names.at(i)},
                    {QStringLiteral("friendlyName"), i < labels.size() ? labels.at(i) : names.at(i)}
                });
            }
            return {{QStringLiteral("ok"), true}, {QStringLiteral("ports"), ports}};
        }
        return executeTool(method, args);
    }

    int port() const { return port_; }
    bool active() const { return worker_.state() != QProcess::NotRunning; }
    bool autoStart() const { return autoStart_; }
    void setAutoStart(bool enabled) {
        if (autoStart_ == enabled) return;
        autoStart_ = enabled;
        if (settings_) {
            settings_->setValue("mcp/autoStart", autoStart_);
            settings_->sync();
        }
        emit changed();
    }
    bool readOnly() const { return readOnly_; }
    void setReadOnly(bool enabled) {
        if (readOnly_ == enabled) return;
        readOnly_ = enabled;
        if (settings_) {
            settings_->setValue("mcp/readOnly", readOnly_);
            settings_->sync();
        }
        emit changed();
        if (active() && !stopping_) {
            restartAfterStop_ = true;
            stop();
        }
    }
    bool stopping() const { return stopping_; }
    int sessionCount() const { return sessionCount_; }
    QString endpoint() const {
        return port_ && !stopping_ ? QStringLiteral("http://%1:%2/mcp").arg(bindIp_).arg(port_) : QString();
    }
    QString activeToken() const { return active() && !stopping_ ? activeToken_ : QString(); }
    QString status() const { return status_; }
    QString preferredAddress() const { return preferredAddress_; }
    int preferredPort() const { return preferredPort_; }
    Q_INVOKABLE QStringList interfaces() const { return prioritizedIpv4Interfaces(); }
    Q_INVOKABLE QString defaultAddress() const { return defaultOutboundIpv4(); }

    Q_INVOKABLE QString ensureToken() {
        if (validToken(activeToken_)) return activeToken_;
        if (validToken(cachedToken_)) return cachedToken_;
        const auto saved = loadSavedToken();
        if (validToken(saved)) {
            cachedToken_ = saved;
            return saved;
        }
        const auto created = makeRandomToken();
        saveToken(created);
        return created;
    }
    Q_INVOKABLE QString regenerateToken() {
        const auto created = makeRandomToken();
        saveToken(created);
        return created;
    }

    Q_INVOKABLE QString clientConfigJson() const {
        const QString url = endpoint();
        if (url.isEmpty()) return {};
        QJsonObject entry{{QStringLiteral("url"), url}};
        if (bindIp_ != QStringLiteral("127.0.0.1") && !activeToken_.isEmpty()) {
            entry[QStringLiteral("headers")] = QJsonObject{
                {QStringLiteral("Authorization"), QStringLiteral("Bearer ") + activeToken_}
            };
        }
        const QJsonObject root{{QStringLiteral("mcpServers"), QJsonObject{{QStringLiteral("serialctl"), entry}}}};
        return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }

    Q_INVOKABLE QVariantList toolCatalog() const {
        auto item = [](const char* name, const QString& desc, const char* kind) {
            return QVariantMap{{QStringLiteral("name"), QString::fromLatin1(name)},
                               {QStringLiteral("desc"), desc},
                               {QStringLiteral("kind"), QString::fromLatin1(kind)}};
        };
        auto group = [](const QString& title, const QVariantList& tools) {
            return QVariantMap{{QStringLiteral("title"), title}, {QStringLiteral("tools"), tools}};
        };
        return {
            group(QStringLiteral("连接与会话管理"), {
                item("session.list", QStringLiteral("查看全部活动会话与连接状态"), "read"),
                item("session.ports", QStringLiteral("枚举本机可用 COM 串口"), "read"),
                item("session.connect_serial", QStringLiteral("打开本地 COM 串口连接"), "write"),
                item("session.connect_shared_serial", QStringLiteral("连接远端共享串口实例"), "write"),
                item("session.connect_ssh", QStringLiteral("新建 SSH 终端连接（复用已存凭据）"), "write"),
                item("session.connect_telnet", QStringLiteral("新建 Telnet 终端连接"), "write"),
                item("session.connect_cmd", QStringLiteral("打开本地 CMD 终端"), "write"),
                item("session.switch", QStringLiteral("切换当前活动会话卡片"), "write"),
                item("session.reconnect", QStringLiteral("重连已断开的会话"), "write"),
                item("session.disconnect", QStringLiteral("断开指定活动会话"), "write"),
                item("session.close", QStringLiteral("关闭并移除会话卡片"), "write"),
                item("session.disconnect_all", QStringLiteral("断开全部活动会话"), "write")
            }),
            group(QStringLiteral("终端读写与控制"), {
                item("terminal.screen", QStringLiteral("读取当前终端屏幕内容与尺寸"), "read"),
                item("terminal.read", QStringLiteral("按行数读取终端历史输出"), "read"),
                item("terminal.send_text", QStringLiteral("发送文本（遵守当前会话编码）"), "write"),
                item("terminal.send_bytes", QStringLiteral("发送原始十六进制字节流"), "write"),
                item("terminal.send_key", QStringLiteral("发送 Enter / Ctrl+C / 方向键等"), "write"),
                item("terminal.command", QStringLiteral("发送命令行并自动追加换行"), "write"),
                item("terminal.clear", QStringLiteral("清空当前终端屏幕"), "write"),
                item("terminal.settings", QStringLiteral("查询或切换编码、换行与回显"), "write"),
                item("cmd.exec", QStringLiteral("免开 CMD 卡片直接在本机 cmd.exe 执行单行命令"), "write"),
                item("ps.exec", QStringLiteral("免开终端卡片直接在本机 PowerShell 执行命令或脚本"), "write")
            }),
            group(QStringLiteral("AI 界面与实时终端"), {
                item("ai.status", QStringLiteral("查询当前 AI 卡片状态与已选实时终端"), "read"),
                item("ai.list_terminals", QStringLiteral("列出 AI 实时终端选择栏可用连接"), "read"),
                item("ai.select_terminal", QStringLiteral("切换 AI 右侧实时终端（不切换左侧卡片）"), "write"),
                item("ai.switch_tab", QStringLiteral("切换 AI 右侧标签（终端 / 修改 / 命令执行）"), "write"),
                item("ai.send", QStringLiteral("向内置 AI 发送提示词"), "write"),
                item("ai.stop", QStringLiteral("停止当前内置 AI 回复生成"), "write")
            }),
            group(QStringLiteral("命令笔记与宏"), {
                item("macro.list", QStringLiteral("读取当前命令笔记与间隔设置"), "read"),
                item("macro.status", QStringLiteral("查询命令序列执行状态"), "read"),
                item("macro.set_document", QStringLiteral("更新命令笔记文档内容"), "write"),
                item("macro.run", QStringLiteral("在指定会话执行命令笔记"), "write"),
                item("macro.stop", QStringLiteral("停止正在执行的命令序列"), "write")
            }),
            group(QStringLiteral("文件传输（TFTP / SFTP / 串口）"), {
                item("tftp.status", QStringLiteral("查询 TFTP 状态、IP 与文件数"), "read"),
                item("tftp.list", QStringLiteral("列出 TFTP 目录下的文件"), "read"),
                item("tftp.start", QStringLiteral("启动 TFTP 文件传输服务（支持上传/下载）"), "write"),
                item("tftp.stop", QStringLiteral("停止 TFTP 服务"), "write"),
                item("sftp.list", QStringLiteral("查看 SSH 会话当前 SFTP 目录"), "read"),
                item("sftp.cd", QStringLiteral("切换 SFTP 远程目录"), "write"),
                item("sftp.mkdir", QStringLiteral("在远端 SFTP 创建目录"), "write"),
                item("sftp.rename", QStringLiteral("重命名或移动远端 SFTP 文件/目录"), "write"),
                item("sftp.delete", QStringLiteral("删除远端 SFTP 文件/目录（需 confirm=true）"), "write"),
                item("sftp.chmod", QStringLiteral("修改远端 SFTP 文件权限（八进制）"), "write"),
                item("sftp.upload", QStringLiteral("上传本地文件到远端 SFTP 目录"), "write"),
                item("sftp.download", QStringLiteral("从远端 SFTP 下载文件到本地"), "write"),
                item("sftp.transfers", QStringLiteral("查询 SFTP 传输任务队列"), "read"),
                item("sftp.cancel_transfer", QStringLiteral("取消指定 SFTP 传输任务"), "write"),
                item("sftp.clear_transfers", QStringLiteral("清理已完成的 SFTP 传输记录"), "write"),
                item("xfer.status", QStringLiteral("查询串口文件传输进度与状态"), "read"),
                item("xfer.start", QStringLiteral("启动串口文件传输（RAW / XMODEM / YMODEM / ZMODEM）"), "write"),
                item("xfer.finish_raw", QStringLiteral("结束串口 RAW 原始接收"), "write"),
                item("xfer.cancel", QStringLiteral("取消当前串口文件传输"), "write")
            }),
            group(QStringLiteral("电源受控操作"), {
                item("power.get", QStringLiteral("查询本地/远程电源状态与已勾选通道"), "read"),
                item("power.output", QStringLiteral("开关已勾选通道（需本机解锁 Test）"), "guarded"),
                item("power.action", QStringLiteral("查询电源异步动作状态与通道读回"), "read")
            }),
            group(QStringLiteral("应用与诊断状态"), {
                item("app.status", QStringLiteral("查询 SerialCtl 运行状态"), "read"),
                item("app.health", QStringLiteral("检查 MCP 服务健康状态"), "read"),
                item("app.service_status", QStringLiteral("查询 MCP 监听地址与权限模式"), "read"),
                item("log.status", QStringLiteral("查询当前会话日志记录状态"), "read"),
                item("log.start", QStringLiteral("开启持续日志保存（断连重连自动续写）"), "write"),
                item("log.stop", QStringLiteral("停止持续日志保存"), "write"),
                item("ui.status", QStringLiteral("查询当前主题与会话数量"), "read")
            })
        };
    }

    Q_INVOKABLE void startAuto() {
        if (!autoStart_ || active()) return;
        const auto available = interfaces();
        const auto outbound = available.isEmpty() ? QStringLiteral("127.0.0.1") : available.first();
        QString address = (customBind_ && available.contains(preferredAddress_)) ? preferredAddress_ : outbound;
        preferredAddress_ = address;
        nextStartCustom_ = customBind_;
        if (address == QStringLiteral("127.0.0.1"))
            startInternal(preferredPort_, address, {}, customBind_);
        else
            startInternal(preferredPort_, address, ensureToken(), customBind_);
    }
    Q_INVOKABLE void start(int port, QString address = QStringLiteral("127.0.0.1"), QString token = {}) {
        startInternal(port, std::move(address), std::move(token), true);
    }
    Q_INVOKABLE void stop() {
        if (!active() || stopping_) return;
        stopping_ = true;
        status_ = tr("正在停止…");
        worker_.closeWriteChannel();
        deadline_.start(2500);
        emit changed();
    }
    void stopAndWait(int timeoutMs = 2000) {
        restartAfterStop_ = false;
        stop();
        if (active() && !worker_.waitForFinished(timeoutMs)) {
            worker_.kill();
            worker_.waitForFinished(1000);
        }
    }
signals:
    void changed();
};
} // namespace serialctl::qt
