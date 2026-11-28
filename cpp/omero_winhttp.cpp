#include "qupathxx/omero.hpp"
#include "qupathxx/workflow.hpp"
#include "omero_tls.hpp"
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <winhttp.h>
#endif

namespace qpx {
namespace {
void validate_tls_policy(const OmeroTlsOptions& options) {
    if (!options.require_tls12_or_higher)
        throw std::invalid_argument("OMERO HTTPS requires TLS 1.2 or higher");
    if (options.ca_bundle_path.size() > 4096 ||
        options.ca_bundle_path.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid OMERO CA bundle path");
}

#ifdef _WIN32
using Certificate = std::unique_ptr<const CERT_CONTEXT, decltype(&CertFreeCertificateContext)>;
using CertificateChain = std::unique_ptr<const CERT_CHAIN_CONTEXT, decltype(&CertFreeCertificateChain)>;
using ChainEngine = std::unique_ptr<void, decltype(&CertFreeCertificateChainEngine)>;
struct CloseStore {
    void operator()(HCERTSTORE store) const noexcept { CertCloseStore(store, 0); }
};
using CertificateStore = std::unique_ptr<void, CloseStore>;

std::string read_ca_bundle(const std::string& name) {
    namespace fs = std::filesystem;
    constexpr std::uintmax_t max_bytes = 2u * 1024 * 1024;
    const auto path = fs::u8path(name);
    std::error_code error;
    if (!fs::is_regular_file(path, error))
        throw std::invalid_argument("OMERO CA bundle must be an existing regular file");
    const auto size = fs::file_size(path, error);
    if (error || size == 0 || size > max_bytes)
        throw std::invalid_argument("OMERO CA bundle must contain 1 byte to 2 MiB");
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::invalid_argument("Cannot open OMERO CA bundle");
    std::string pem(static_cast<std::size_t>(size) + 1, '\0');
    file.read(pem.data(), static_cast<std::streamsize>(pem.size()));
    if (file.bad() || file.gcount() != static_cast<std::streamsize>(size))
        throw std::invalid_argument("OMERO CA bundle was unreadable or changed size");
    pem.resize(static_cast<std::size_t>(size));
    return pem;
}

std::string_view pem_line(std::string_view& pem) {
    const auto end = pem.find_first_of("\r\n");
    const auto line = pem.substr(0, end);
    if (end == std::string_view::npos) {
        pem = {};
    } else {
        const bool crlf = pem[end] == '\r' && end + 1 < pem.size() && pem[end + 1] == '\n';
        pem.remove_prefix(end + (crlf ? 2 : 1));
    }
    return line;
}

bool single_der_sequence(const std::vector<BYTE>& der) {
    if (der.size() < 2 || der[0] != 0x30)
        return false;
    std::size_t length = der[1];
    std::size_t header = 2;
    if (length >= 128) {
        const auto count = length & 0x7f;
        if (!count || count > 3 || der.size() < 2 + count || der[2] == 0)
            return false;
        length = 0;
        for (std::size_t i = 0; i < count; ++i)
            length = (length << 8) | der[header++];
        if (length < 128)
            return false;
    }
    return length == der.size() - header;
}

std::vector<BYTE> load_omero_ca_bundle_der(std::string_view& pem) {
    constexpr std::string_view end = "-----END CERTIFICATE-----";
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    auto line = pem_line(pem);
    for (; !line.empty() && line != end; line = pem_line(pem))
        encoded.append(line);
    if (line != end)
        throw std::invalid_argument("Invalid OMERO CA bundle PEM certificate framing");

    const auto equal = encoded.find('=');
    const auto padding = equal == std::string::npos ? 0 : encoded.size() - equal;
    if (encoded.empty() || encoded.size() % 4 || padding > 2 ||
        encoded.find_first_not_of(alphabet) < (encoded.size() - padding) ||
        (padding && encoded.find_first_not_of('=', equal) != std::string::npos))
        throw std::invalid_argument("Invalid Base64 in OMERO CA bundle");
    if (padding) {
        const auto last = alphabet.find(encoded[equal - 1]);
        if ((last & (padding == 2 ? 0x0f : 0x03)) != 0)
            throw std::invalid_argument("Invalid Base64 padding in OMERO CA bundle");
    }
    constexpr DWORD format = CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT;
    const auto encoded_size = static_cast<DWORD>(encoded.size());
    DWORD bytes = 0;
    if (!CryptStringToBinaryA(encoded.data(), encoded_size, format, nullptr, &bytes, nullptr, nullptr))
        throw std::invalid_argument("Invalid Base64 in OMERO CA bundle");
    std::vector<BYTE> der(bytes);
    if (!CryptStringToBinaryA(encoded.data(), encoded_size, format, der.data(), &bytes, nullptr, nullptr))
        throw std::invalid_argument("Invalid Base64 in OMERO CA bundle");
    der.resize(bytes);
    return der;
}

CertificateStore load_ca_bundle(const std::string& path) {
    const auto pem = read_ca_bundle(path);
    CertificateStore store(CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr));
    if (!store)
        throw std::runtime_error("Cannot open the OMERO in-memory CA bundle store");
    bool found = false;
    std::string_view remaining = pem;
    while (!remaining.empty()) {
        const auto line = pem_line(remaining);
        if (line.find_first_not_of(" \t") == std::string_view::npos)
            continue;
        if (line != "-----BEGIN CERTIFICATE-----")
            throw std::invalid_argument("Invalid OMERO CA bundle PEM certificate framing");
        const auto der = load_omero_ca_bundle_der(remaining);
        const auto bytes = static_cast<DWORD>(der.size());
        DWORD signed_size = 0;
        if (!single_der_sequence(der) ||
            !CryptDecodeObjectEx(X509_ASN_ENCODING, X509_CERT, der.data(), bytes, 0, nullptr,
                                 nullptr, &signed_size))
            throw std::invalid_argument("Invalid DER X.509 certificate in OMERO CA bundle");
        const Certificate cert(CertCreateCertificateContext(X509_ASN_ENCODING, der.data(), bytes),
                               CertFreeCertificateContext);
        if (!cert)
            throw std::invalid_argument("Invalid DER X.509 certificate in OMERO CA bundle");
        if (!CertAddCertificateContextToStore(store.get(), cert.get(), CERT_STORE_ADD_ALWAYS, nullptr))
            throw std::runtime_error("Cannot add certificate to the OMERO in-memory CA bundle store");
        found = true;
    }
    if (!found)
        throw std::invalid_argument("OMERO CA bundle contains no PEM certificates");
    return store;
}

const char* certificate_error(DWORD error) noexcept {
    switch (error) {
    case static_cast<DWORD>(CERT_E_UNTRUSTEDROOT):
    case static_cast<DWORD>(CERT_E_UNTRUSTEDCA):
    case static_cast<DWORD>(CERT_E_CHAINING):
        return "untrusted root CA or incomplete certificate chain";
    case static_cast<DWORD>(CERT_E_CN_NO_MATCH):
        return "server certificate hostname mismatch";
    case static_cast<DWORD>(CERT_E_EXPIRED):
    case static_cast<DWORD>(CERT_E_VALIDITYPERIODNESTING):
        return "server certificate or issuer is expired or not yet valid";
    case static_cast<DWORD>(CRYPT_E_REVOKED):
    case static_cast<DWORD>(CERT_E_REVOKED):
        return "certificate was revoked";
    case static_cast<DWORD>(CERT_E_REVOCATION_FAILURE):
    case static_cast<DWORD>(CRYPT_E_REVOCATION_OFFLINE):
    case static_cast<DWORD>(CRYPT_E_NO_REVOCATION_CHECK):
    case static_cast<DWORD>(CRYPT_E_NO_REVOCATION_DLL):
    case static_cast<DWORD>(CRYPT_E_NOT_IN_REVOCATION_DATABASE):
        return "certificate revocation check failed";
    case static_cast<DWORD>(CERT_E_WRONG_USAGE):
    case static_cast<DWORD>(CERT_E_PURPOSE):
        return "invalid certificate usage for TLS server authentication";
    case static_cast<DWORD>(TRUST_E_CERT_SIGNATURE):
    case static_cast<DWORD>(NTE_BAD_SIGNATURE):
        return "invalid certificate signature";
    case static_cast<DWORD>(TRUST_E_EXPLICIT_DISTRUST):
        return "certificate is explicitly distrusted";
    case static_cast<DWORD>(TRUST_E_BASIC_CONSTRAINTS):
        return "invalid certificate CA constraints";
    default:
        return nullptr;
    }
}

const char* chain_trust_error(DWORD flags) noexcept {
    if (flags & CERT_TRUST_IS_REVOKED)
        return "certificate was revoked";
    if (flags & (CERT_TRUST_IS_NOT_TIME_VALID | CERT_TRUST_IS_NOT_TIME_NESTED))
        return "server certificate or issuer is expired or not yet valid";
    if (flags & CERT_TRUST_IS_NOT_SIGNATURE_VALID)
        return "invalid certificate signature";
    if (flags & CERT_TRUST_IS_NOT_VALID_FOR_USAGE)
        return "invalid certificate usage for TLS server authentication";
    if (flags & (CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN))
        return "untrusted root CA or incomplete certificate chain";
    if (flags & (CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION))
        return "certificate revocation check failed";
    return "invalid certificate chain or TLS policy";
}
#endif
} // namespace

void OmeroTlsOptions::validate() const {
    validate_tls_policy(*this);
    if (ca_bundle_path.empty())
        return;
#ifdef _WIN32
    load_ca_bundle(ca_bundle_path);
#else
    throw std::invalid_argument("OMERO CA bundle validation is currently supported on Windows");
#endif
}

#ifdef _WIN32
detail::OmeroCertificateVerification detail::verify_omero_server_certificate(
    PCCERT_CONTEXT server_cert, HCERTSTORE exclusive_root_store, const std::wstring& host,
    bool check_revocation) noexcept {
    if (!server_cert || !server_cert->pCertInfo || host.empty() || host.find(L'\0') != std::wstring::npos)
        return {false, ERROR_INVALID_PARAMETER, "missing server certificate or hostname"};
    if (CertVerifyTimeValidity(nullptr, server_cert->pCertInfo) != 0) {
        constexpr auto error = static_cast<DWORD>(CERT_E_EXPIRED);
        return {false, error, certificate_error(error)};
    }
    ChainEngine engine(nullptr, CertFreeCertificateChainEngine);
    if (exclusive_root_store) {
        CERT_CHAIN_ENGINE_CONFIG config{};
        config.cbSize = sizeof(config);
        config.hExclusiveRoot = exclusive_root_store;
        HCERTCHAINENGINE handle = nullptr;
        if (!CertCreateCertificateChainEngine(&config, &handle))
            return {false, GetLastError(), "cannot create the exclusive CA chain engine"};
        engine.reset(handle);
    }

    char server_auth[] = szOID_PKIX_KP_SERVER_AUTH;
    LPSTR usages[] = {server_auth};
    CERT_CHAIN_PARA parameters{};
    parameters.cbSize = sizeof(parameters);
    parameters.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    parameters.RequestedUsage.Usage.cUsageIdentifier = 1;
    parameters.RequestedUsage.Usage.rgpszUsageIdentifier = usages;
    DWORD flags = exclusive_root_store ? CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE : 0;
    if (check_revocation)
        flags |= CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT;
    PCCERT_CHAIN_CONTEXT built = nullptr;
    if (!CertGetCertificateChain(engine.get(), server_cert, nullptr, server_cert->hCertStore,
                                 &parameters, flags, nullptr, &built))
        return {false, GetLastError(), "cannot build the server certificate chain"};
    const CertificateChain chain(built, CertFreeCertificateChain);

    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
    ssl.cbSize = sizeof(ssl);
    ssl.dwAuthType = AUTHTYPE_SERVER;
    ssl.fdwChecks = 0;
    ssl.pwszServerName = const_cast<wchar_t*>(host.c_str()); // Input to the SSL policy.
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize = sizeof(policy);
    policy.pvExtraPolicyPara = &ssl;
    CERT_CHAIN_POLICY_STATUS status{};
    status.cbSize = sizeof(status);
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain.get(), &policy, &status))
        return {false, GetLastError(), "cannot evaluate the server certificate SSL policy"};
    const auto trust_errors = chain->TrustStatus.dwErrorStatus;
    if (status.dwError || trust_errors) {
        const auto* reason = certificate_error(status.dwError);
        return {false, status.dwError ? status.dwError : trust_errors,
                reason ? reason : chain_trust_error(trust_errors)};
    }
    return {true, ERROR_SUCCESS, nullptr};
}

namespace {
[[noreturn]] void winhttp_failure(const char* stage, DWORD error) {
    throw std::runtime_error(std::string("OMERO HTTPS ") + stage + " failed (Windows error " +
                             std::to_string(error) + ")");
}
void checked(BOOL ok, const char* stage = "WinHTTP") {
    if (!ok)
        winhttp_failure(stage, GetLastError());
}
struct Handle {
    HINTERNET value = nullptr;
    explicit Handle(HINTERNET v) : value(v) {
        checked(v != nullptr);
    }
    ~Handle() {
        close();
    }
    Handle(const Handle&) = delete;
    void close() noexcept {
        if (value) {
            const auto handle = value;
            value = nullptr;
            WinHttpCloseHandle(handle);
        }
    }
};

const char* winhttp_tls_error(DWORD error) noexcept {
    switch (error) {
    case ERROR_WINHTTP_SECURE_FAILURE:
        return "server certificate validation failed";
    case ERROR_WINHTTP_SECURE_INVALID_CA:
        return "untrusted root CA";
    case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
        return "server certificate hostname mismatch";
    case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
        return "server certificate or issuer is expired or not yet valid";
    case ERROR_WINHTTP_SECURE_CERT_REVOKED:
        return "certificate was revoked";
    case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:
        return "certificate revocation check failed";
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
        return "secure channel or TLS handshake failed";
    case ERROR_WINHTTP_SECURE_INVALID_CERT:
        return "invalid server certificate or chain";
    case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
        return "invalid certificate usage for TLS server authentication";
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
        return "server requires a client certificate";
    default:
        return nullptr;
    }
}

std::string secure_failure_message(DWORD flags) {
    constexpr std::pair<DWORD, const char*> reasons[] = {
        {WINHTTP_CALLBACK_STATUS_FLAG_CERT_REV_FAILED, "certificate revocation check failed"},
        {WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CERT, "invalid server certificate or chain"},
        {WINHTTP_CALLBACK_STATUS_FLAG_CERT_REVOKED, "certificate was revoked"},
        {WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA, "untrusted root CA"},
        {WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID, "server certificate hostname mismatch"},
        {WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID, "server certificate or issuer is expired or not yet valid"},
        {WINHTTP_CALLBACK_STATUS_FLAG_SECURITY_CHANNEL_ERROR, "secure channel or TLS handshake failed"}};
    std::string message;
    for (const auto& [flag, reason] : reasons) {
        if (!(flags & flag))
            continue;
        if (!message.empty())
            message += ", ";
        message += reason;
    }
    return message;
}

[[noreturn]] void tls_refused(const char* reason, DWORD error) {
    throw std::runtime_error(std::string("OMERO HTTPS TLS refused: ") + reason +
                             " (Windows status " + std::to_string(error) + ")");
}

// The session is synchronous and the context lives through every request call.
class RequestTls {
  public:
    RequestTls(Handle& request, HCERTSTORE roots, const std::wstring& host, bool check_revocation)
        : request_(request), roots_(roots), host_(host), check_revocation_(check_revocation) {
        constexpr DWORD notifications =
            WINHTTP_CALLBACK_FLAG_SECURE_FAILURE | WINHTTP_CALLBACK_FLAG_SEND_REQUEST;
        checked(WinHttpSetStatusCallback(request_.value, status_callback, notifications, 0) !=
                    WINHTTP_INVALID_STATUS_CALLBACK, "TLS callback registration");
    }
    ~RequestTls() { unregister_callback(); }
    RequestTls(const RequestTls&) = delete;

    DWORD_PTR context() noexcept { return reinterpret_cast<DWORD_PTR>(this); }

    void check_call(BOOL ok, const char* stage) const {
        const auto error = ok ? ERROR_SUCCESS : GetLastError();
        if (ca_verification_.reason)
            tls_refused(ca_verification_.reason, ca_verification_.error);
        if (error == ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE || error == ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED)
            tls_refused(winhttp_tls_error(error), error);
        if (failure_flags_) {
            const auto reason = secure_failure_message(failure_flags_);
            if (!reason.empty())
                tls_refused(reason.c_str(), ok ? failure_flags_ : error);
        }
        if (const auto* reason = winhttp_tls_error(error))
            tls_refused(reason, error);
        if (failure_flags_)
            tls_refused("secure connection failed certificate validation", failure_flags_);
        if (!ok)
            winhttp_failure(stage, error);
        if (roots_ && !ca_verification_.verified)
            tls_refused("verification against the explicit CA bundle did not run", ERROR_INVALID_DATA);
    }

  private:
    Handle& request_;
    HCERTSTORE roots_;
    const std::wstring& host_;
    bool check_revocation_;
    DWORD failure_flags_ = 0;
    detail::OmeroCertificateVerification ca_verification_{false, ERROR_SUCCESS, nullptr};

    void unregister_callback() noexcept {
        if (request_.value)
            WinHttpSetStatusCallback(request_.value, nullptr, 0, 0);
    }

    static void CALLBACK status_callback(HINTERNET request, DWORD_PTR context, DWORD status,
                                         LPVOID information, DWORD length) noexcept {
        if (!context)
            return;
        auto& tls = *reinterpret_cast<RequestTls*>(context);
        if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE && information && length == sizeof(DWORD)) {
            DWORD flags;
            std::memcpy(&flags, information, sizeof(flags));
            tls.failure_flags_ |= flags;
        }
        if (status != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST || !tls.roots_)
            return;

        PCCERT_CONTEXT server = nullptr;
        DWORD size = sizeof(server);
        const auto queried = WinHttpQueryOption(request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &server, &size);
        const auto error = queried ? ERROR_INVALID_DATA : GetLastError();
        const Certificate certificate(server, CertFreeCertificateContext);
        tls.ca_verification_ = queried && certificate && size == sizeof(server)
                                   ? detail::verify_omero_server_certificate(
                                         certificate.get(), tls.roots_, tls.host_, tls.check_revocation_)
                                   : detail::OmeroCertificateVerification{
                                         false, error, "cannot obtain the server certificate for CA bundle verification"};
        if (!tls.ca_verification_.verified || tls.failure_flags_) {
            // Closing from this informational callback aborts the synchronous send
            // before WinHTTP transmits the HTTP headers.
            tls.unregister_callback();
            tls.request_.close();
        }
    }
};

std::wstring wide(const std::string& s) {
    const auto n =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n)
        throw std::invalid_argument("Invalid HTTPS UTF-8");
    std::wstring w(n, 0);
    checked(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), w.data(),
                                n) != 0);
    return w;
}
std::string utf8(const std::wstring& w) {
    if (w.empty())
        return {};
    const auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()),
                                       nullptr, 0, nullptr, nullptr);
    if (!n)
        throw std::invalid_argument("Invalid HTTPS header text");
    std::string s(n, 0);
    checked(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), s.data(), n,
                                nullptr, nullptr) != 0);
    return s;
}
std::string header(HINTERNET request, DWORD id) {
    DWORD size = 0;
    if (!WinHttpQueryHeaders(request, id, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                             WINHTTP_NO_HEADER_INDEX)) {
        if (GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND)
            return {};
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            checked(FALSE);
    }
    if (size > 16384)
        throw std::length_error("OMERO response header exceeds limit");
    std::vector<wchar_t> buffer(size / sizeof(wchar_t) + 1);
    checked(WinHttpQueryHeaders(request, id, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size,
                                WINHTTP_NO_HEADER_INDEX));
    return utf8(std::wstring(buffer.data(), size / sizeof(wchar_t)));
}
std::unique_ptr<Handle> open_session(bool bypass_proxy = false) {
    auto session = std::make_unique<Handle>(WinHttpOpen(
        L"qupathxx-omero/1", bypass_proxy ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session->value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        const auto error = GetLastError();
        if (error != ERROR_INVALID_PARAMETER)
            tls_refused("could not enforce TLS 1.2 or higher", error);
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (!WinHttpSetOption(session->value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)))
            tls_refused("could not enforce TLS 1.2", GetLastError());
    }
    return session;
}
class Transport final : public OmeroSessionTransport {
  public:
    explicit Transport(const OmeroTlsOptions& options) : check_revocation_(options.check_revocation) {
        validate_tls_policy(options);
        if (!options.ca_bundle_path.empty())
            roots_ = load_ca_bundle(options.ca_bundle_path);
    }

    OmeroHttpResponse get(const std::string& url, std::size_t limit, std::uint32_t timeout,
                          const std::atomic<bool>* cancelled) override {
        return request(url, limit, timeout, cancelled, nullptr);
    }
    void begin_session(const std::string& https_base) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (session_)
            throw std::logic_error("OMERO transport already owns a private session");
        if (https_base.empty() || https_base.back() != '/')
            throw std::invalid_argument("OMERO session requires a canonical HTTPS base");
        base_ = https_base;
        session_ = open_session(https_base.rfind("https://127.0.0.1:", 0) == 0 ||
                                https_base.rfind("https://127.0.0.1/", 0) == 0);
    }
    void end_session() noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        session_.reset();
        base_.clear();
    }
    OmeroHttpResponse session_get(const std::string& url, std::size_t limit, std::uint32_t timeout,
                                  const std::atomic<bool>* cancelled) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || url.rfind(base_, 0) != 0 || url.find_first_of("%\\#\r\n") != std::string::npos ||
            url.find('\0') != std::string::npos || url.find("..", base_.size()) != std::string::npos)
            throw std::invalid_argument("OMERO session request leaves the selected HTTPS base");
        return request(url, limit, timeout, cancelled, session_.get());
    }
    OmeroHttpResponse post_login(const std::string& form, std::size_t limit, std::uint32_t timeout,
                                 const std::atomic<bool>* cancelled) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || form.empty() || form.size() > 16 * 1024)
            throw std::invalid_argument("Invalid OMERO login request");
        return request(base_ + "api/v0/login/", limit, timeout, cancelled, session_.get(), &form);
    }
    OmeroHttpResponse post_roi_update(const std::string& json, const std::string& csrf, std::size_t limit,
                                      std::uint32_t timeout, const std::atomic<bool>* cancelled) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || json.empty() || json.size() > 16u * 1024 * 1024 || csrf.empty() || csrf.size() > 128 ||
            csrf.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos)
            throw std::invalid_argument("Invalid OMERO ROI update request");
        return request(base_ + "iviewer/persist_rois/", limit, timeout, cancelled, session_.get(), &json, csrf);
    }

  private:
    const bool check_revocation_;
    CertificateStore roots_;
    std::mutex mutex_;
    std::unique_ptr<Handle> session_;
    std::string base_;

    OmeroHttpResponse request(const std::string& url, std::size_t limit, std::uint32_t timeout,
                              const std::atomic<bool>* cancelled, Handle* session,
                              const std::string* payload = nullptr, const std::string& csrf = {}) {
        workflow_checkpoint(cancelled);
        if (url.size() > 4096 || !limit || limit > 64u * 1024 * 1024 || timeout < 100 ||
            timeout > 60000)
            throw std::invalid_argument("Invalid native HTTPS request limits");
        const auto started = std::chrono::steady_clock::now();
        const auto checkpoint = [&] {
            workflow_checkpoint(cancelled);
            if (std::chrono::steady_clock::now() - started > std::chrono::milliseconds(timeout))
                throw std::runtime_error("OMERO HTTPS request exceeded its deadline");
        };
        const auto address = wide(url);
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
            parts.dwUserNameLength = parts.dwPasswordLength = DWORD(-1);
        checked(WinHttpCrackUrl(address.c_str(), DWORD(address.size()), 0, &parts));
        if (parts.nScheme != INTERNET_SCHEME_HTTPS || parts.dwUserNameLength ||
            parts.dwPasswordLength || !parts.dwHostNameLength)
            throw std::invalid_argument("OMERO transport requires HTTPS without URL credentials");
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        auto path = parts.dwUrlPathLength ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength)
                                          : std::wstring(L"/");
        if (parts.dwExtraInfoLength)
            path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        const auto anonymous = session ? nullptr : open_session(host == L"127.0.0.1");
        const auto handle = session ? session->value : anonymous->value;
        checked(WinHttpSetTimeouts(handle, int(timeout), int(timeout), int(timeout),
                                   int(timeout)));
        Handle connection(WinHttpConnect(handle, host.c_str(), parts.nPort, 0));
        const auto referer = payload ? wide(base_) : std::wstring{};
        Handle request(WinHttpOpenRequest(connection.value, payload ? L"POST" : L"GET", path.c_str(), nullptr,
                                          payload ? referer.c_str() : WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE));
        DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
        if (!session)
            disable |= WINHTTP_DISABLE_COOKIES;
        if (roots_)
            disable |= WINHTTP_DISABLE_KEEP_ALIVE; // Keep custom-trust connections out of the pool.
        checked(WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable,
                                 sizeof(disable)));
        DWORD policy = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        checked(WinHttpSetOption(request.value, WINHTTP_OPTION_AUTOLOGON_POLICY, &policy,
                                 sizeof(policy)));
        RequestTls tls_ctx(request, roots_.get(), host, check_revocation_);
        if (roots_) {
            DWORD security = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
            checked(WinHttpSetOption(request.value, WINHTTP_OPTION_SECURITY_FLAGS, &security,
                                     sizeof(security)), "explicit CA configuration");
        } else if (check_revocation_) {
            DWORD revocation = WINHTTP_ENABLE_SSL_REVOCATION;
            checked(WinHttpSetOption(request.value, WINHTTP_OPTION_ENABLE_FEATURE, &revocation,
                                     sizeof(revocation)), "certificate revocation configuration");
        }
        checkpoint();
        std::wstring headers = L"Accept: application/json, image/jpeg\r\nAccept-Encoding: identity\r\n";
        if (!csrf.empty())
            headers += L"Content-Type: application/json\r\nX-CSRFToken: " + wide(csrf) + L"\r\n";
        else if (payload)
            headers += L"Content-Type: application/x-www-form-urlencoded\r\n";
        const DWORD length = payload ? static_cast<DWORD>(payload->size()) : 0;
        // Hold POST data until the explicit CA check has passed.
        const bool defer_payload = payload && roots_;
        tls_ctx.check_call(
            WinHttpSendRequest(request.value, headers.c_str(), DWORD(-1),
                               payload && !defer_payload ? const_cast<char*>(payload->data()) : WINHTTP_NO_REQUEST_DATA,
                               defer_payload ? 0 : length, length, tls_ctx.context()), "SendRequest");
        if (defer_payload) {
            checkpoint();
            DWORD written = 0;
            tls_ctx.check_call(WinHttpWriteData(request.value, payload->data(), length, &written),
                               "WriteData");
            if (written != length)
                throw std::runtime_error("Incomplete OMERO HTTPS request body");
        }
        checkpoint();
        tls_ctx.check_call(WinHttpReceiveResponse(request.value, nullptr), "ReceiveResponse");
        checkpoint();
        OmeroHttpResponse out;
        DWORD status_bytes = sizeof(DWORD);
        checked(WinHttpQueryHeaders(
            request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &out.status, &status_bytes, WINHTTP_NO_HEADER_INDEX));
        out.content_type = header(request.value, WINHTTP_QUERY_CONTENT_TYPE);
        out.location = header(request.value, WINHTTP_QUERY_LOCATION);
        const auto encoding = header(request.value, WINHTTP_QUERY_CONTENT_ENCODING);
        if (!encoding.empty() && encoding != "identity")
            throw std::invalid_argument("Unsupported compressed OMERO HTTP response");
        const auto declared = header(request.value, WINHTTP_QUERY_CONTENT_LENGTH);
        std::optional<std::size_t> expected;
        if (!declared.empty()) {
            std::uint64_t n = 0;
            const auto p = std::from_chars(declared.data(), declared.data() + declared.size(), n);
            if (p.ec != std::errc{} || p.ptr != declared.data() + declared.size() || n > limit)
                throw std::length_error(
                    "OMERO Content-Length is invalid or exceeds the response limit");
            expected = std::size_t(n);
            out.body.reserve(*expected);
        }
        std::array<std::uint8_t, 65536> buffer;
        for (;;) {
            checkpoint();
            DWORD read = 0;
            tls_ctx.check_call(WinHttpReadData(request.value, buffer.data(), DWORD(buffer.size()), &read),
                               "ReadData");
            checkpoint();
            if (!read)
                break;
            if (read > limit - out.body.size())
                throw std::length_error("OMERO streaming response exceeds byte limit");
            out.body.insert(out.body.end(), buffer.begin(), buffer.begin() + read);
        }
        if (expected && out.body.size() != *expected)
            throw std::runtime_error("Truncated OMERO HTTP response");
        return out;
    }
};
} // namespace
std::shared_ptr<OmeroTransport> native_omero_transport() {
    return native_omero_transport(OmeroTlsOptions{});
}
std::shared_ptr<OmeroTransport> native_omero_transport(const OmeroTlsOptions& options) {
    return std::make_shared<Transport>(options);
}
#else
std::shared_ptr<OmeroTransport> native_omero_transport() {
    return native_omero_transport(OmeroTlsOptions{});
}
std::shared_ptr<OmeroTransport> native_omero_transport(const OmeroTlsOptions& options) {
    options.validate();
    throw std::runtime_error("Native OMERO HTTPS transport is currently supported on Windows");
}
#endif
} // namespace qpx
