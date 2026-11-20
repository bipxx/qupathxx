// SPDX-License-Identifier: AGPL-3.0-only
#include "zarr_zip_store.hpp"
#include "directory_inventory.hpp"
#include "reader_file_guard.hpp"
#include "qupathxx/workflow.hpp"
#include <charconv>

namespace qpx::detail {
namespace {
constexpr auto archive_limit=512ull*1024*1024;
constexpr auto member_limit=65534u;
// Include transient header names and allocator overhead in the admission bound.
constexpr auto inventory_bytes_per_entry=sizeof(stored_zip::StoredEntry)+128;

void require(bool okay,const char* reason) {
    if(!okay)throw std::invalid_argument(std::string("OME-Zarr ZipStore: ")+reason);
}

void match_version(const FileVersion& old,const FileVersion& now) {
    if(old.path!=now.path || old.identity_scheme!=now.identity_scheme || old.identity!=now.identity ||
       old.bytes!=now.bytes || old.stamp_scheme!=now.stamp_scheme ||
       old.modified_token!=now.modified_token || old.change_token!=now.change_token)
        throw WorkflowInputChanged("OME-Zarr archive changed");
}

bool crop_chunk_key(std::string_view name,const std::array<std::uint64_t,3>& counts) {
    if(name.substr(0,4)!="0/c/")return false;
    name.remove_prefix(4);
    for(std::size_t axis=0;axis<counts.size();++axis) {
        const auto slash=name.find('/');
        const auto number=name.substr(0,slash);
        if(number.empty() || (number.size()>1 && number.front()=='0') ||
           (slash==name.npos)!=(axis+1==counts.size()))return false;
        std::uint64_t index=0;
        const auto end=number.data()+number.size();
        const auto converted=std::from_chars(number.data(),end,index);
        if(converted.ec!=std::errc{} || converted.ptr!=end || index>=counts[axis])return false;
        name.remove_prefix(number.size()+(slash!=name.npos));
    }
    return true;
}
}

ZarrZipStore::ZarrZipStore(const std::string& path,std::size_t files,std::size_t work,
                           const std::atomic<bool>* cancelled) {
    const auto local=std::filesystem::u8path(path);
    require_directory_path_bytes(local,4096);
    require_directory_real_ancestors(local.parent_path(),cancelled);
    ReaderFileGuard guard(path);
    version_=guard.version();
    require(version_->bytes<=archive_limit,"archive exceeds 512 MiB");
    stored_zip::Input input(local,version_->bytes,cancelled,"OME-Zarr ZipStore");
    entries_=input.stored_entries(std::min({files,work/inventory_bytes_per_entry,std::size_t(member_limit)}));
    std::sort(entries_.begin(),entries_.end(),[](const auto& a,const auto& b){return a.name<b.name;});
    require(std::adjacent_find(entries_.begin(),entries_.end(),[](const auto& a,const auto& b){
                return a.name==b.name;
            })==entries_.end(),"duplicate archive member");
    guard.verify();
}

std::size_t ZarrZipStore::payload_bytes()const {
    return sizeof(*this)+version_->payload_bytes()+entries_.capacity()*inventory_bytes_per_entry;
}

const stored_zip::StoredEntry* ZarrZipStore::find(const std::string& key)const {
    const auto entry=std::lower_bound(entries_.begin(),entries_.end(),key,
        [](const auto& member,const auto& name){return member.name<name;});
    return entry!=entries_.end() && entry->name==key?&*entry:nullptr;
}

void ZarrZipStore::require_current()const {
    ReaderFileGuard guard(version_->path);
    match_version(*version_,*guard.version());
    guard.verify();
}

std::vector<std::uint8_t> ZarrZipStore::read(const std::string& key,std::size_t limit,bool missing_allowed)const {
    const auto* entry=find(key);
    if(!entry && missing_allowed)return {};
    require(entry && entry->size && entry->size<=limit,"missing or oversized member");
    ReaderFileGuard guard(version_->path);
    match_version(*version_,*guard.version());
    stored_zip::Input input(std::filesystem::u8path(version_->path),version_->bytes,nullptr,"OME-Zarr ZipStore");
    input.seek(entry->data_offset);
    std::vector<std::uint8_t> data(entry->size);
    input.read(reinterpret_cast<char*>(data.data()),data.size());
    std::uint32_t crc=0xffffffffu;
    for(const auto byte:data)
        crc=(crc>>8)^stored_zip::crc_values[(crc^byte)&255];
    require((~crc)==entry->crc,"member CRC32 does not match");
    guard.verify();
    return data;
}

void ZarrZipStore::validate_grid(const std::vector<std::uint64_t>& shape,
    const std::vector<std::uint64_t>& chunks,std::size_t bytes,bool exact_size,bool complete,
    const std::atomic<bool>* cancelled)const {
    require(shape.size()==3 && chunks.size()==3 && entries_.size()>=2,"crop must use a CYX array");
    std::array<std::uint64_t,3> count{};
    for(std::size_t i=0;i<count.size();++i) {
        require(shape[i] && chunks[i],"invalid crop chunk axis");
        count[i]=(shape[i]-1)/chunks[i]+1;
    }
    const auto listed=entries_.size()-2;
    if(complete) {
        auto expected=std::uint64_t(1);
        for(const auto axis_count:count) {
            require(axis_count<=listed/expected,"incomplete chunk grid");
            expected*=axis_count;
        }
        require(expected==listed,"unexpected or missing member");
    }
    // A sparse crop can have far more logical chunks than archive keys.
    // Validate the recorded inventory in bounded work without visiting holes.
    for(const auto& entry:entries_) {
        workflow_checkpoint(cancelled);
        if(entry.name=="zarr.json" || entry.name=="0/zarr.json")continue;
        require(crop_chunk_key(entry.name,count),"unexpected or out-of-grid crop member");
        require(entry.size && (exact_size?entry.size==bytes:entry.size<=bytes),"mis-sized crop chunk");
    }
}
}
