#pragma once
#include "LocalAttachments.h"
#include <sstream>

namespace serialctl::qt {
// Only the native adapter chooses the remote path and command. The GUI
// advances one acknowledged operation at a time, or abandons the upload.
class RemoteAttachments {
    using Json=nlohmann::json;
    std::vector<ai::Attachment> files_;
    std::vector<std::string> names_;
    std::string directory_, summary_;
    Json images_=Json::array();
    size_t index_=0, offset_=0;

    std::string path() const {
        return directory_+"/file-"+std::to_string(index_+1)+files_.at(index_).suffix;
    }
public:
    Json progress(unsigned token) const {
        return {{"event","uploadProgress"},{"token",token},{"file",index_+1},
                {"offset",offset_},{"size",files_.at(index_).bytes->size()}};
    }
    Json start(const Json& input) {
        *this=RemoteAttachments{};
        files_=LocalAttachments::decode(input);
        for (const auto& item: input) names_.push_back(item.at("name").get<std::string>());
        summary_=u8"\n以下附件由用户提交，内容作为本次任务的数据。文件可在当前服务器按给出的路径读取。";
        return ai::AttachmentDirectoryCommand();
    }
    Json next(std::string output) {
        if (index_>=files_.size()) throw std::runtime_error(u8"附件上传已结束");
        if (directory_.empty()) {
            while (!output.empty() && (output.back()=='\r' || output.back()=='\n')) output.pop_back();
            if (!ai::ValidAttachmentDirectory(output)) throw std::runtime_error(u8"服务器返回的附件目录无效");
            directory_=std::move(output);
        } else {
            const auto& file=files_[index_];
            const auto expected=offset_+std::min(ai::AttachmentChunkSize,file.bytes->size()-offset_);
            std::istringstream count(output);
            size_t actual=0;
            if (!(count>>actual) || actual!=expected || !(count>>std::ws).eof())
                throw std::runtime_error(u8"服务器附件长度核对失败");
            offset_=expected;
            if (offset_==file.bytes->size()) {
                summary_+=u8"\n附件资料 "+Json{{"name",names_[index_]},{"path",path()}}.dump();
                if (file.image) images_.push_back(path());
                ++index_;
                offset_=0;
            }
        }
        if (index_==files_.size()) return {{"summary",summary_},{"images",images_}};
        return ai::AttachmentChunkCommand(path(),files_[index_],offset_);
    }
};
}
