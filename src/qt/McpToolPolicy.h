#pragma once
#include <string>

namespace serialctl::qt {

inline bool mcpReadOnlyTool(const std::string& name) {
    return name == "app.health" || name == "app.status" || name == "app.service_status" ||
           name == "session.list" || name == "session.ports" ||
           name == "terminal.screen" || name == "terminal.read" || name == "terminal.observe" ||
           name == "ai.status" || name == "ai.list_terminals" ||
           name == "macro.list" || name == "macro.status" ||
           name == "tftp.status" || name == "tftp.list" ||
           name == "sftp.list" || name == "sftp.transfers" || name == "xfer.status" ||
           name == "power.get" || name == "power.action" ||
           name == "log.status" || name == "ui.status";
}

inline bool mcpWriteTool(const std::string& name) {
    return name == "session.connect_serial" || name == "session.connect_shared_serial" ||
           name == "session.connect_ssh" || name == "session.connect_telnet" || name == "session.connect_cmd" ||
           name == "session.switch" || name == "session.reconnect" || name == "session.disconnect" ||
           name == "session.close" || name == "session.disconnect_all" ||
           name == "terminal.send_text" || name == "terminal.send_bytes" || name == "terminal.send_key" ||
           name == "terminal.command" || name == "terminal.clear" || name == "terminal.settings" ||
           name == "cmd.exec" || name == "ps.exec" ||
           name == "ai.select_terminal" || name == "ai.switch_tab" || name == "ai.send" || name == "ai.stop" ||
           name == "macro.set_document" || name == "macro.run" || name == "macro.stop" ||
           name == "tftp.start" || name == "tftp.stop" ||
           name == "sftp.cd" || name == "sftp.mkdir" || name == "sftp.rename" || name == "sftp.delete" ||
           name == "sftp.chmod" || name == "sftp.upload" || name == "sftp.download" ||
           name == "sftp.cancel_transfer" || name == "sftp.clear_transfers" ||
           name == "xfer.start" || name == "xfer.finish_raw" || name == "xfer.cancel" ||
           name == "log.start" || name == "log.stop" ||
           name == "power.output";
}

inline bool mcpAllowedTool(const std::string& name, bool readOnly) {
    return mcpReadOnlyTool(name) || (!readOnly && mcpWriteTool(name));
}

} // namespace serialctl::qt
