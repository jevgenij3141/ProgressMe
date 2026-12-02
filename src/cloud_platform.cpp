#include "i18n.hpp"
#include "cloud_platform.hpp"

#include <array>
#include <memory>
#include <stdexcept>

#ifdef G_OS_WIN32
#include <windows.h>
#include <bcrypt.h>
#include <wincred.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#include <fstream>
#include <libsecret/secret.h>
#endif

namespace pme {
namespace {

constexpr size_t response_limit = 64 * 1024 * 1024;
using Text = std::unique_ptr<char, decltype(&g_free)>;

#ifdef G_OS_WIN32
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

std::wstring wide(std::string_view text) {
    return {text.begin(), text.end()};
}

std::wstring credential_name(const std::string& id) {
    return L"ProgressMe:Google:" + wide(id);
}

void check_windows(bool success, const char* operation) {
    if (!success) throw std::runtime_error(std::string(operation) + " (Windows error " +
                                           std::to_string(GetLastError()) + ").");
}
#else
const SecretSchema token_schema = [] {
    SecretSchema schema{};
    schema.name = "io.github.progressme.ProgressMe.Google";
    schema.attributes[0] = {"client", SECRET_SCHEMA_ATTRIBUTE_STRING};
    return schema;
}();

void check_keyring(GError* error) {
    if (!error) return;
    const auto cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_error_free(error);
    if (cancelled) throw std::runtime_error(tr("Sync cancelled."));
    throw std::runtime_error(tr("Could not access the desktop keyring. Start or unlock a Secret Service keyring and try again."));
}
#endif

} // namespace

void check_cancelled(GCancellable* cancel) {
    if (g_cancellable_is_cancelled(cancel)) throw std::runtime_error(tr("Sync cancelled."));
}

std::string secure_random(size_t size) {
    std::string output(size, '\0');
#ifdef G_OS_WIN32
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(output.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
#else
    if (!std::ifstream("/dev/urandom", std::ios::binary).read(output.data(), output.size()))
#endif
        throw std::runtime_error(tr("Could not generate an OAuth security token."));
    return output;
}

HttpResponse cloud_request(std::string_view method, const std::string& url, const std::string& access_token,
                           const std::string& content_type, const std::string& body, GCancellable* cancel) {
    check_cancelled(cancel);
    if (!url.starts_with("https://") || access_token.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error(tr("Invalid cloud request."));
#ifdef G_OS_WIN32
    const auto boundary = url.find('/', 8);
    if (boundary == std::string::npos) throw std::runtime_error(tr("Invalid cloud URL."));
    Internet session(WinHttpOpen(L"Progress Me/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    check_windows(session != nullptr, tr("Could not start HTTPS"));
    check_windows(WinHttpSetTimeouts(session.get(), 6000, 7000, 10000, 10000), tr("Could not set HTTPS timeouts"));
    Internet connection(WinHttpConnect(session.get(), wide(std::string_view(url).substr(8, boundary - 8)).c_str(),
                                       INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    check_windows(connection != nullptr, tr("Could not connect to Google"));
    Internet request(WinHttpOpenRequest(connection.get(), wide(method).c_str(), wide(std::string_view(url).substr(boundary)).c_str(),
                                      nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE),
                     WinHttpCloseHandle);
    check_windows(request != nullptr, tr("Could not open HTTPS request"));
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    check_windows(WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof disabled),
                  tr("Could not configure HTTPS"));
    std::wstring headers;
    if (!content_type.empty()) headers += L"Content-Type: " + wide(content_type) + L"\r\n";
    if (!access_token.empty()) headers += L"Authorization: Bearer " + wide(access_token) + L"\r\n";
    check_windows(WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                  body.empty() ? nullptr : const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                  static_cast<DWORD>(body.size()), 0), tr("Could not send request to Google"));
    check_cancelled(cancel);
    check_windows(WinHttpReceiveResponse(request.get(), nullptr), tr("Could not receive response from Google"));
    DWORD status = 0, status_size = sizeof status;
    check_windows(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                                     &status, &status_size, nullptr), tr("Could not read the Google response status"));
    std::string result;
    std::array<char, 16384> buffer{};
    const auto deadline = g_get_monotonic_time() + 30 * G_TIME_SPAN_SECOND;
    for (DWORD received = 0;;) {
        check_cancelled(cancel);
        if (g_get_monotonic_time() > deadline) throw std::runtime_error(tr("The cloud response timed out."));
        check_windows(WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &received),
                      tr("Could not read the Google response"));
        if (received == 0) break;
        if (result.size() + received > response_limit) throw std::runtime_error(tr("The cloud response is too large."));
        result.append(buffer.data(), received);
    }
    return {static_cast<int>(status), std::move(result)};
#else
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) throw std::runtime_error(tr("Could not initialize HTTPS."));
    using Curl = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    Curl curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error(tr("Could not start HTTPS."));
    struct Headers {
        curl_slist* items = nullptr;
        ~Headers() { curl_slist_free_all(items); }
        void add(const std::string& header) {
            auto* next = curl_slist_append(items, header.c_str());
            if (!next) throw std::bad_alloc();
            items = next;
        }
    } headers;
    if (!content_type.empty()) headers.add("Content-Type: " + content_type);
    if (!access_token.empty()) headers.add("Authorization: Bearer " + access_token);
    std::string result;
    const std::string verb(method);
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_CUSTOMREQUEST, verb.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.items);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 7L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "Progress Me/1.1");
    if (method == "POST") {
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.data());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    }
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &result);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* context) -> size_t {
        const auto length = size * count;
        auto& output = *static_cast<std::string*>(context);
        if (length > response_limit - output.size()) return 0;
        try {
            output.append(data, length);
            return length;
        } catch (...) {
            return 0;
        }
    });
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, cancel);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, +[](void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        return g_cancellable_is_cancelled(static_cast<GCancellable*>(context));
    });
    const auto response = curl_easy_perform(curl.get());
    check_cancelled(cancel);
    if (response != CURLE_OK) throw std::runtime_error(std::string(tr("Google request failed: ")) + curl_easy_strerror(response) + ".");
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    return {static_cast<int>(status), std::move(result)};
#endif
}

std::string read_refresh_token(const std::string& id, GCancellable* cancel) {
    check_cancelled(cancel);
#ifdef G_OS_WIN32
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(credential_name(id).c_str(), CRED_TYPE_GENERIC, 0, &raw)) {
        if (GetLastError() == ERROR_NOT_FOUND) return {};
        check_windows(false, tr("Could not read the Windows credential"));
    }
    std::unique_ptr<CREDENTIALW, decltype(&CredFree)> entry(raw, CredFree);
    return std::string(reinterpret_cast<const char*>(entry->CredentialBlob), entry->CredentialBlobSize);
#else
    GError* error = nullptr;
    std::unique_ptr<char, decltype(&secret_password_free)> secret(
        secret_password_lookup_sync(&token_schema, cancel, &error, "client", id.c_str(), nullptr), secret_password_free);
    check_keyring(error);
    return secret ? secret.get() : "";
#endif
}

void store_refresh_token(const std::string& id, const std::string& token, GCancellable* cancel) {
    check_cancelled(cancel);
#ifdef G_OS_WIN32
    auto key = credential_name(id);
    CREDENTIALW entry{};
    entry.Type = CRED_TYPE_GENERIC;
    entry.TargetName = key.data();
    entry.CredentialBlobSize = static_cast<DWORD>(token.size());
    entry.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(token.data()));
    entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
    check_windows(CredWriteW(&entry, 0), tr("Could not save the Windows credential"));
#else
    GError* error = nullptr;
    if (!secret_password_store_sync(&token_schema, SECRET_COLLECTION_DEFAULT, "Progress Me – Google Drive",
                                    token.c_str(), cancel, &error, "client", id.c_str(), nullptr)) {
        check_keyring(error);
        throw std::runtime_error(tr("Could not save the Google authorization in the desktop keyring."));
    }
#endif
}

void delete_refresh_token(const std::string& id, GCancellable* cancel) {
    check_cancelled(cancel);
#ifdef G_OS_WIN32
    if (!CredDeleteW(credential_name(id).c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
        check_windows(false, tr("Could not remove the Windows credential"));
#else
    GError* error = nullptr;
    secret_password_clear_sync(&token_schema, cancel, &error, "client", id.c_str(), nullptr);
    check_keyring(error);
#endif
}

} // namespace pme
