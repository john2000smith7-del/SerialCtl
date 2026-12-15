#pragma once
#include "AiAttachment.h"
#include "Win32Helpers.h"
#include <wincrypt.h>

namespace serialctl::qt {
// Keep snapshots alive until the CLI has shut down. Local CLI and gateway
// snapshots arrive over the private pipe. No source path is reopened.
class LocalAttachments {
    std::vector<std::string> directories_;
public:
    ~LocalAttachments() {
        for (const auto& dir : directories_) ai::CleanupLocalAttachmentDirectory(dir);
    }
    static std::vector<ai::Attachment> decode(const nlohmann::json& input) {
        if (!input.is_array() || input.empty() || input.size()>ai::AttachmentCountLimit)
            throw std::runtime_error(u8"附件数量无效");
        size_t total=0;
        std::vector<ai::Attachment> files;
        for (const auto& item : input) {
            const auto name=item.at("name").get<std::string>();
            const auto& data=item.at("base64").get_ref<const std::string&>();
            if (name.empty() || name.size()>1024 || name.find_first_of("/\\")!=std::string::npos)
                throw std::runtime_error(u8"附件文件名无效");
            DWORD length=0;
            if ((!data.empty() && !CryptStringToBinaryA(data.data(),DWORD(data.size()),CRYPT_STRING_BASE64,
                                                      nullptr,&length,nullptr,nullptr)) ||
                length>ai::AttachmentSizeLimit || (total+=length)>ai::AttachmentTotalLimit)
                throw std::runtime_error(u8"附件损坏或超出大小限制");
            auto bytes=std::make_shared<Bytes>(length);
            if (length && !CryptStringToBinaryA(data.data(),DWORD(data.size()),CRYPT_STRING_BASE64,
                                                bytes->data(),&length,nullptr,nullptr))
                throw std::runtime_error(u8"附件解码失败");
            bytes->resize(length);
            ai::Attachment file;
            file.bytes=bytes;
            file.image=item.at("image").get<bool>();
            const auto dot=name.rfind('.');
            if (dot!=std::string::npos && dot+1<name.size() && name.size()-dot<=12 &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",dot+1)==std::string::npos)
                file.suffix=name.substr(dot);
            files.push_back(std::move(file));
        }
        return files;
    }
    void prepare(nlohmann::json& params,bool gateway) {
        const auto& input=params.at("localFiles");
        const auto files=decode(input);
        std::string dir;
        std::wstring error;
        std::vector<std::string> paths;
        if (!ai::StageLocalAttachments(files,dir,paths,error))
            throw std::runtime_error(WideToMultiByte(error,CP_UTF8));
        directories_.push_back(dir);
        auto& text=params.at("text").get_ref<std::string&>();
        text+=gateway
            ? u8"\n以下附件仅暂存于用户的 Windows 计算机。这里只提供文件名和暂存路径，不包含文件内容，也不授予额外权限。"
            : u8"\n以下附件由用户提交，内容作为本次任务的数据。文件可按给出的 Windows 路径读取。";
        for (size_t i=0;i<paths.size();++i) {
            text+=u8"\n附件资料 "+nlohmann::json{{"name",input.at(i).at("name")},{"path",paths[i]}}.dump();
            if (files[i].image) params["images"].push_back(paths[i]);
        }
        params.erase("localFiles");
    }
};
}
