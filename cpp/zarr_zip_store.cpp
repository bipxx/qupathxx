// SPDX-License-Identifier: AGPL-3.0-only
#include "zarr_zip_store.hpp"
#include "directory_inventory.hpp"
#include "reader_file_guard.hpp"
#include "qupathxx/workflow.hpp"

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

void ZarrZipStore::require_complete(const std::vector<std::uint64_t>& shape,
    const std::vector<std::uint64_t>& chunks,std::size_t bytes,const std::atomic<bool>* cancelled)const {
    require(shape.size()==3 && chunks.size()==3 && entries_.size()>2,"crop must use a complete CYX array");
    std::array<std::uint64_t,3> count{};
    auto expected=std::uint64_t(1);
    for(std::size_t i=0;i<count.size();++i) {
        count[i]=(shape[i]-1)/chunks[i]+1;
        require(count[i]<=(entries_.size()-2)/expected,"incomplete chunk grid");
        expected*=count[i];
    }
    require(expected+2==entries_.size(),"unexpected or missing member");
    for(std::uint64_t c=0;c<count[0];++c)
        for(std::uint64_t y=0;y<count[1];++y)
            for(std::uint64_t x=0;x<count[2];++x) {
                workflow_checkpoint(cancelled);
                const auto* entry=find("0/c/"+std::to_string(c)+'/'+std::to_string(y)+'/'+std::to_string(x));
                require(entry && entry->size==bytes,"missing or mis-sized crop chunk");
            }
}
}
