#include "i18n.hpp"
#include "cloud.hpp"
#include "cloud_platform.hpp"
#include "storage.hpp"

#include <algorithm>
#include <json-glib/json-glib.h>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

namespace pme {
namespace {

using Text = std::unique_ptr<char, decltype(&g_free)>;
using Parser = std::unique_ptr<JsonParser, decltype(&g_object_unref)>;
using KeyFile = std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)>;
template<class T> using Object = std::unique_ptr<T, decltype(&g_object_unref)>;
constexpr auto auth_url = "https://accounts.google.com/o/oauth2/v2/auth";
constexpr auto token_url = "https://oauth2.googleapis.com/token";
constexpr auto userinfo_url = "https://openidconnect.googleapis.com/v1/userinfo";
constexpr auto drive_api = "https://www.googleapis.com/drive/v3/files";
constexpr auto upload_url = "https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart&fields=id";
constexpr auto snapshot_name = "Progress Me snapshot.pme";
constexpr std::string_view snapshot_header = "Progress Me snapshot v1\n";

struct Revision {
    std::string id;
    std::string hash;
    std::string time;
    std::vector<std::string> parents;
};

struct Token {
    std::string access;
    std::string refresh;
};

std::string config_path() {
    return app_path(g_get_user_config_dir(), "cloud.conf");
}

void check_gio(GError* error) {
    if (!error) return;
    const std::string message(error->message);
    g_error_free(error);
    throw std::runtime_error(message);
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 256 && std::all_of(id.begin(), id.end(),
        [](char c) { return g_ascii_isalnum(c) || c == '_' || c == '-'; });
}

bool valid_hash(std::string_view hash) {
    return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char c) { return g_ascii_isxdigit(c); });
}

Parser parse_json(std::string_view body) {
    Parser parser(json_parser_new(), g_object_unref);
    if (!json_parser_load_from_data(parser.get(), body.empty() ? "" : body.data(), body.size(), nullptr))
        throw std::runtime_error(tr("Invalid JSON response or OAuth client file."));
    auto* root = json_parser_get_root(parser.get());
    if (!root || !JSON_NODE_HOLDS_OBJECT(root))
        throw std::runtime_error(tr("Invalid JSON response or OAuth client file."));
    return parser;
}

std::string json_string(JsonObject* object, const char* field) {
    auto* member = json_object_get_member(object, field);
    if (!member || !JSON_NODE_HOLDS_VALUE(member) || json_node_get_value_type(member) != G_TYPE_STRING) return {};
    return json_node_get_string(member);
}

JsonArray* json_list(JsonObject* object, const char* field) {
    auto* member = json_object_get_member(object, field);
    if (!member || !JSON_NODE_HOLDS_ARRAY(member)) throw std::runtime_error(tr("Google returned an invalid file list."));
    return json_node_get_array(member);
}

std::string url_encode(std::string_view value) {
    Text output(g_uri_escape_string(std::string(value).c_str(), nullptr, false), g_free);
    return output.get();
}

std::string form(std::initializer_list<std::pair<std::string_view, std::string_view>> values) {
    std::string body;
    for (const auto& [key, value] : values) {
        if (!body.empty()) body += '&';
        body += key;
        body += '=';
        body += url_encode(value);
    }
    return body;
}

std::string base64_url(std::string_view bytes) {
    Text out(g_base64_encode(reinterpret_cast<const guchar*>(bytes.data()), bytes.size()), g_free);
    std::string result(out.get());
    std::replace(result.begin(), result.end(), '+', '-');
    std::replace(result.begin(), result.end(), '/', '_');
    result.erase(result.find_last_not_of('=') + 1);
    return result;
}

void require_success(const HttpResponse& response, const char* operation) {
    if (response.status < 200 || response.status >= 300)
        throw std::runtime_error(std::string(operation) + " (HTTP " + std::to_string(response.status) + ").");
}

std::string drive_error(const HttpResponse& response) {
    if (response.status != 403) return {};
    Parser parser(json_parser_new(), g_object_unref);
    if (!json_parser_load_from_data(parser.get(), response.body.c_str(), response.body.size(), nullptr)) return {};
    auto* root = json_parser_get_root(parser.get());
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return {};
    auto* node = json_object_get_member(json_node_get_object(root), "error");
    if (!node || !JSON_NODE_HOLDS_OBJECT(node)) return {};
    auto* error = json_node_get_object(node);
    std::set<std::string> reasons;
    std::string project;
    for (const char* key : {"errors", "details"}) {
        auto* list = json_object_get_member(error, key);
        if (!list || !JSON_NODE_HOLDS_ARRAY(list)) continue;
        auto* items = json_node_get_array(list);
        for (guint i = 0; i < json_array_get_length(items); ++i) {
            auto* item = json_array_get_element(items, i);
            if (!JSON_NODE_HOLDS_OBJECT(item)) continue;
            auto* detail = json_node_get_object(item);
            auto reason = json_string(detail, "reason");
            if (reason == "SERVICE_DISABLED") {
                auto* node = json_object_get_member(detail, "metadata");
                if (node && JSON_NODE_HOLDS_OBJECT(node)) {
                    constexpr std::string_view prefix = "projects/";
                    const auto consumer = json_string(json_node_get_object(node), "consumer");
                    if (consumer.starts_with(prefix) && consumer.size() > prefix.size() &&
                        std::all_of(consumer.begin() + prefix.size(), consumer.end(), [](char c) { return g_ascii_isdigit(c); }))
                        project = consumer.substr(prefix.size());
                }
            }
            reasons.insert(std::move(reason));
        }
    }
    if (reasons.contains("SERVICE_DISABLED") || reasons.contains("accessNotConfigured")) {
        const auto target = project.empty() ? std::string(tr("the Google Cloud project for your OAuth client"))
                                            : tr("Google Cloud project ") + project;
        return tr("Enable Google Drive API in ") + target + tr(". Wait a few minutes, then select Sync Now.");
    }
    if (reasons.contains("ACCESS_TOKEN_SCOPE_INSUFFICIENT") || reasons.contains("insufficientPermissions"))
        return tr("Google Drive permission is missing. Select Sign in again and grant Progress Me access to its app data.");
    if (reasons.contains("domainPolicy"))
        return tr("Your organization blocks this Google Drive connection. Check with your Google Workspace administrator.");
    return {};
}

void require_drive_success(const HttpResponse& response, const char* operation) {
    auto reason = drive_error(response);
    if (!reason.empty()) throw std::runtime_error(std::move(reason));
    require_success(response, operation);
}

Token token_request(const std::string& body, GCancellable* cancel) {
    const auto response = cloud_request("POST", token_url, {}, "application/x-www-form-urlencoded", body, cancel);
    if (response.status == 400 || response.status == 401) {
        const auto parser = parse_json(response.body);
        const auto reason = json_string(json_node_get_object(json_parser_get_root(parser.get())), "error");
        if (reason == "invalid_grant") throw std::runtime_error(tr("Google authorization expired or was revoked. Sign in again."));
        if (reason == "invalid_client" || reason == "unauthorized_client")
            throw std::runtime_error(tr("Google rejected the OAuth client. Check the Desktop app credentials."));
    }
    require_success(response, tr("Google authorization failed"));
    const auto parser = parse_json(response.body);
    auto* object = json_node_get_object(json_parser_get_root(parser.get()));
    Token token{json_string(object, "access_token"), json_string(object, "refresh_token")};
    if (token.access.empty()) throw std::runtime_error(tr("Google did not return an access token."));
    return token;
}

std::string receive_code(GSocket* listener, const std::string& state, GCancellable* cancel) {
    const auto deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_MINUTE;
    while (true) {
        GError* error = nullptr;
        const auto remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0) throw std::runtime_error(tr("Google sign-in timed out. Try again."));
        if (!g_socket_condition_timed_wait(listener, G_IO_IN, remaining, cancel, &error)) {
            if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
                g_error_free(error);
                throw std::runtime_error(tr("Google sign-in timed out. Try again."));
            }
            check_gio(error);
        }
        Object<GSocket> client(g_socket_accept(listener, cancel, &error), g_object_unref);
        check_gio(error);
        g_socket_set_timeout(client.get(), 3);
        std::string request;
        char buffer[2048];
        while (request.size() < 8192 && request.find("\r\n\r\n") == std::string::npos) {
            const auto received = g_socket_receive(client.get(), buffer, sizeof buffer, cancel, nullptr);
            if (received <= 0) break;
            request.append(buffer, static_cast<size_t>(received));
        }
        constexpr std::string_view prefix = "GET /oauth2callback?";
        const auto query_end = request.find(' ', prefix.size());
        std::string code;
        bool denied = false;
        if (request.starts_with(prefix) && query_end != std::string::npos) {
            using Params = std::unique_ptr<GHashTable, decltype(&g_hash_table_unref)>;
            Params params(g_uri_parse_params(request.data() + prefix.size(), query_end - prefix.size(), "&",
                                             G_URI_PARAMS_WWW_FORM, nullptr), g_hash_table_unref);
            if (params && g_strcmp0(static_cast<const char*>(g_hash_table_lookup(params.get(), "state")), state.c_str()) == 0) {
                auto* value = static_cast<const char*>(g_hash_table_lookup(params.get(), "code"));
                if (value) code = value;
                denied = g_hash_table_contains(params.get(), "error");
            }
        }
        const std::string_view html = !code.empty()
            ? "<!doctype html><meta charset=utf-8><title>Progress Me</title>Return to Progress Me to finish signing in."
            : "<!doctype html><meta charset=utf-8><title>Progress Me</title>This Google sign-in request could not be completed.";
        const std::string reply = std::string(!code.empty() ? "HTTP/1.1 200 OK" : "HTTP/1.1 400 Bad Request") +
            "\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
            std::to_string(html.size()) + "\r\n\r\n" + std::string(html);
        g_socket_send(client.get(), reply.data(), reply.size(), cancel, nullptr);
        if (denied) throw std::runtime_error(tr("Google access was declined."));
        if (!code.empty()) return code;
        check_cancelled(cancel);
    }
}

Token browser_authorization(const GoogleClient& client, GCancellable* cancel,
                            const std::function<void(const std::string&)>& offer_sign_in_url) {
    GError* error = nullptr;
    Object<GSocket> listener(g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error),
                              g_object_unref);
    check_gio(error);
    Object<GInetAddress> loopback(g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4), g_object_unref);
    Object<GSocketAddress> address(g_inet_socket_address_new(loopback.get(), 0), g_object_unref);
    g_socket_bind(listener.get(), address.get(), false, &error);
    check_gio(error);
    g_socket_listen(listener.get(), &error);
    check_gio(error);
    Object<GSocketAddress> bound(g_socket_get_local_address(listener.get(), &error), g_object_unref);
    check_gio(error);
    const auto port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound.get()));
    const auto redirect = "http://127.0.0.1:" + std::to_string(port) + "/oauth2callback";
    const auto state = base64_url(secure_random(32));
    const auto verifier = base64_url(secure_random(48));
    auto* checksum = g_checksum_new(G_CHECKSUM_SHA256);
    g_checksum_update(checksum, reinterpret_cast<const guchar*>(verifier.data()), verifier.size());
    guchar digest[32];
    gsize length = sizeof digest;
    g_checksum_get_digest(checksum, digest, &length);
    g_checksum_free(checksum);
    const auto challenge = base64_url(std::string_view(reinterpret_cast<char*>(digest), length));
    const auto url = std::string(auth_url) + '?' + form({
        {"client_id", client.id}, {"redirect_uri", redirect}, {"response_type", "code"},
        {"scope", "openid https://www.googleapis.com/auth/drive.appdata"}, {"access_type", "offline"},
        {"prompt", "consent select_account"}, {"state", state}, {"code_challenge", challenge},
        {"code_challenge_method", "S256"}});
    check_cancelled(cancel);
    offer_sign_in_url(url);
    const auto code = receive_code(listener.get(), state, cancel);
    return token_request(form({{"client_id", client.id}, {"client_secret", client.secret},
        {"code", code}, {"code_verifier", verifier}, {"redirect_uri", redirect}, {"grant_type", "authorization_code"}}), cancel);
}

std::string google_account(const std::string& access, GCancellable* cancel) {
    const auto response = cloud_request("GET", userinfo_url, access, {}, {}, cancel);
    require_success(response, tr("Could not identify the Google account"));
    const auto parser = parse_json(response.body);
    auto account = json_string(json_node_get_object(json_parser_get_root(parser.get())), "sub");
    if (!valid_id(account)) throw std::runtime_error(tr("Google returned an invalid account identifier."));
    return account;
}

std::string credential_key(const CloudSettings& settings) {
    return settings.client.id + "/" + settings.account;
}

Revision parse_revision(JsonObject* file) {
    Revision revision{json_string(file, "id"), {}, json_string(file, "createdTime"), {}};
    const auto metadata = json_string(file, "description");
    if (!valid_id(revision.id) || !metadata.starts_with(snapshot_header))
        throw std::runtime_error(tr("Google Drive returned an invalid Progress Me snapshot."));
    std::string_view data(metadata);
    data.remove_prefix(snapshot_header.size());
    const auto newline = data.find('\n');
    if (newline == std::string_view::npos || !valid_hash(data.substr(0, newline)))
        throw std::runtime_error(tr("A cloud snapshot is missing its checksum."));
    revision.hash = data.substr(0, newline);
    data.remove_prefix(newline + 1);
    while (!data.empty()) {
        const auto end = data.find(',');
        const auto id = data.substr(0, end);
        if (!valid_id(id) || id == revision.id)
            throw std::runtime_error(tr("A cloud snapshot has an invalid parent revision."));
        revision.parents.emplace_back(id);
        if (end == std::string_view::npos) break;
        data.remove_prefix(end + 1);
    }
    return revision;
}

std::vector<Revision> cloud_heads(const std::string& access, GCancellable* cancel) {
    std::vector<Revision> revisions;
    std::set<std::string> superseded, pages, files;
    const std::string query = std::string(drive_api) + "?spaces=appDataFolder&pageSize=1000&fields=" +
        url_encode("nextPageToken,incompleteSearch,files(id,createdTime,description)") +
        "&q=" + url_encode(std::string("name = '") + snapshot_name + "'");
    std::string page;
    do {
        const auto response = cloud_request("GET", query + (page.empty() ? "" : "&pageToken=" + url_encode(page)),
                                            access, {}, {}, cancel);
        require_drive_success(response, tr("Could not list Google Drive versions"));
        const auto parser = parse_json(response.body);
        auto* object = json_node_get_object(json_parser_get_root(parser.get()));
        auto* incomplete = json_object_get_member(object, "incompleteSearch");
        if (incomplete && JSON_NODE_HOLDS_VALUE(incomplete) && json_node_get_value_type(incomplete) == G_TYPE_BOOLEAN &&
            json_node_get_boolean(incomplete))
            throw std::runtime_error(tr("Google Drive returned an incomplete snapshot list. Try again later."));
        auto* items = json_object_has_member(object, "files") ? json_list(object, "files") : nullptr;
        const auto count = items ? json_array_get_length(items) : 0;
        for (guint i = 0; i < count; ++i) {
            auto* item = json_array_get_element(items, i);
            if (!JSON_NODE_HOLDS_OBJECT(item)) throw std::runtime_error(tr("Google Drive returned an invalid snapshot list."));
            auto revision = parse_revision(json_node_get_object(item));
            if (!files.insert(revision.id).second) continue;
            superseded.insert(revision.parents.begin(), revision.parents.end());
            revisions.push_back(std::move(revision));
        }
        page = json_string(object, "nextPageToken");
        if (!page.empty() && !pages.insert(page).second) throw std::runtime_error(tr("Google Drive repeated a page of results."));
    } while (!page.empty());
    std::erase_if(revisions, [&](const Revision& revision) { return superseded.contains(revision.id); });
    if (revisions.empty() && !superseded.empty()) throw std::runtime_error(tr("Invalid cloud revision history."));
    std::sort(revisions.begin(), revisions.end(), [](const Revision& a, const Revision& b) {
        return std::pair{a.time, a.id} > std::pair{b.time, b.id};
    });
    return revisions;
}

std::string download_revision(const std::string& access, const Revision& revision, GCancellable* cancel) {
    auto response = cloud_request("GET", std::string(drive_api) + '/' + revision.id + "?alt=media", access, {}, {}, cancel);
    require_drive_success(response, tr("Could not download the cloud journal"));
    if (content_hash(response.body) != revision.hash) throw std::runtime_error(tr("Cloud journal checksum does not match."));
    parse_database(response.body);
    return std::move(response.body);
}

std::string upload_revision(const std::string& access, const std::vector<Revision>& heads,
                            const std::string& hash, const std::string& bytes, GCancellable* cancel) {
    if (bytes.size() > 63 * 1024 * 1024) throw std::runtime_error(tr("This journal exceeds the cloud sync size limit."));
    const auto generated = cloud_request("GET", std::string(drive_api) + "/generateIds?count=1&space=appDataFolder",
                                         access, {}, {}, cancel);
    require_drive_success(generated, tr("Could not reserve a Drive file ID"));
    const auto parser = parse_json(generated.body);
    auto* ids = json_list(json_node_get_object(json_parser_get_root(parser.get())), "ids");
    auto* item = json_array_get_length(ids) ? json_array_get_element(ids, 0) : nullptr;
    if (!item || !JSON_NODE_HOLDS_VALUE(item) || json_node_get_value_type(item) != G_TYPE_STRING)
        throw std::runtime_error(tr("Google Drive did not return a file ID."));
    const std::string id = json_node_get_string(item);
    if (!valid_id(id)) throw std::runtime_error(tr("Google Drive returned an invalid file ID."));

    std::string description = std::string(snapshot_header) + hash + '\n';
    for (const auto& head : heads) {
        if (description.back() != '\n') description += ',';
        description += head.id;
    }
    std::unique_ptr<JsonObject, decltype(&json_object_unref)> metadata(json_object_new(), json_object_unref);
    json_object_set_string_member(metadata.get(), "id", id.c_str());
    json_object_set_string_member(metadata.get(), "name", snapshot_name);
    json_object_set_string_member(metadata.get(), "description", description.c_str());
    auto* parents = json_array_new();
    json_array_add_string_element(parents, "appDataFolder");
    json_object_set_array_member(metadata.get(), "parents", parents);
    std::unique_ptr<JsonNode, decltype(&json_node_unref)> node(json_node_new(JSON_NODE_OBJECT), json_node_unref);
    json_node_set_object(node.get(), metadata.get());
    Text json(json_to_string(node.get(), false), g_free);
    Text uuid(g_uuid_string_random(), g_free);
    const std::string boundary = "pme-" + std::string(uuid.get());
    const auto body = "--" + boundary + "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n" + json.get() +
        "\r\n--" + boundary + "\r\nContent-Type: application/octet-stream\r\n\r\n" + bytes +
        "\r\n--" + boundary + "--\r\n";
    HttpResponse response;
    try {
        response = cloud_request("POST", upload_url, access, "multipart/related; boundary=" + boundary, body, cancel);
    } catch (const std::runtime_error&) {
        check_cancelled(cancel);
        response = cloud_request("POST", upload_url, access, "multipart/related; boundary=" + boundary, body, cancel);
    }
    if (response.status == 409) download_revision(access, Revision{id, hash, {}, {}}, cancel);
    else require_drive_success(response, tr("Could not upload the journal to Google Drive"));
    return id;
}

std::string preserve_copy(std::string_view body, const std::string& hash) {
    const auto folder = app_path(g_get_user_data_dir(), "Cloud Conflicts");
    auto name = "Cloud conflict " + hash + ".pme";
    Text path(g_build_filename(folder.c_str(), name.c_str(), nullptr), g_free);
    if (const auto previous = read_text(path.get())) {
        if (content_hash(*previous) == hash) return path.get();
        Text uuid(g_uuid_string_random(), g_free);
        name = "Cloud conflict " + std::string(uuid.get()) + ".pme";
        path.reset(g_build_filename(folder.c_str(), name.c_str(), nullptr));
    }
    write_text(path.get(), body);
    return path.get();
}

CloudResult sync_journal(CloudAction action, CloudSettings settings, const std::vector<std::string>& acknowledged,
                         GCancellable* cancel) {
    const auto local = read_text(settings.path);
    const bool local_empty = local && parse_database(*local).empty();
    const auto hash = local ? content_hash(*local) : "";
    const auto key = credential_key(settings);
    const auto refresh = read_refresh_token(key, cancel);
    if (refresh.empty()) throw std::runtime_error(tr("There is no saved Google authorization. Sign in again."));
    const auto token = token_request(form({{"client_id", settings.client.id}, {"client_secret", settings.client.secret},
        {"refresh_token", refresh}, {"grant_type", "refresh_token"}}), cancel);
    if (!token.refresh.empty()) store_refresh_token(key, token.refresh, cancel);
    const auto& access = token.access;
    const auto heads = cloud_heads(access, cancel);
    CloudResult result;
    result.settings = std::move(settings);
    result.observed_hash = hash;
    std::vector<std::string> ids;
    std::set<std::string> hashes;
    for (const auto& head : heads) {
        ids.push_back(head.id);
        hashes.insert(head.hash);
    }
    std::sort(ids.begin(), ids.end());
    const auto finish = [&](const std::string& id, const std::string& digest, const char* message) {
        result.settings.base = id;
        result.settings.base_hash = digest;
        result.status = message;
    };
    const auto conflict = [&](const char* description) {
        result.conflict = true;
        result.status = description;
        result.conflict_heads = ids;
        if (local) result.conflict_files.push_back(preserve_copy(*local, hash));
        std::set<std::string> saved{hash};
        for (const auto& head : heads)
            if (saved.insert(head.hash).second)
                result.conflict_files.push_back(preserve_copy(download_revision(access, head, cancel), head.hash));
    };

    if (action == CloudAction::PublishLocal || action == CloudAction::RestoreCloud) {
        if (ids != acknowledged) {
            conflict(tr("Cloud versions changed while you were deciding. Review the new copies and retry."));
        } else if (action == CloudAction::PublishLocal && local) {
            if (heads.size() == 1 && hash == heads.front().hash) {
                finish(heads.front().id, hash, tr("Synced with Google Drive."));
            } else {
                finish(upload_revision(access, heads, hash, *local, cancel), hash, tr("Published the local journal."));
            }
        } else if (action == CloudAction::RestoreCloud && !heads.empty()) {
            const auto& head = heads.front();
            if (local && hash != head.hash) preserve_copy(*local, hash);
            auto data = download_revision(access, head, cancel);
            const auto id = heads.size() > 1 ? upload_revision(access, heads, head.hash, data, cancel) : head.id;
            if (hash != head.hash) result.download = std::move(data);
            finish(id, head.hash, tr("Restored the newest Google Drive copy."));
        } else {
            conflict(tr("That copy is no longer available."));
        }
    } else if (heads.empty()) {
        if (!local) result.status = tr("No local journal or Google Drive copy was found.");
        else if (!result.settings.base.empty()) conflict(tr("The Google Drive journal is missing. Review the local copy before publishing it."));
        else finish(upload_revision(access, heads, hash, *local, cancel), hash, tr("Uploaded the journal to Google Drive."));
    } else if (hashes.size() > 1) {
        conflict(tr("Different versions are available on Google Drive. Review the saved copies in Cloud Sync."));
    } else {
        const auto& latest = heads.front();
        if (hash == latest.hash) {
            finish(latest.id, latest.hash, tr("Synced with Google Drive."));
        } else if (!local || hash == result.settings.base_hash || (result.settings.base.empty() && local_empty)) {
            result.download = download_revision(access, latest, cancel);
            finish(latest.id, latest.hash, tr("Downloaded the journal from Google Drive."));
        } else if (std::binary_search(ids.begin(), ids.end(), result.settings.base) ||
                   result.settings.base_hash == latest.hash) {
            finish(upload_revision(access, heads, hash, *local, cancel), hash, tr("Uploaded local changes to Google Drive."));
        } else {
            conflict(tr("Both the local and Google Drive journals have changes. The copies were preserved."));
        }
    }
    return result;
}

} // namespace

GoogleClient read_google_client(const std::string& path) {
    const auto contents = read_text(path);
    if (!contents) throw std::runtime_error(tr("The OAuth credentials file could not be found."));
    const auto parser = parse_json(*contents);
    auto* object = json_node_get_object(json_parser_get_root(parser.get()));
    auto* installed = json_object_get_member(object, "installed");
    if (!installed || !JSON_NODE_HOLDS_OBJECT(installed))
        throw std::runtime_error(tr("Choose the JSON for a Google OAuth client of type Desktop app."));
    auto* client = json_node_get_object(installed);
    GoogleClient result{json_string(client, "client_id"), json_string(client, "client_secret")};
    constexpr std::string_view suffix = ".apps.googleusercontent.com";
    if (!result.id.ends_with(suffix) || !valid_id(std::string_view(result.id).substr(0, result.id.size() - suffix.size())) ||
        result.secret.empty() || result.secret.size() > 256)
        throw std::runtime_error(tr("The desktop OAuth file does not contain a valid client ID and secret."));
    return result;
}

CloudSettings read_cloud_settings() {
    const auto data = read_text(config_path());
    if (!data) return {};
    KeyFile keys(g_key_file_new(), g_key_file_unref);
    GError* error = nullptr;
    g_key_file_load_from_data(keys.get(), data->data(), data->size(), G_KEY_FILE_NONE, &error);
    check_gio(error);
    const auto get = [&](const char* name) {
        Text value(g_key_file_get_string(keys.get(), "Google", name, nullptr), g_free);
        return std::string(value ? value.get() : "");
    };
    CloudSettings settings{{get("client_id"), get("desktop_client_secret")},
        g_key_file_get_boolean(keys.get(), "Google", "connected", nullptr) != 0,
        get("account"), get("local_path"), get("base"), get("base_hash")};
    if (settings.connected && (settings.client.id.empty() || settings.client.secret.empty() ||
                               !valid_id(settings.account) || settings.path.empty()))
        throw std::runtime_error(tr("The Google sync configuration is incomplete."));
    return settings;
}

void save_cloud_settings(const CloudSettings& settings) {
    KeyFile keys(g_key_file_new(), g_key_file_unref);
    const auto set = [&](const char* name, const std::string& value) {
        g_key_file_set_string(keys.get(), "Google", name, value.c_str());
    };
    set("client_id", settings.client.id);
    set("desktop_client_secret", settings.client.secret);
    g_key_file_set_boolean(keys.get(), "Google", "connected", settings.connected);
    set("account", settings.account);
    set("local_path", settings.path);
    set("base", settings.base);
    set("base_hash", settings.base_hash);
    gsize size = 0;
    Text data(g_key_file_to_data(keys.get(), &size, nullptr), g_free);
    write_text(config_path(), std::string_view(data.get(), size));
}

std::string content_hash(std::string_view content) {
    Text hash(g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(content.data()),
                                          content.size()), g_free);
    return hash.get();
}

std::string local_cloud_hash(const std::string& path) {
    const auto data = read_text(path);
    return data ? content_hash(*data) : "";
}

CloudResult run_cloud(CloudAction action, CloudSettings settings, const std::string& selected_path,
                      const std::vector<std::string>& acknowledged_heads, GCancellable* cancel,
                      const std::function<void(const std::string&)>& offer_sign_in_url) {
    if (action == CloudAction::SignIn) {
        const auto token = browser_authorization(settings.client, cancel, offer_sign_in_url);
        if (token.refresh.empty()) throw std::runtime_error(tr("Google did not grant offline access. Sign in again and approve access."));
        const auto account = google_account(token.access, cancel);
        if (settings.connected && settings.account != account)
            throw std::runtime_error(tr("Choose the connected Google account, or disconnect it before switching accounts."));
        if (settings.path != selected_path || settings.account != account) {
            settings.base.clear();
            settings.base_hash.clear();
        }
        settings.path = selected_path;
        settings.account = account;
        store_refresh_token(credential_key(settings), token.refresh, cancel);
        settings.connected = true;
        CloudResult result;
        result.settings = std::move(settings);
        result.status = tr("Signed in to Google.");
        return result;
    }
    if (action == CloudAction::SignOut) {
        delete_refresh_token(credential_key(settings), cancel);
        settings.connected = false;
        CloudResult result;
        result.settings = std::move(settings);
        result.status = tr("Signed out of Google. The local journal is available.");
        return result;
    }
    return sync_journal(action, std::move(settings), acknowledged_heads, cancel);
}

} // namespace pme
