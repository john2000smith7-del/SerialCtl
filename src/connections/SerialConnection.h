#pragma once

#include "Connection.h"
#include "SerialDevice.h"

namespace serialctl {

class SerialConnection final : public IConnection {
public:
    explicit SerialConnection(SerialSettings settings);
    ~SerialConnection() override;
    bool Start(DataCallback onData, StatusCallback onStatus, std::wstring& error) override;
    void CancelStart() override { RequestStop(); }
    void RequestStop() override { device_.RequestStop(); }
    void Stop() override;
    bool Send(const Bytes& data, std::wstring& error) override;
    bool IsConnected() const override;
    bool SupportsTransfer() const override {return true;}
    bool BeginTransferWire(const std::string&,std::wstring& error) override {
        if(settings_.dataBits!=8) {
            error=L"Xfer需要8位数据位；请先断开并调整串口参数，避免二进制高位丢失";return false;
        }
        if(settings_.flowControl>1) {
            error=L"Xfer不支持XON/XOFF软件流控；请先断开并选择无流控或硬件流控，避免文件字节被解释为控制字符";return false;
        }
        if(IsConnected()&&transferCancel_){ResetEvent(transferCancel_);return true;}error=L"串口已断开或取消事件不可用";return false;
    }
    bool SendTransferWire(const std::string&,const Bytes& bytes,std::wstring& error) override {return device_.Write(bytes,error,transferCancel_);}
    void CancelTransferWire(const std::string&) override {if(transferCancel_)SetEvent(transferCancel_);}
    void AbortTransferWire(const std::string&) override {
        if(transferCancel_)ResetEvent(transferCancel_);
        std::wstring ignored;device_.Write(Bytes{24,24,24,24,24,24,24,24,8,8,8,8,8,8,8,8},ignored,transferCancel_);
    }

private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
#endif
    SerialSettings settings_;
    SerialDevice device_;
    StatusCallback onStatus_;
    HANDLE transferCancel_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
};

} // namespace serialctl
