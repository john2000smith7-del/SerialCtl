#include "TransferProtocol.h"
#include "Win32Helpers.h"
#include "XferEngine.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>
using namespace serialctl::xfer;
namespace {
void Require(bool value,const char* note) {if(!value)throw std::runtime_error(note);}
struct Pipe {
    std::mutex mutex;std::condition_variable wake;std::deque<int> bytes;std::atomic_bool* cancel{};
    int Read(unsigned ms) {
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait_for(lock,std::chrono::milliseconds(ms),[&]{return !bytes.empty()||*cancel;});
        if(bytes.empty())return -1;
        int c=bytes.front();bytes.pop_front();return c;
    }
    void Write(const Bytes& b) {std::lock_guard<std::mutex> lock(mutex);bytes.insert(bytes.end(),b.begin(),b.end());wake.notify_all();}
};
void Pair(Protocol protocol,std::size_t size,bool corruption=false,bool dropAck=false) {
    std::cout<<"pair protocol="<<static_cast<int>(protocol)<<" size="<<size<<" corrupt="<<corruption<<" dropAck="<<dropAck<<std::endl;
    std::atomic_bool cancelled{false};
    Pipe a,b;a.cancel=b.cancel=&cancelled;
    Bytes original(size),received;
    for(std::size_t i=0;i<size;++i)original[i]=static_cast<std::uint8_t>((i*173+i/7)&255);
    bool corrupted=false,dropped=false;
    Io send,receive;
    send.cancelled=receive.cancelled=[&]{return cancelled.load();};
    send.readByte=[&](unsigned ms){return a.Read(ms);};
    receive.readByte=[&](unsigned ms){return b.Read(ms);};
    send.write=[&](const Bytes& bytes) {
        Bytes wire=bytes;
        if(corruption&&!corrupted&&bytes.size()>300) {wire[150]^=1;corrupted=true;}
        b.Write(wire);
    };
    receive.write=[&](const Bytes& bytes) {
        if(dropAck&&!dropped&&bytes==Bytes{6}) {dropped=true;return;}
        a.Write(bytes);
    };
    send.readFile=[&](std::uint64_t offset,std::uint8_t* out,std::size_t count){std::copy_n(original.data()+offset,count,out);return count;};
    receive.writeFile=[&](const std::uint8_t* in,std::size_t count){received.insert(received.end(),in,in+count);};
    receive.metadata=[&](const std::string& name,std::uint64_t n,bool known) {
        if(protocol==Protocol::Ymodem||protocol==Protocol::Zmodem)Require(name=="fixture.bin"&&known&&n==size,"peer metadata");
    };
    Options tx;tx.protocol=protocol;tx.direction=Direction::Send;tx.filename="fixture.bin";tx.size=size;tx.timeoutMs=250;tx.retries=10;
    Options rx=tx;rx.direction=Direction::Receive;rx.expectedReceiveBytes=size;rx.receiveLimit=size+1024;
    auto future=std::async(std::launch::async,[&]{try{return Run(rx,receive);}catch(...){cancelled=true;a.wake.notify_all();b.wake.notify_all();throw;}});
    Result sent;
    try {sent=Run(tx,send);}catch(...) {cancelled=true;a.wake.notify_all();b.wake.notify_all();future.wait();throw;}
    if(future.wait_for(std::chrono::seconds(10))!=std::future_status::ready) {cancelled=true;a.wake.notify_all();b.wake.notify_all();future.wait();throw std::runtime_error("receiver did not finish");}
    const auto got=future.get();
    Require(received==original,"binary payload changed, lost, duplicated or padded");
    Require(sent.bytes==size&&got.bytes==size,"byte count");
    if(protocol!=Protocol::Raw)Require(sent.peerAcknowledged&&got.peerAcknowledged,"protocol finish acknowledgement");
    else Require(!sent.peerAcknowledged&&!got.peerAcknowledged,"raw must not claim peer verification");
    if(corruption)Require(corrupted,"corruption must actually run");
    if(dropAck)Require(dropped,"lost ACK must actually run");
}
void FrameStartsAtWaitDeadline() {
    Bytes payload(128, 0x55), wire{1,1,254}, received;
    wire.insert(wire.end(),payload.begin(),payload.end());
    const auto crc=Crc16(payload.data(),payload.size());
    wire.push_back(static_cast<std::uint8_t>(crc>>8));wire.push_back(static_cast<std::uint8_t>(crc));wire.push_back(4);
    size_t at=0;
    Io io;
    io.readByte=[&](unsigned)->int {
        if(at==0)std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return at<wire.size()?wire[at++]:-1;
    };
    io.write=[](const Bytes&){};
    io.writeFile=[&](const std::uint8_t* data,size_t count){received.insert(received.end(),data,data+count);};
    Options options;options.protocol=Protocol::Xmodem;options.direction=Direction::Receive;
    options.timeoutMs=50;options.retries=1;options.expectedReceiveBytes=128;options.receiveLimit=128;
    const auto result=Run(options,io);
    Require(result.bytes==128&&received==payload,"frame header near wait deadline lost its payload");
}

void RejectMetadata(const std::string& text) {
    Bytes block(128,0);std::copy(text.begin(),text.end(),block.begin());
    Bytes wire{1,0,255};wire.insert(wire.end(),block.begin(),block.end());
    const auto crc=Crc16(block.data(),block.size());wire.push_back(static_cast<std::uint8_t>(crc>>8));wire.push_back(static_cast<std::uint8_t>(crc));
    std::size_t offset=0;bool wrote=false;
    Io io;io.readByte=[&](unsigned){return offset<wire.size()?wire[offset++]:-1;};io.write=[](const Bytes&){};
    io.writeFile=[&](const std::uint8_t*,std::size_t){wrote=true;};
    Options o;o.protocol=Protocol::Ymodem;o.direction=Direction::Receive;o.timeoutMs=50;o.retries=1;
    bool rejected=false;try {Run(o,io);}catch(const std::exception&) {rejected=true;}
    Require(rejected&&!wrote,"bad metadata must fail before file bytes are written");
}
void MalformedStreams() {
    // Deterministic, bounded hostile byte streams. This checks parser memory
    // safety under sanitizers; a synthetic ACK is not an independent peer.
    std::uint32_t seed=0x219500;
    for(unsigned sample=0;sample<1200;++sample) {
        const auto random=[&](){seed=seed*1664525u+1013904223u;return seed;};
        Bytes input(1+random()%2048);for(auto& b:input)b=static_cast<std::uint8_t>(random()>>16);
        if(sample%3==0)input.insert(input.begin(),{'*','*',24,'C'}); // binary CRC32 header path
        if(sample%3==1)input.insert(input.begin(),{1,0,255});       // metadata/block path
        std::size_t cursor=0,emitted=0,saved=0;
        Io io;io.readByte=[&](unsigned)->int {if(cursor==input.size())throw std::runtime_error("controlled input ended");return input[cursor++];};
        io.write=[&](const Bytes& b){emitted+=b.size();Require(emitted<=1024*1024,"unbounded malformed-stream response");};
        io.readFile=[](std::uint64_t at,std::uint8_t* out,std::size_t n){for(std::size_t i=0;i<n;++i)out[i]=static_cast<std::uint8_t>(at+i);return n;};
        io.writeFile=[&](const std::uint8_t*,std::size_t n){saved+=n;Require(saved<=4096,"malformed stream exceeded receive limit");};
        Options options;options.protocol=static_cast<Protocol>(1+sample%3);
        options.direction=sample%2?Direction::Send:Direction::Receive;
        options.filename="fixture.bin";options.size=32;options.receiveLimit=4096;options.expectedReceiveBytes=32;options.timeoutMs=50;options.retries=1;
        try {Run(options,io);}catch(const std::runtime_error&) {}
        Require(cursor<=input.size()&&emitted<=1024*1024&&saved<=4096,"malformed-stream bounds");
    }
    std::cout<<"PASS: 1200 deterministic malformed-stream parser cases (seed 0x219500); no hardware/peer authenticity claim\n";
}

struct PipePair {
    HANDLE read=nullptr, write=nullptr;
    PipePair(){Require(CreatePipe(&read,&write,nullptr,65536)!=FALSE,"CreatePipe");}
    ~PipePair(){CloseRead();CloseWrite();}
    void CloseRead(){if(read){CloseHandle(read);read=nullptr;}}
    void CloseWrite(){if(write){CloseHandle(write);write=nullptr;}}
};

void EngineFrameRoundTripAndBounds() {
    PipePair pipe;
    EngineStartPayload sIn;
    sIn.protocol=Protocol::Zmodem;sIn.direction=Direction::Receive;
    sIn.timeoutMs=1500;sIn.retries=4;sIn.receiveLimit=123456;sIn.expectedReceiveBytes=4096;
    sIn.pathUtf8="C:\\tmp\\中文测试.bin";sIn.filenameUtf8="测试.bin";
    Require(WriteEngineFrame(pipe.write,EngineMsgType::Start,EncodeStartPayload(sIn)),"write Start frame");

    EngineReadyPayload rIn{4096,"C:\\tmp\\partial.tmp"};
    Require(WriteEngineFrame(pipe.write,EngineMsgType::Ready,EncodeReadyPayload(rIn)),"write Ready frame");

    EngineTxAckPayload aIn{false,"serial error"};
    Require(WriteEngineFrame(pipe.write,EngineMsgType::TxAck,EncodeTxAckPayload(aIn)),"write TxAck frame");

    EngineMetadataPayload mIn{true,4096,"remote.bin"};
    Require(WriteEngineFrame(pipe.write,EngineMsgType::Metadata,EncodeMetadataPayload(mIn)),"write Metadata frame");

    EngineProgressPayload pIn{2048,4096};
    Require(WriteEngineFrame(pipe.write,EngineMsgType::Progress,EncodeProgressPayload(pIn)),"write Progress frame");

    Require(WriteEngineFrame(pipe.write,EngineMsgType::FinishRaw,EncodeFinishRawPayload(999)),"write FinishRaw frame");

    EngineDonePayload dIn;
    dIn.success=true;dIn.cancelled=false;dIn.peerAcknowledged=true;dIn.includesPadding=false;dIn.protocolDone=true;
    dIn.bytes=4096;dIn.total=4096;dIn.partialPathUtf8="";dIn.noteUtf8="ok";
    Require(WriteEngineFrame(pipe.write,EngineMsgType::Done,EncodeDonePayload(dIn)),"write Done frame");

    EngineMsgType type{};
    Bytes payload;
    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::Start,"read Start frame");
    EngineStartPayload sOut;
    Require(DecodeStartPayload(payload,sOut)&&sOut.protocol==sIn.protocol&&sOut.direction==sIn.direction&&
            sOut.timeoutMs==sIn.timeoutMs&&sOut.retries==sIn.retries&&sOut.receiveLimit==sIn.receiveLimit&&
            sOut.expectedReceiveBytes==sIn.expectedReceiveBytes&&sOut.pathUtf8==sIn.pathUtf8&&
            sOut.filenameUtf8==sIn.filenameUtf8,"decode Start");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::Ready,"read Ready frame");
    EngineReadyPayload rOut;
    Require(DecodeReadyPayload(payload,rOut)&&rOut.totalBytes==4096&&rOut.partialPathUtf8==rIn.partialPathUtf8,"decode Ready");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::TxAck,"read TxAck frame");
    EngineTxAckPayload aOut;
    Require(DecodeTxAckPayload(payload,aOut)&&!aOut.ok&&aOut.errorUtf8=="serial error","decode TxAck");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::Metadata,"read Metadata frame");
    EngineMetadataPayload mOut;
    Require(DecodeMetadataPayload(payload,mOut)&&mOut.known&&mOut.size==4096&&mOut.peerNameUtf8=="remote.bin","decode Metadata");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::Progress,"read Progress frame");
    EngineProgressPayload pOut;
    Require(DecodeProgressPayload(payload,pOut)&&pOut.bytes==2048&&pOut.total==4096,"decode Progress");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::FinishRaw,"read FinishRaw frame");
    std::uint64_t cutoff=0;
    Require(DecodeFinishRawPayload(payload,cutoff)&&cutoff==999,"decode FinishRaw");

    Require(ReadEngineFrame(pipe.read,type,payload)&&type==EngineMsgType::Done,"read Done frame");
    EngineDonePayload dOut;
    Require(DecodeDonePayload(payload,dOut)&&dOut.success&&dOut.peerAcknowledged&&dOut.protocolDone&&
            dOut.bytes==4096&&dOut.total==4096&&dOut.noteUtf8=="ok","decode Done");

    // Bad magic and oversized payload rejection
    const std::uint8_t badMagic[12]={0x01,0x02,0x03,0x04,1,0,0,0,0,0,0,0};
    DWORD written=0;
    Require(WriteFile(pipe.write,badMagic,sizeof(badMagic),&written,nullptr)!=FALSE,"write bad magic");
    Require(!ReadEngineFrame(pipe.read,type,payload),"bad magic must fail");

    PipePair pipe2;
    const std::uint8_t oversized[12]={0x53,0x58,0x46,0x52,3,0,0,0,0x01,0x00,0x40,0x00}; // 4 MiB + 1
    Require(WriteFile(pipe2.write,oversized,sizeof(oversized),&written,nullptr)!=FALSE,"write oversized header");
    Require(!ReadEngineFrame(pipe2.read,type,payload),"oversized frame must fail");
    Require(!WriteEngineFrame(pipe2.write,EngineMsgType::WireRx,nullptr,EngineMaxFramePayload+1),"write oversized frame rejected");

    pipe2.CloseWrite();
    Require(!ReadEngineFrame(pipe2.read,type,payload),"EOF must return false");
    std::cout<<"PASS: XferEngine binary frame round-trip, validation and bounds\n";
}

void EngineSessionPipeRoundTrip() {
    namespace fs=std::filesystem;
    const fs::path tempDir=fs::temp_directory_path()/
        (L"serialctl_xfer_unit_"+std::to_wstring(GetCurrentProcessId())+L"_"+std::to_wstring(GetTickCount64()));
    fs::create_directories(tempDir);
    struct DirGuard {fs::path dir; ~DirGuard(){std::error_code ec;fs::remove_all(dir,ec);}} guard{tempDir};

    const Bytes original = []{
        Bytes b(4097);
        for(std::size_t i=0;i<b.size();++i)b[i]=static_cast<std::uint8_t>((i*131+17)&255);
        return b;
    }();

    for(auto protocol:{Protocol::Raw,Protocol::Xmodem,Protocol::Ymodem,Protocol::Zmodem}) {
        for(auto direction:{Direction::Send,Direction::Receive}) {
            const fs::path filePath=tempDir/(L"session_"+std::to_wstring(static_cast<int>(protocol))+L"_"+
                std::to_wstring(static_cast<int>(direction))+L".bin");
            if(direction==Direction::Send) {
                std::ofstream out(filePath,std::ios::binary);
                out.write(reinterpret_cast<const char*>(original.data()),static_cast<std::streamsize>(original.size()));
            }

            PipePair pToE, eToP;
            std::thread engineThread([&]{
                RunXferEngineSession(pToE.read,eToP.write);
            });

            EngineStartPayload start;
            start.protocol=protocol;start.direction=direction;
            start.timeoutMs=300;start.retries=8;
            start.receiveLimit=1024*1024;
            start.expectedReceiveBytes=direction==Direction::Receive?original.size():0;
            start.pathUtf8=serialctl::WideToMultiByte(filePath.wstring(),CP_UTF8);
            start.filenameUtf8="session.bin";
            Require(WriteEngineFrame(pToE.write,EngineMsgType::Start,EncodeStartPayload(start)),"send Start");

            EngineMsgType type{};
            Bytes payload;
            Require(ReadEngineFrame(eToP.read,type,payload)&&type==EngineMsgType::Ready,"expect Ready");
            Require(WriteEngineFrame(pToE.write,EngineMsgType::BeginWire),"send BeginWire");

            std::atomic_bool cancelled{false};
            Pipe peerRx;peerRx.cancel=&cancelled;
            Bytes peerReceived;
            Io peerIo;
            peerIo.cancelled=[&]{return cancelled.load();};
            peerIo.readByte=[&](unsigned ms){return peerRx.Read(ms);};
            peerIo.write=[&](const Bytes& b){WriteEngineFrame(pToE.write,EngineMsgType::WireRx,b);};
            peerIo.readFile=[&](std::uint64_t off,std::uint8_t* out,std::size_t n){std::copy_n(original.data()+off,n,out);return n;};
            peerIo.writeFile=[&](const std::uint8_t* in,std::size_t n){peerReceived.insert(peerReceived.end(),in,in+n);};

            Options peerOpt;
            peerOpt.protocol=protocol;
            peerOpt.direction=(direction==Direction::Send)?Direction::Receive:Direction::Send;
            peerOpt.filename="session.bin";
            peerOpt.size=original.size();
            peerOpt.expectedReceiveBytes=original.size();
            peerOpt.timeoutMs=300;peerOpt.retries=8;
            peerOpt.receiveLimit=1024*1024;

            auto peerFuture=std::async(std::launch::async,[&]{
                try{return Run(peerOpt,peerIo);}catch(...){cancelled=true;peerRx.wake.notify_all();throw;}
            });

            EngineDonePayload done;
            bool gotDone=false;
            std::uint64_t maxProgress=0;
            while(ReadEngineFrame(eToP.read,type,payload)) {
                if(type==EngineMsgType::WireTx) {
                    peerRx.Write(payload);
                    Require(WriteEngineFrame(pToE.write,EngineMsgType::TxAck,EncodeTxAckPayload({true,{}})),"send TxAck");
                } else if(type==EngineMsgType::Progress) {
                    EngineProgressPayload pr;
                    Require(DecodeProgressPayload(payload,pr),"decode progress");
                    maxProgress=std::max(maxProgress,pr.bytes);
                } else if(type==EngineMsgType::Done) {
                    Require(DecodeDonePayload(payload,done),"decode Done");
                    gotDone=true;
                    break;
                }
            }
            engineThread.join();
            const Result peerResult=peerFuture.get();
            Require(gotDone&&done.success&&done.bytes==original.size()&&maxProgress==original.size(),"engine session done");
            Require(peerResult.bytes==original.size(),"peer byte count");
            if(direction==Direction::Send) {
                Require(peerReceived==original,"peer received bytes match");
            } else {
                std::ifstream in(filePath,std::ios::binary);
                Bytes actual((std::istreambuf_iterator<char>(in)),{});
                Require(actual==original,"engine saved file bytes match");
            }
        }
    }

    // Raw manual finish cutoff + unread tail emission
    {
        const fs::path rawFile=tempDir/L"raw_cutoff.bin";
        PipePair pToE, eToP;
        std::thread engineThread([&]{RunXferEngineSession(pToE.read,eToP.write);});
        EngineStartPayload start;
        start.protocol=Protocol::Raw;start.direction=Direction::Receive;
        start.timeoutMs=300;start.retries=4;start.expectedReceiveBytes=0;
        start.pathUtf8=serialctl::WideToMultiByte(rawFile.wstring(),CP_UTF8);
        Require(WriteEngineFrame(pToE.write,EngineMsgType::Start,EncodeStartPayload(start)),"raw start");
        EngineMsgType type{};Bytes payload;
        Require(ReadEngineFrame(eToP.read,type,payload)&&type==EngineMsgType::Ready,"raw ready");
        Require(WriteEngineFrame(pToE.write,EngineMsgType::BeginWire),"raw begin");
        const Bytes pre={'A','B','C','D','E'};
        const Bytes post={'X','Y','Z'};
        Require(WriteEngineFrame(pToE.write,EngineMsgType::WireRx,pre),"raw pre");
        Require(WriteEngineFrame(pToE.write,EngineMsgType::FinishRaw,EncodeFinishRawPayload(pre.size())),"raw finish");
        Require(WriteEngineFrame(pToE.write,EngineMsgType::WireRx,post),"raw post");

        Bytes unreadTail;
        EngineDonePayload done;
        bool gotDone=false;
        while(ReadEngineFrame(eToP.read,type,payload)) {
            if(type==EngineMsgType::UnreadTail) unreadTail.insert(unreadTail.end(),payload.begin(),payload.end());
            else if(type==EngineMsgType::Done) {Require(DecodeDonePayload(payload,done),"raw done");gotDone=true;break;}
        }
        engineThread.join();
        Require(gotDone&&done.success&&done.bytes==pre.size(),"raw finish bytes");
        Require(unreadTail==post,"raw unread tail preserved");
        std::ifstream in(rawFile,std::ios::binary);
        Bytes actual((std::istreambuf_iterator<char>(in)),{});
        Require(actual==pre,"raw file cutoff exact");
    }

    std::cout<<"PASS: XferEngine pipe session across Raw/XMODEM/YMODEM/ZMODEM Send/Receive + Raw cutoff\n";
}
}
int main() {
    try {
        const std::string standard="123456789";
        Require(Crc16(reinterpret_cast<const std::uint8_t*>(standard.data()),standard.size())==0x31c3,"independent CRC16/XMODEM check vector");
        Require(Crc32(reinterpret_cast<const std::uint8_t*>(standard.data()),standard.size())==0xcbf43926,"independent IEEE CRC32 check vector");
        for(auto protocol:{Protocol::Xmodem,Protocol::Ymodem,Protocol::Zmodem})
            for(auto size:{0u,1u,127u,128u,129u,1024u,65539u})Pair(protocol,size);
        Pair(Protocol::Raw,8193);
        Pair(Protocol::Xmodem,1025,false,true);
        Pair(Protocol::Ymodem,8193,true);
        Pair(Protocol::Ymodem,8193,false,true);
        Pair(Protocol::Zmodem,8193,true);
        RejectMetadata(std::string("../escape.bin")+char(0)+"10");
        RejectMetadata(std::string("fixture.bin")+char(0)+"18446744073709551616");
        RejectMetadata(std::string("fixture.bin")+char(0)+"999999999999");
        FrameStartsAtWaitDeadline();
        MalformedStreams();
        EngineFrameRoundTripAndBounds();
        EngineSessionPipeRoundTrip();
        Io cancelled;cancelled.cancelled=[]{return true;};Options options;
        bool stopped=false;try {Run(options,cancelled);}catch(const Cancelled&){stopped=true;}
        Require(stopped,"cancellation before any wire/file operation");
        std::cout<<"PASS: CRC vectors, binary boundaries, sequence wrap, corruption/lost ACK, receive limits, engine pipes and cancellation\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
