#pragma once
#include "QueuedConnection.h"
#include "Win32Helpers.h"
#include "json.hpp"
#include <cstdio>

namespace serialctl::qt {
// Called only on the owning terminal's command loop. The real serial queue
// arbitrates access with the notebook, remote users and file transfers.
class BoardEndpoint {
    using Json=nlohmann::json;
    std::string run_, owner_;
    static void send(const Json& msg) {
        auto line="BOARD "+msg.dump(-1,' ',false,Json::error_handler_t::replace)+"\n";
        std::fwrite(line.data(),1,line.size(),stderr);
        std::fflush(stderr);
    }
public:
    void handle(const Json& msg,QueuedConnection& queue,const DataCallback& display,bool macro) {
        const auto run=msg.value("run","");
        const auto op=msg.value("op","");
        const int seq=msg.value("seq",0);
        bool ok=false;
        std::wstring error;
        if (!run.empty() && op=="begin" && run_.empty() && !macro && queue.SupportsTransfer()) {
            const auto owner=msg.value("owner","");
            ok=queue.BeginTransfer(owner,[run,display](const Bytes& bytes) {
                for (size_t i=0; i<bytes.size();i+=4096) {
                    Bytes chunk(bytes.begin()+i,bytes.begin()+std::min(i+4096,bytes.size()));
                    send({{"op","rx"},{"run",run},{"bytes",chunk}});
                }
                display(bytes);
            },error);
            if (ok) { run_=run; owner_=owner; }
        } else if (!run_.empty() && run_==run && (op=="release" || msg.value("owner","")==owner_)) {
            if (op=="write") {
                const auto bytes=msg.at("bytes").get<Bytes>();
                if (!bytes.empty() && bytes.size()<=65536) ok=queue.SendTransfer(owner_,bytes,error);
            } else if (op=="end" || op=="release") {
                ok=queue.EndTransfer(owner_,error);
                owner_.clear();
                run_.clear();
            }
        } else if (op=="release" && run_.empty()) ok=true;
        if (error.empty() && !ok) error=L"串口忙、传输不受支持或工位独占标识已变化";
        send({{"run",run},{"op","ack"},{"released",run_.empty()},{"seq",seq},{"ok",ok},{"error",WideToMultiByte(error,CP_UTF8)}});
    }
};
}
