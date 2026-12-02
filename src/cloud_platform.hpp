#pragma once

#include <gio/gio.h>
#include <string>
#include <string_view>

namespace pme {

struct HttpResponse {
    int status;
    std::string body;
};

HttpResponse cloud_request(std::string_view method, const std::string& url, const std::string& access_token,
                           const std::string& content_type, const std::string& body, GCancellable* cancel);
std::string secure_random(size_t size);
std::string read_refresh_token(const std::string& id, GCancellable* cancel);
void store_refresh_token(const std::string& id, const std::string& token, GCancellable* cancel);
void delete_refresh_token(const std::string& id, GCancellable* cancel);
void check_cancelled(GCancellable* cancel);

} // namespace pme
