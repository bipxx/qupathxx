// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "qupathxx/reader_plugins.hpp"
#include "qupathxx/format_plugins.hpp"
#include <stdexcept>

namespace qpx::detail {
// These CLIs keep argv[0] and allow provider bootstrap before the command.
inline bool consume_workflow_plugin_prefix(std::vector<std::string>& args) {
    std::size_t first=1;
    std::vector<std::string> readers,formats;
    while(first<args.size() && (args[first]=="--reader-plugins" || args[first]=="--format-plugins")) {
        if(first+1==args.size() || args[first+1].rfind("--",0)==0)
            throw std::invalid_argument("Missing absolute manifest for "+args[first]);
        (args[first]=="--reader-plugins"?readers:formats).push_back(args[first+1]);
        first+=2;
    }
    if(first==1)return false;
    if(!readers.empty())configure_reader_plugin_manifests(readers);
    if(!formats.empty())configure_format_plugin_manifests(formats);
    args.erase(args.begin()+1,args.begin()+first);
    return true;
}
}
