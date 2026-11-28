#pragma once
#include "qupathxx/omero.hpp"
#include <iosfwd>

namespace qpx::detail {
// Private frontend entry point; tests reuse the native protocol transport seam.
int omero_cli(const std::vector<std::string>& args, const std::atomic<bool>& cancelled,
              std::shared_ptr<OmeroTransport> transport = {}, std::istream* login_input = nullptr);
} // namespace qpx::detail
