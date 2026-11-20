// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "qupathxx/source_identity.hpp"
#include "stored_zip_read.hpp"

namespace qpx::detail {
class ZarrZipStore {
    std::shared_ptr<const FileVersion> version_;
    std::vector<stored_zip::StoredEntry> entries_;
    const stored_zip::StoredEntry* find(const std::string&)const;
public:
    ZarrZipStore(const std::string&,std::size_t,std::size_t,const std::atomic<bool>*);
    const std::shared_ptr<const FileVersion>& version()const{return version_;}
    std::size_t payload_bytes()const;
    void require_current()const;
    bool contains(const std::string& key)const{return find(key)!=nullptr;}
    std::vector<std::uint8_t> read(const std::string&,std::size_t,bool)const;
    void validate_grid(const std::vector<std::uint64_t>& shape,const std::vector<std::uint64_t>& chunks,
                       std::size_t member_limit,bool exact_size,bool complete,const std::atomic<bool>*)const;
};
}
