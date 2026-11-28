// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <string>

namespace qpx::detail {
struct OmeroCertificateVerification {
    bool verified;
    DWORD error;
    const char* reason;
};

OmeroCertificateVerification verify_omero_server_certificate(
    PCCERT_CONTEXT server_cert, HCERTSTORE exclusive_root_store, const std::wstring& host,
    bool check_revocation) noexcept;
} // namespace qpx::detail
#endif
