#include "XferFixture.h"
#include "SharedSerialConnection.h"
#include "FilePaths.h"
#include "XferEngine.h"
#include <fstream>
#include <filesystem>
#include <iostream>
using namespace serialctl;
static void Check(bool ok,const char* note){if(!ok)throw std::runtime_error(note);}
static void Write(const std::wstring& path,const Bytes& bytes) {
    std::ofstream out(std::filesystem::path(path),std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    if(!out)throw std::runtime_error("fixture source write");
}
namespace {
struct ManualWire final:IConnection {
    std::atomic_bool connected{false};
    bool blockWrite=false;
    DataCallback incoming;
    HANDLE begun=CreateEventW(nullptr,TRUE,FALSE,nullptr),writing=CreateEventW(nullptr,TRUE,FALSE,nullptr),
           cancelled=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::atomic_uint leases{0},releases{0};
    ~ManualWire(){Stop();CloseHandle(begun);CloseHandle(writing);CloseHandle(cancelled);}
    bool SupportsTransfer()const override{return true;}
    bool Start(DataCallback callback,StatusCallback,std::wstring&)override{incoming=std::move(callback);connected=true;return true;}
    void Stop()override{connected=false;SetEvent(cancelled);}
    bool IsConnected()const override{return connected;}
    bool Send(const Bytes&,std::wstring&)override{
        SetEvent(writing);
        if(blockWrite)WaitForSingleObject(cancelled,5000);
        return connected&&WaitForSingleObject(cancelled,0)!=WAIT_OBJECT_0;
    }
    bool BeginTransferWire(const std::string&,std::wstring&)override{++leases;ResetEvent(cancelled);SetEvent(begun);return true;}
    bool EndTransferWire(const std::string&,std::wstring&)override{++releases;return true;}
    void CancelTransferWire(const std::string&)override{SetEvent(cancelled);}
};
void WaitDone(xfer::TransferController& controller) {
    const auto deadline=GetTickCount64()+3000;
    while(controller.Busy()&&GetTickCount64()<deadline)Sleep(1);
    Check(!controller.Busy(),"controller cleanup exceeded 3 seconds");
    controller.Shutdown();
}
void EdgeCases(const std::wstring& folder) {
    for(int scenario=0;scenario<4;++scenario) {
        auto owned=std::make_unique<ManualWire>();auto* wire=owned.get();
        wire->blockWrite=scenario==1;
        auto queue=std::make_shared<QueuedConnection>(std::move(owned));
        Bytes ordinary;std::mutex ordinaryMutex;std::wstring error;
        Check(queue->Start([&](const Bytes& b){std::lock_guard<std::mutex> lock(ordinaryMutex);ordinary.insert(ordinary.end(),b.begin(),b.end());},{},error),"edge queue start");
        const auto path=folder+L"\\边界-"+std::to_wstring(scenario)+L".bin";
        xfer::TransferController controller;
        Check(controller.EngineLabel()==L"内置原生引擎","default engine label must identify built-in native engine");
        xfer::TransferController::Request request;
        request.session=10;request.source=L"controlled manual wire";request.path=path;request.connection=queue;
        request.options.protocol=xfer::Protocol::Raw;
        request.options.direction=scenario==1?xfer::Direction::Send:xfer::Direction::Receive;
        const Bytes original(1025,0xe4);
        if(scenario==1||scenario==3)Write(path,original);
        Check(controller.Start(std::move(request),error),"edge controller start");
        if(scenario==3) {
            WaitDone(controller);
            Check(!controller.State().success&&wire->leases==0,"existing destination must fail before acquiring serial");
            std::ifstream in(std::filesystem::path(path),std::ios::binary);
            Check(Bytes((std::istreambuf_iterator<char>(in)),{})==original,"existing receive file changed");
        } else {
            Check(WaitForSingleObject(wire->begun,2000)==WAIT_OBJECT_0,"edge transfer really acquired");
            if(scenario==0) {
                wire->incoming(original);
                controller.FinishRawReceive();
                wire->incoming(Bytes{'T','A','I','L'});
                WaitDone(controller);
                const auto state=controller.State();
                Check(state.success&&state.bytes==original.size()&&state.rawReceiveCutoff==original.size(),"manual finish must commit exactly bytes accepted at click");
                Check(state.engineLabel==L"内置原生引擎","snapshot engine label");
                std::ifstream in(std::filesystem::path(path),std::ios::binary);
                Check(Bytes((std::istreambuf_iterator<char>(in)),{})==original,"manual finish lost or appended bytes");
                std::lock_guard<std::mutex> lock(ordinaryMutex);
                Check(ordinary==Bytes({'T','A','I','L'}),"post-cutoff terminal bytes must return exactly once");
            } else if(scenario==1) {
                Check(WaitForSingleObject(wire->writing,2000)==WAIT_OBJECT_0,"cancel case must hold actual write");
                const auto start=GetTickCount64();controller.Cancel();
                Check(GetTickCount64()-start<100,"cancel acceptance blocked behind writer");
                WaitDone(controller);
                Check(controller.State().cancelled&&!controller.State().success,"cancelled write reported success");
            } else {
                wire->Stop();
                WaitDone(controller);
                Check(!controller.State().success,"disconnected receive reported success");
                Check(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES,"failed receive committed destination");
                Check(controller.State().partial.empty(),"empty partial file must be removed");
            }
            Check(!queue->TransferActive()&&wire->releases==1,"edge cleanup must release transfer ownership exactly once");
        }
        queue->Stop();DeleteFileW(path.c_str());
        std::cout<<"PASS native edge="<<scenario<<" (manual finish / blocked-write cancel / disconnect / no overwrite)"<<std::endl;
    }
}
void DisconnectedRemoteLease() {
    testing::XferGateway gateway;std::wstring error;
    Check(gateway.Start(xfer::Protocol::Raw,xfer::Direction::Receive,Bytes(4096,'x'),25900,25950,error),"disconnect gateway");
    auto connection=std::make_shared<QueuedConnection>(std::make_unique<SharedSerialConnection>(
        L"127.0.0.1",static_cast<std::uint16_t>(gateway.Port()),L"COM77"));
    Check(connection->Start({}, {},error),"disconnect remote connection");
    Check(connection->BeginTransfer("disconnect-owner",[](const Bytes&){},error)&&gateway.Busy(),"remote actually owns wire before disconnect");
    connection->Stop();
    const auto deadline=GetTickCount64()+3000;
    while(gateway.Busy()&&GetTickCount64()<deadline)Sleep(1);
    Check(!gateway.Busy(),"remote disconnect left a serial lease behind");
    auto next=std::make_shared<QueuedConnection>(std::make_unique<SharedSerialConnection>(
        L"127.0.0.1",static_cast<std::uint16_t>(gateway.Port()),L"COM77"));
    Check(next->Start({}, {},error)&&next->BeginTransfer("new-owner",[](const Bytes&){},error),"later remote owner cannot acquire released wire");
    Check(next->EndTransfer("new-owner",error)&&!gateway.Busy(),"later owner release");
    next->Stop();
    std::cout<<"PASS remote disconnect releases ownership and a later client can acquire"<<std::endl;
}

void ExternalCliEngineExtension(const std::wstring& folder) {
    const std::wstring selfExe = ModuleFilePath();
    Bytes payload(2049);
    for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<std::uint8_t>((i * 97 + 3) & 255);

    testing::XferGateway gateway;
    std::wstring error;
    Check(gateway.Start(xfer::Protocol::Ymodem, xfer::Direction::Send, payload, 25900, 25950, error), "ext cli gateway");
    auto remote = std::make_unique<SharedSerialConnection>(L"127.0.0.1", static_cast<std::uint16_t>(gateway.Port()), L"COM77");
    auto queue = std::make_shared<QueuedConnection>(std::move(remote));
    Check(queue->Start({}, {}, error) && queue->SupportsTransfer(), "ext cli queue start");

    xfer::TransferController controller;
    controller.SetEnginePath(selfExe);
    Check(controller.EngineLabel().find(L"外部 CLI 引擎") != std::wstring::npos, "external engine label");

    xfer::TransferController::Request request;
    request.session = 42;
    request.source = L"external CLI COM77";
    request.path = folder + L"\\ext-cli-rx.bin";
    request.options.protocol = xfer::Protocol::Ymodem;
    request.options.direction = xfer::Direction::Receive;
    request.options.timeoutMs = 1500;
    request.options.retries = 4;
    request.connection = queue;
    request.engineArguments = L"--test-external-engine";
    const auto rxPath = request.path;
    Check(controller.Start(std::move(request), error), "start external CLI engine");

    const auto deadline = GetTickCount64() + 10000;
    while (controller.Busy() && GetTickCount64() < deadline) Sleep(10);
    Check(!controller.Busy(), "external CLI engine timeout");
    const auto state = controller.State();
    Check(state.success && state.bytes == payload.size() && state.peerAcknowledged, "external CLI engine YMODEM receive");
    Check(state.engineLabel.find(L"外部 CLI 引擎") != std::wstring::npos, "snapshot reflects external CLI engine");
    std::ifstream in(std::filesystem::path(rxPath), std::ios::binary);
    Bytes actual((std::istreambuf_iterator<char>(in)), {});
    Check(actual == payload, "external CLI received bytes match");
    controller.Shutdown();
    controller.SetEnginePath(L"");
    Check(controller.EngineLabel() == L"内置原生引擎", "cleared engine path restores built-in engine");
    queue->Stop();
    DeleteFileW(rxPath.c_str());

    // Verify same-directory auto-detection of serialctl-xfer-engine.exe in an isolated temp folder.
    namespace fs = std::filesystem;
    const fs::path autoDir = fs::path(folder) / L"autodetect";
    fs::create_directories(autoDir);
    const fs::path copiedTest = autoDir / L"transfer_controller_test.exe";
    const fs::path copiedExt = autoDir / xfer::ExternalXferEngineName;
    fs::copy_file(fs::path(selfExe), copiedTest, fs::copy_options::overwrite_existing);
    fs::copy_file(fs::path(selfExe), copiedExt, fs::copy_options::overwrite_existing);
    std::wstring cmd = QuoteCommandLineArgument(copiedTest.wstring()) + L" --test-autodetect-child";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    Check(CreateProcessW(copiedTest.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                         autoDir.c_str(), &si, &pi) != FALSE, "launch autodetect probe");
    CloseHandle(pi.hThread);
    Check(WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0, "autodetect probe finished");
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    Check(exitCode == 0, "same-directory serialctl-xfer-engine.exe auto-detection failed");
    std::error_code ec;
    fs::remove_all(autoDir, ec);
    std::cout << "PASS external CLI engine extension + same-dir auto-detection\n";
}

void AbnormalEngineExitAndShutdownCleanup(const std::wstring& folder) {
    const std::wstring selfExe = ModuleFilePath();
    // 1. Crash mid-transfer on Receive & Send -> lease released, 0-byte partial removed, error surfaced
    for (int dir = 0; dir < 2; ++dir) {
        auto owned = std::make_unique<ManualWire>();
        auto* wire = owned.get();
        auto queue = std::make_shared<QueuedConnection>(std::move(owned));
        std::wstring error;
        Check(queue->Start({}, {}, error), "crash queue start");
        const auto path = folder + L"\\crash-" + std::to_wstring(dir) + L".bin";
        if (dir == 0) Write(path, Bytes(512, 0xAB));

        xfer::TransferController controller;
        xfer::TransferController::Request request;
        request.session = 50 + dir;
        request.source = L"crash wire";
        request.path = path;
        request.connection = queue;
        request.options.protocol = xfer::Protocol::Ymodem;
        request.options.direction = dir == 0 ? xfer::Direction::Send : xfer::Direction::Receive;
        request.enginePath = selfExe;
        request.engineArguments = L"--test-crash-engine";

        Check(controller.Start(std::move(request), error), "start crashing engine");
        WaitDone(controller);
        const auto state = controller.State();
        Check(!state.success && !state.cancelled, "crashed engine must not report success or cancelled");
        Check(state.note.find(L"77") != std::wstring::npos, "crashed engine exit code must be reported");
        Check(!queue->TransferActive() && wire->releases == 1, "crashed engine must release serial lease exactly once");
        if (dir == 1) {
            Check(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES, "crashed receive must not commit destination");
            Check(state.partial.empty(), "crashed receive 0-byte partial must be deleted");
        }
        queue->Stop();
        DeleteFileW(path.c_str());
    }

    // 2. Shutdown() called directly while subprocess engine is actively running -> orderly termination
    {
        auto owned = std::make_unique<ManualWire>();
        auto* wire = owned.get();
        auto queue = std::make_shared<QueuedConnection>(std::move(owned));
        std::wstring error;
        Check(queue->Start({}, {}, error), "shutdown queue start");
        const auto path = folder + L"\\shutdown-active.bin";

        xfer::TransferController controller;
        xfer::TransferController::Request request;
        request.session = 99;
        request.source = L"shutdown wire";
        request.path = path;
        request.connection = queue;
        request.options.protocol = xfer::Protocol::Ymodem;
        request.options.direction = xfer::Direction::Receive;

        Check(controller.Start(std::move(request), error), "start active subprocess for Shutdown()");
        Check(WaitForSingleObject(wire->begun, 2000) == WAIT_OBJECT_0, "active subprocess acquired serial");
        const auto t0 = GetTickCount64();
        controller.Shutdown();
        Check(GetTickCount64() - t0 < 2000, "Shutdown() must terminate active engine promptly");
        Check(!controller.Busy(), "controller must not be busy after Shutdown()");
        Check(!queue->TransferActive() && wire->releases == 1, "Shutdown() must release serial lease");
        Check(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES, "Shutdown() must not commit destination");
        Check(controller.State().partial.empty(), "Shutdown() must clean up 0-byte partial file");
        queue->Stop();
    }
    std::cout << "PASS abnormal engine exit cleanup + active Shutdown() orderly reclamation\n";
}

int RunCrashEngineFixture() {
    using namespace serialctl::xfer;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    EngineMsgType type{};
    Bytes payload;
    if (!ReadEngineFrame(in, type, payload) || type != EngineMsgType::Start) return 2;
    EngineStartPayload start;
    if (!DecodeStartPayload(payload, start)) return 3;
    EngineReadyPayload ready;
    ready.totalBytes = start.direction == Direction::Send ? 512 : start.expectedReceiveBytes;
    if (start.direction == Direction::Receive) {
        const std::wstring target = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(start.pathUtf8.data()),
                                                    start.pathUtf8.size(), CP_UTF8);
        const std::wstring temp = target + L".serialctl-part-crash-" + std::to_wstring(GetCurrentProcessId());
        HANDLE h = CreateFileW(ExtendedFilePath(temp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        ready.partialPathUtf8 = WideToMultiByte(temp, CP_UTF8);
    }
    WriteEngineFrame(out, EngineMsgType::Ready, EncodeReadyPayload(ready));
    if (!ReadEngineFrame(in, type, payload) || type != EngineMsgType::BeginWire) return 4;
    ExitProcess(77);
}

int RunHangEngineFixture() {
    using namespace serialctl::xfer;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    EngineMsgType type{};
    Bytes payload;
    if (!ReadEngineFrame(in, type, payload) || type != EngineMsgType::Start) return 2;
    Sleep(5000);
    return 0;
}

void ReadyStartupTimeoutAndRecovery(const std::wstring& folder) {
    wchar_t exePath[MAX_PATH]{};
    Check(GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0, "locate test executable");
    auto owned = std::make_unique<ManualWire>();
    auto queue = std::make_shared<QueuedConnection>(std::move(owned));
    std::wstring error;
    Check(queue->Start({}, {}, error), "start manual wire for Ready timeout test");

    const std::wstring dst = folder + L"\\ready-timeout.bin";
    xfer::TransferController controller;
    xfer::TransferController::Request req;
    req.session = 101;
    req.source = L"timeout wire";
    req.path = dst;
    req.connection = queue;
    req.options.protocol = xfer::Protocol::Raw;
    req.options.direction = xfer::Direction::Receive;
    req.enginePath = exePath;
    req.engineArguments = L"--test-hang-engine";
    req.startupTimeoutMs = 200;

    Check(controller.Start(std::move(req), error), "start hanging engine");
    const auto deadline = GetTickCount64() + 3000;
    while (controller.Busy() && GetTickCount64() < deadline) Sleep(10);
    Check(!controller.Busy(), "controller must exit busy after Ready startup timeout");
    const auto state = controller.State();
    Check(!state.success && !state.cancelled &&
              state.note.find(L"timed out") != std::wstring::npos,
          "Ready timeout must report timeout reason");
    Check(!queue->TransferActive(), "Ready timeout must not hold serial lease");
    Check(GetFileAttributesW(dst.c_str()) == INVALID_FILE_ATTRIBUTES, "Ready timeout must not leave empty target");
    controller.Shutdown();

    // Verify a normal transfer succeeds immediately after startup timeout.
    xfer::TransferController::Request next;
    next.session = 101;
    next.source = L"timeout wire";
    next.path = dst;
    next.connection = queue;
    next.options.protocol = xfer::Protocol::Raw;
    next.options.direction = xfer::Direction::Receive;
    Check(controller.Start(std::move(next), error), "subsequent transfer must start after timeout");
    controller.Cancel();
    WaitDone(controller);
    DeleteFileW(dst.c_str());
    queue->Stop();
    std::cout << "PASS Ready startup timeout cleanup and immediate recovery\n";
}

void ImmediateHandshakeBytesNoRace(const std::wstring& folder) {
    struct ImmediateWire final : IConnection {
        std::atomic_bool connected{false};
        DataCallback incoming;
        Bytes initialBytes;
        Bytes sent;
        std::mutex m;
        bool SupportsTransfer() const override { return true; }
        bool Start(DataCallback callback, StatusCallback, std::wstring&) override {
            incoming = std::move(callback);
            connected = true;
            return true;
        }
        void Stop() override { connected = false; }
        bool IsConnected() const override { return connected; }
        bool Send(const Bytes& data, std::wstring&) override {
            std::lock_guard<std::mutex> lock(m);
            sent.insert(sent.end(), data.begin(), data.end());
            return connected;
        }
        bool BeginTransferWire(const std::string&, std::wstring&) override {
            if (incoming && !initialBytes.empty()) incoming(initialBytes);
            return true;
        }
        bool EndTransferWire(const std::string&, std::wstring&) override { return true; }
        void CancelTransferWire(const std::string&) override {}
    };

    const Bytes payload{'H', 'E', 'L', 'L', 'O', '_', 'F', 'I', 'R', 'S', 'T', '_', 'B', 'Y', 'T', 'E', 'S', '!'};
    for (int round = 0; round < 5; ++round) {
        auto owned = std::make_unique<ImmediateWire>();
        owned->initialBytes = payload;
        auto queue = std::make_shared<QueuedConnection>(std::move(owned));
        std::wstring error;
        Check(queue->Start({}, {}, error), "start immediate handshake wire");

        const std::wstring dst = folder + L"\\immediate-raw-" + std::to_wstring(round) + L".bin";
        xfer::TransferController controller;
        xfer::TransferController::Request req;
        req.session = 102;
        req.source = L"immediate wire";
        req.path = dst;
        req.connection = queue;
        req.options.protocol = xfer::Protocol::Raw;
        req.options.direction = xfer::Direction::Receive;
        req.options.expectedReceiveBytes = payload.size();
        req.options.timeoutMs = 1500;
        Check(controller.Start(std::move(req), error), "start immediate raw receive");
        const auto deadline = GetTickCount64() + 5000;
        while (controller.Busy() && GetTickCount64() < deadline) Sleep(10);
        Check(!controller.Busy(), "immediate raw receive finished");
        const auto state = controller.State();
        Check(state.success && state.bytes == payload.size(), "immediate handshake bytes must not be lost");
        std::ifstream in(std::filesystem::path(dst), std::ios::binary);
        Bytes actual((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Check(actual == payload, "immediate first bytes must match byte-for-byte");
        controller.Shutdown();
        queue->Stop();
        DeleteFileW(dst.c_str());
    }
    std::cout << "PASS immediate handshake bytes buffered before BeginWire (5 rounds)\n";
}

void PreexistingEmptyReceiveTargetPreserved(const std::wstring& folder) {
    const std::wstring dst = folder + L"\\preexisting-empty-target.bin";
    Write(dst, {});
    Check(std::filesystem::exists(dst) && std::filesystem::file_size(dst) == 0,
          "pre-existing empty target must exist before transfer");

    wchar_t exe[MAX_PATH]{};
    Check(GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0, "locate test executable");
    auto queue = std::make_shared<QueuedConnection>(std::make_unique<ManualWire>());
    std::wstring error;
    Check(queue->Start({}, {}, error), "start dummy queue");

    xfer::TransferController controller;
    xfer::TransferController::Request req;
    req.session = 103;
    req.source = L"preexisting empty target";
    req.path = dst;
    req.connection = queue;
    req.options.protocol = xfer::Protocol::Raw;
    req.options.direction = xfer::Direction::Receive;
    req.enginePath = exe;
    req.engineArguments = L"--test-hang-engine";
    req.startupTimeoutMs = 150;
    Check(controller.Start(std::move(req), error), "start receive against failing engine");
    const auto deadline = GetTickCount64() + 4000;
    while (controller.Busy() && GetTickCount64() < deadline) Sleep(10);
    Check(!controller.Busy(), "failing receive must finish");
    const auto state = controller.State();
    Check(!state.success, "receive must report failure when engine fails before Ready");
    Check(std::filesystem::exists(dst) && std::filesystem::file_size(dst) == 0,
          "pre-existing empty target file must not be deleted on pre-Ready failure");
    controller.Shutdown();
    queue->Stop();
    DeleteFileW(dst.c_str());
    std::cout << "PASS pre-existing empty receive target preserved on pre-Ready failure\n";
}

}
int wmain(int argc, wchar_t** argv) {
    if (argc >= 2 && std::wstring(argv[1]) == L"--test-external-engine") {
        return xfer::RunXferEngineWorker();
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--test-crash-engine") {
        return RunCrashEngineFixture();
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--test-hang-engine") {
        return RunHangEngineFixture();
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--test-autodetect-child") {
        xfer::TransferController controller;
        return controller.EngineLabel().find(xfer::ExternalXferEngineName) != std::wstring::npos ? 0 : 1;
    }

    const auto folder=std::wstring(L".\\xfer-native-")+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    CreateDirectoryW(folder.c_str(),nullptr);
    try {
        Bytes payload(65539);for(std::size_t i=0;i<payload.size();++i)payload[i]=static_cast<std::uint8_t>((i*173+i/7)&255);
        for(int p=0;p<4;++p)for(int d=0;d<2;++d) {
            testing::XferGateway gateway;
            std::wstring error;
            const auto protocol=static_cast<xfer::Protocol>(p);
            Check(gateway.Start(protocol,d==0?xfer::Direction::Receive:xfer::Direction::Send,payload,25900,25950,error),"start actual WebSocket gateway and controlled wire");
            GatewayClient spectator;spectator.Connect(L"127.0.0.1",gateway.Port());
            spectator.Request("subscribe","serial-xfer-fixture",{{"after",0}});
            auto remote=std::make_unique<SharedSerialConnection>(L"127.0.0.1",static_cast<std::uint16_t>(gateway.Port()),L"COM77");
            auto queue=std::make_shared<QueuedConnection>(std::move(remote));
            Check(queue->Start({}, {},error)&&queue->SupportsTransfer(),"new remote serial capability negotiation");
            xfer::TransferController controller;
            xfer::TransferController::Request request;
            request.session=1;request.source=L"controlled remote COM77";request.path=folder+L"\\case-"+std::to_wstring(p)+L"-"+std::to_wstring(d)+L".bin";
            request.options.protocol=protocol;request.options.direction=d==0?xfer::Direction::Send:xfer::Direction::Receive;
            request.options.expectedReceiveBytes=payload.size();request.options.timeoutMs=1500;request.options.retries=4;request.connection=queue;
            if(d==0)Write(request.path,payload);
            const auto path=request.path;
            Check(controller.Start(std::move(request),error),"start background controller");
            const auto deadline=GetTickCount64()+15000;
            while(controller.Busy()&&GetTickCount64()<deadline)Sleep(10);
            if(controller.Busy()){controller.Cancel();controller.Shutdown();throw std::runtime_error("controller deadline");}
            const auto state=controller.State();
            if(!state.success)std::wcerr<<state.note<<L'\n';
            Check(state.success&&state.bytes==payload.size(),"remote transfer completion and count");
            Check(state.peerAcknowledged==(p!=0),"raw must not claim protocol acknowledgement");
            if(d==1) {
                std::ifstream in(std::filesystem::path(path),std::ios::binary);Bytes actual((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
                Check(actual==payload,"received file bytes differ");
            }
            controller.Shutdown();
            const auto report=gateway.Report();
            Check(report.value("status","")=="PASS"&&report.value("exactBytes",false),"controlled wire must independently finish same payload");
            Check(gateway.History().value("events",Json::array()).empty(),"protocol file bytes must not enter public terminal history");
            Check(spectator.Request("resources").contains("resources"),"private protocol bytes leaked to subscribed spectator");
            spectator.Close();
            const auto written=gateway.Written();
            Check(queue->Send({'o','k'},error),"ordinary remote input restored after transfer");
            const auto writeDeadline=GetTickCount64()+1000;
            while(gateway.Written()<written+2&&GetTickCount64()<writeDeadline)Sleep(1);
            Check(gateway.Written()==written+2,"ordinary input must actually reach the controlled wire after transfer");
            queue->Stop();DeleteFileW(path.c_str());
            std::cout<<"PASS remote protocol="<<p<<" direction="<<d<<" bytes="<<payload.size()<<std::endl;
        }
        EdgeCases(folder);
        DisconnectedRemoteLease();
        ExternalCliEngineExtension(folder);
        AbnormalEngineExitAndShutdownCleanup(folder);
        ReadyStartupTimeoutAndRecovery(folder);
        ImmediateHandshakeBytesNoRace(folder);
        PreexistingEmptyReceiveTargetPreserved(folder);
        RemoveDirectoryW(folder.c_str());
        std::cout<<"PASS: actual native controller, managed subprocess engine, external CLI extension, crash/shutdown cleanup, private WebSocket transfer, saved binary files and ordinary input restoration; no physical serial device\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
