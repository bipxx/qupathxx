// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "atomic_export.hpp"
#include "directory_inventory.hpp"
#include <set>
#include <string_view>
#include <vector>

namespace qpx::detail {
class AtomicExportDirectory {
    std::filesystem::path destination_,temporary_;
    std::set<std::filesystem::path> directories_;
    std::vector<std::filesystem::path> files_;
    const std::atomic<bool>* cancelled_;
    std::size_t bytes_=0;
    bool committed_=false;

    static std::filesystem::path key_path(std::string_view key) {
        if(key.empty() || key.size()>256)throw std::invalid_argument("Invalid image directory member key");
        std::filesystem::path path;
        for(std::size_t begin=0,depth=0;;) {
            const auto end=key.find('/',begin);
            const auto part=key.substr(begin,end==std::string_view::npos?end:end-begin);
            const auto alnum=[](char ch){return (ch>='0' && ch<='9') || (ch>='a' && ch<='z');};
            if(++depth>16 || part.empty() || part.size()>64 || !alnum(part.front()) || part.back()=='.' ||
               !std::all_of(part.begin(),part.end(),[&](char ch){return alnum(ch) || ch=='-' || ch=='_' || ch=='.';}))
                throw std::invalid_argument("Invalid image directory member key component");
            const auto stem=part.substr(0,part.find('.'));
            if(stem=="con" || stem=="prn" || stem=="aux" || stem=="nul" ||
               (stem.size()==4 && (stem.substr(0,3)=="com" || stem.substr(0,3)=="lpt") && stem[3]>='0' && stem[3]<='9'))
                throw std::invalid_argument("Reserved image directory member name");
            path/=std::filesystem::u8path(part.begin(),part.end());
            if(end==std::string_view::npos)return path;
            begin=end+1;
        }
    }

    void remove_owned(const std::filesystem::path& path) noexcept {
        try {
            require_directory_real_ancestors(path.parent_path(),nullptr);
            std::error_code error;
            std::filesystem::remove(path,error);
        } catch(...) {}
    }

public:
    static constexpr std::size_t byte_limit=512u*1024*1024;
    AtomicExportDirectory(const std::string& destination,const std::atomic<bool>* cancelled)
        :destination_(std::filesystem::u8path(export_path(destination))),cancelled_(cancelled) {
        export_checkpoint(cancelled_);
        const auto name=destination_.filename().u8string();
        if(name.empty() || name.back()=='.' || name.back()==' ')
            throw std::invalid_argument("Image directory requires a new named destination");
        require_directory_real_ancestors(destination_.parent_path(),cancelled_);
        std::random_device random;
        std::string suffix=".qpx-tmp-";
        for(int i=0;i<24;++i)suffix.push_back("0123456789abcdef"[random()&15]);
        temporary_=destination_;
        temporary_+=std::filesystem::u8path(suffix);
        require_directory_path_bytes(temporary_,4096);
        if(!std::filesystem::create_directory(temporary_))throw std::runtime_error("Cannot create image directory staging path");
    }
    ~AtomicExportDirectory() {
        if(committed_)return;
        for(const auto& path:files_)remove_owned(temporary_/path);
        for(auto it=directories_.rbegin();it!=directories_.rend();++it)remove_owned(temporary_/(*it));
        remove_owned(temporary_);
    }
    AtomicExportDirectory(const AtomicExportDirectory&)=delete;

    std::size_t bytes() const noexcept {return bytes_;}
    void member(std::string_view key,const char* data,std::size_t size) {
        export_checkpoint(cancelled_);
        if(!size || size>1024u*1024 || size>byte_limit-bytes_ || files_.size()>=65534)
            throw std::length_error("Image directory member exceeds publication limits");
        const auto path=key_path(key);
        const auto output=temporary_/path;
        require_directory_path_bytes(output,4096);
        std::filesystem::path directory;
        for(const auto& part:path.parent_path()) {
            directory/=part;
            auto [it,inserted]=directories_.insert(directory);
            if(inserted) {
                try {
                    if(directories_.size()>65534)
                        throw std::length_error("Image directory exceeds its staging directory limit");
                    require_directory_real_ancestors((temporary_/directory).parent_path(),cancelled_);
                    if(!std::filesystem::create_directory(temporary_/directory))
                        throw std::runtime_error("Image directory staging member already exists");
                } catch(...) {directories_.erase(it);throw;}
            }
        }
        require_directory_real_ancestors(output.parent_path(),cancelled_);
        files_.push_back(path);
        try {
            AtomicExportFile file(output.u8string(),size,cancelled_);
            file.write(data,size);
            file.commit(false);
        } catch(...) {files_.pop_back();throw;}
        bytes_+=size;
    }
    void commit() {
        export_checkpoint(cancelled_);
        require_directory_real_ancestors(temporary_,cancelled_);
#ifdef _WIN32
        if(!MoveFileExW(temporary_.c_str(),destination_.c_str(),MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Image directory commit failed (destination may already exist)");
#else
        throw std::runtime_error("Image directory publication requires the Windows format plugin host");
#endif
        committed_=true;
    }
};
}
