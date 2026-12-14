// Linked only into the offline board test executable, never into a shipped helper.
#if !defined(SERIALCTL_POWER_TESTING) || !defined(SERIALCTL_QT_BOARD_FIXTURE)
#error This fixture requires the simulated power service.
#endif
#include "SftpClient.h"
#include "TftpServer.h"
#include <filesystem>
#include <fstream>

namespace serialctl {
SftpClient::SftpClient(std::wstring,std::uint16_t,std::wstring,std::wstring) {}
bool SftpClient::Download(const std::wstring& remote,const std::wstring& local,
                          std::uint64_t expected,bool replace,std::wstring&,const SftpProgressCallback&,
                          const std::atomic_bool*,std::uint64_t) const {
    if (expected!=3 || remote.rfind(L"/tmp/serialctl-smoke-",0)!=0 || replace) return false;
    std::ofstream file(std::filesystem::path(local),std::ios::binary);
    file.write("abc",3);
    file.close();
    return file.good();
}
TftpServer::TftpServer(bool readOnly):readOnly_(readOnly) {}
TftpServer::~TftpServer()=default;
bool TftpServer::SetLocalRoot(const std::wstring& dir,std::wstring&) {
    return std::filesystem::exists(std::filesystem::path(dir)/L"firmware.bin");
}
std::vector<std::string> TftpServer::EnumerateLocalIps() { return {"192.0.2.2"}; }
bool TftpServer::Start(const std::string& ip,std::uint16_t port,std::wstring&) {
    return readOnly_ && ip=="192.0.2.2" && port==69;
}
void TftpServer::Stop() {}
}
