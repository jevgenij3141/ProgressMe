#pragma once

#include <gio/gio.h>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pme {

struct GoogleClient {
    std::string id;
    std::string secret;
};

struct CloudSettings {
    GoogleClient client;
    bool connected = false;
    std::string account;
    std::string path;
    std::string base;
    std::string base_hash;
};

struct CloudResult {
    CloudSettings settings;
    std::string observed_hash;
    std::optional<std::string> download;
    std::vector<std::string> conflict_files;
    std::vector<std::string> conflict_heads;
    bool conflict = false;
    std::string status;
};

enum class CloudAction { SignIn, SignOut, Sync, PublishLocal, RestoreCloud };

GoogleClient read_google_client(const std::string& path);
CloudSettings read_cloud_settings();
void save_cloud_settings(const CloudSettings& settings);
std::string content_hash(std::string_view content);
std::string local_cloud_hash(const std::string& path);
CloudResult run_cloud(CloudAction action, CloudSettings settings, const std::string& selected_path,
                      const std::vector<std::string>& acknowledged_heads, GCancellable* cancel,
                      const std::function<void(const std::string&)>& offer_sign_in_url);

} // namespace pme
