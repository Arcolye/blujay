/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/LexicalPath.h>
#include <AK/Noncopyable.h>
#include <AK/Platform.h>
#include <AK/QuickSort.h>
#include <AK/Random.h>
#include <AK/ScopeGuard.h>
#include <AK/Time.h>
#include <LibCore/Directory.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibDatabase/Database.h>
#include <LibFileSystem/FileSystem.h>
#include <LibURL/Parser.h>
#include <LibWebView/BrowserImporter.h>
#include <LibWebView/CookieJar.h>

#include <openssl/evp.h>
#include <openssl/sha.h>
#include <string.h>

namespace WebView {

namespace {

// Seconds between Windows FILETIME epoch (1601-01-01) and Unix epoch (1970-01-01).
static constexpr i64 CHROMIUM_EPOCH_OFFSET_SECONDS = 11644473600LL;
static constexpr size_t SHA256_DIGEST_SIZE = 32;

// Owns the temporary directory holding a copied database, and removes it on destruction. Move-only: a copy (e.g. the
// one `return scoped;` used to make) would delete the directory while the other still has the database open, which
// breaks SQLite as soon as it needs to create the copy's -wal / -shm files.
struct ScopedTempSQLiteCopy {
    AK_MAKE_NONCOPYABLE(ScopedTempSQLiteCopy);

public:
    explicit ScopedTempSQLiteCopy(ByteString directory)
        : temp_dir(move(directory))
    {
    }

    ScopedTempSQLiteCopy(ScopedTempSQLiteCopy&& other)
        : temp_dir(exchange(other.temp_dir, {}))
        , database(move(other.database))
    {
    }

    ScopedTempSQLiteCopy& operator=(ScopedTempSQLiteCopy&&) = delete;

    ByteString temp_dir;
    RefPtr<Database::Database> database;

    ~ScopedTempSQLiteCopy()
    {
        database = nullptr;
        if (!temp_dir.is_empty() && FileSystem::exists(temp_dir))
            (void)FileSystem::remove(temp_dir, FileSystem::RecursionMode::Allowed);
    }
};

static ErrorOr<void> copy_file_bytes(ByteString const& source_path, ByteString const& destination_path)
{
    auto input = TRY(Core::File::open(source_path, Core::File::OpenMode::Read));
    auto bytes = TRY(input->read_until_eof());
    auto output = TRY(Core::File::open(destination_path, Core::File::OpenMode::Write));
    TRY(output->write_until_depleted(bytes));
    return {};
}

// Copies a SQLite database (plus any -wal / -shm companions) into a private temporary directory and opens it via
// LibDatabase, so importing never contends with or modifies a running browser's files.
static ErrorOr<ScopedTempSQLiteCopy> open_sqlite_copy(ByteString const& source_db_path)
{
    if (!FileSystem::exists(source_db_path))
        return Error::from_string_literal("Database file does not exist");

    auto temp_dir = LexicalPath::join(
        Core::StandardPaths::tempfile_directory(),
        ByteString::formatted("blujay-import-{}-{}", Core::System::getpid(), get_random<u64>()))
                        .string();
    TRY(Core::Directory::create(temp_dir, Core::Directory::CreateDirectories::Yes));

    ScopedTempSQLiteCopy scoped { temp_dir };

    auto dest_db = LexicalPath::join(temp_dir, "import.db"sv).string();
    TRY(copy_file_bytes(source_db_path, dest_db));

    for (auto suffix : { "-wal"sv, "-shm"sv }) {
        auto companion_src = ByteString::formatted("{}{}", source_db_path, suffix);
        if (FileSystem::exists(companion_src)) {
            auto companion_dest = ByteString::formatted("{}{}", dest_db, suffix);
            (void)copy_file_bytes(companion_src, companion_dest);
        }
    }

    scoped.database = TRY(Database::Database::create(temp_dir, "import"sv));
    return scoped;
}

static bool is_importable_bookmark_url(StringView url)
{
    auto parsed = URL::Parser::basic_parse(url);
    if (!parsed.has_value())
        return false;
    auto scheme = parsed->scheme();
    return scheme == "http"sv || scheme == "https"sv || scheme == "file"sv;
}

static Optional<ByteString> find_chromium_cookies_db_path(ByteString const& profile_path)
{
    auto network_cookies = LexicalPath::join(profile_path, "Network/Cookies"sv).string();
    if (FileSystem::exists(network_cookies))
        return network_cookies;
    auto legacy_cookies = LexicalPath::join(profile_path, "Cookies"sv).string();
    if (FileSystem::exists(legacy_cookies))
        return legacy_cookies;
    return {};
}

static String chromium_profile_display_name(ByteString const& user_data_dir, ByteString const& profile_dir_name, ByteString const& profile_path)
{
    // Prefer Local State's profile.info_cache.<dir>.name (authoritative profile name in Chromium).
    auto local_state_path = LexicalPath::join(user_data_dir, "Local State"sv).string();
    if (auto file = Core::File::open(local_state_path, Core::File::OpenMode::Read); !file.is_error()) {
        if (auto bytes = file.value()->read_until_eof(); !bytes.is_error()) {
            if (auto json = JsonValue::from_string(bytes.value()); !json.is_error() && json.value().is_object()) {
                if (auto profile = json.value().as_object().get_object("profile"sv); profile.has_value()) {
                    if (auto info_cache = profile->get_object("info_cache"sv); info_cache.has_value()) {
                        if (auto entry = info_cache->get_object(profile_dir_name); entry.has_value()) {
                            if (auto name = entry->get_string("name"sv); name.has_value() && !name->is_empty())
                                return *name;
                        }
                    }
                }
            }
        }
    }

    // Fall back to Preferences' profile.name.
    auto prefs_path = LexicalPath::join(profile_path, "Preferences"sv).string();
    if (auto file = Core::File::open(prefs_path, Core::File::OpenMode::Read); !file.is_error()) {
        if (auto bytes = file.value()->read_until_eof(); !bytes.is_error()) {
            if (auto json = JsonValue::from_string(bytes.value()); !json.is_error() && json.value().is_object()) {
                if (auto profile = json.value().as_object().get_object("profile"sv); profile.has_value()) {
                    if (auto name = profile->get_string("name"sv); name.has_value() && !name->is_empty())
                        return *name;
                }
            }
        }
    }

    return String::from_utf8(profile_dir_name.view()).value_or("Default"_string);
}

static bool parse_chromium_bookmark_node(JsonObject const& object, ImportedBookmarkNode& out_node)
{
    auto type = object.get_string("type"sv);
    if (!type.has_value())
        return false;

    auto name = object.get_string("name"sv).value_or(String {});

    if (*type == "folder"sv) {
        out_node.is_folder = true;
        out_node.title = name.is_empty() ? "Untitled"_string : name;
        if (auto children = object.get_array("children"sv); children.has_value()) {
            children->for_each([&](JsonValue const& child_value) {
                if (!child_value.is_object())
                    return;
                ImportedBookmarkNode child;
                if (parse_chromium_bookmark_node(child_value.as_object(), child))
                    out_node.children.append(move(child));
            });
        }
        return !out_node.children.is_empty();
    }

    if (*type == "url"sv) {
        auto url = object.get_string("url"sv);
        if (!url.has_value() || !is_importable_bookmark_url(*url))
            return false;
        out_node.is_folder = false;
        out_node.title = name.is_empty() ? *url : name;
        out_node.url = *url;
        return true;
    }

    return false;
}

// Arc does not show its bookmarks from Chromium's Bookmarks file. Its sidebar, which has them for all profiles, is
// stored next to the directory of the profiles.
static Optional<ByteString> find_arc_sidebar_path(ByteString const& profile_path)
{
    auto sidebar_path = LexicalPath(profile_path).parent().parent().append("StorableSidebar.json"sv).string();
    if (FileSystem::exists(sidebar_path))
        return sidebar_path;
    return {};
}

// Arc writes a profile as { "default": true } or { "custom": { "_0": { "directoryBasename": "Profile 1" } } }.
static bool is_arc_profile(JsonObject const& profile, StringView profile_dir_name)
{
    if (auto custom = profile.get_object("custom"sv); custom.has_value()) {
        auto value = custom->get_object("_0"sv);
        if (!value.has_value())
            return false;
        auto directory = value->get_string("directoryBasename"sv);
        return directory.has_value() && *directory == profile_dir_name;
    }
    return profile_dir_name == "Default"sv;
}

// The items of Arc's sidebar are a flat list, in which each has the IDs of its children.
struct ArcSidebarItems {
    HashMap<String, JsonObject const*> by_id;
    HashTable<String> visited;

    void append_children(String const& id, Vector<ImportedBookmarkNode>& out_nodes)
    {
        auto item = by_id.get(id);
        // Items that contain each other must not make this recurse forever.
        if (!item.has_value() || visited.set(id) != HashSetResult::InsertedNewEntry)
            return;
        auto children = (*item)->get_array("childrenIds"sv);
        if (!children.has_value())
            return;
        children->for_each([&](JsonValue const& child_id) {
            if (child_id.is_string())
                append_item(child_id.as_string(), out_nodes);
        });
    }

private:
    void append_item(String const& id, Vector<ImportedBookmarkNode>& out_nodes)
    {
        auto item = by_id.get(id);
        if (!item.has_value())
            return;
        auto data = (*item)->get_object("data"sv);
        if (!data.has_value())
            return;
        auto title = (*item)->get_string("title"sv).value_or(String {});

        if (auto tab = data->get_object("tab"sv); tab.has_value()) {
            auto url = tab->get_string("savedURL"sv);
            if (!url.has_value() || !is_importable_bookmark_url(*url))
                return;
            // Only a tab that was renamed has a title of its own.
            if (title.is_empty())
                title = tab->get_string("savedTitle"sv).value_or(String {});
            out_nodes.append({
                .is_folder = false,
                .title = title.is_empty() ? *url : title,
                .url = *url,
                .children = {},
            });
        } else if (data->has_object("list"sv)) {
            ImportedBookmarkNode folder { .is_folder = true, .title = title.is_empty() ? "Untitled"_string : title, .url = {}, .children = {} };
            append_children(id, folder.children);
            if (!folder.children.is_empty())
                out_nodes.append(move(folder));
        } else if (data->has_object("splitView"sv)) {
            append_children(id, out_nodes);
        }
    }
};

static HTTP::Cookie::SameSite chromium_samesite_to_cookie(int value)
{
    switch (value) {
    case 0:
        return HTTP::Cookie::SameSite::None;
    case 1:
        return HTTP::Cookie::SameSite::Lax;
    case 2:
        return HTTP::Cookie::SameSite::Strict;
    default:
        return HTTP::Cookie::SameSite::Default;
    }
}

static HTTP::Cookie::SameSite firefox_samesite_to_cookie(int value)
{
    switch (value) {
    case 0:
        return HTTP::Cookie::SameSite::None;
    case 1:
        return HTTP::Cookie::SameSite::Lax;
    case 2:
        return HTTP::Cookie::SameSite::Strict;
    default:
        return HTTP::Cookie::SameSite::Default;
    }
}

static UnixDateTime chromium_utc_microseconds_to_unix(i64 microseconds_since_1601)
{
    if (microseconds_since_1601 <= 0)
        return UnixDateTime::from_unix_time_parts(3000, 1, 1, 0, 0, 0, 0);
    i64 seconds = (microseconds_since_1601 / 1'000'000LL) - CHROMIUM_EPOCH_OFFSET_SECONDS;
    if (seconds <= 0)
        return UnixDateTime::from_seconds_since_epoch(0);
    return UnixDateTime::from_seconds_since_epoch(seconds);
}

static Optional<String> normalize_cookie_domain(StringView raw_host, bool& out_host_only)
{
    auto trimmed = raw_host.trim_whitespace();
    if (trimmed.is_empty())
        return {};
    if (trimmed.starts_with('.')) {
        out_host_only = false;
        trimmed = trimmed.substring_view(1);
    } else {
        out_host_only = true;
    }
    if (trimmed.is_empty() || !trimmed.is_ascii())
        return {};
    auto domain_result = String::from_utf8(trimmed);
    if (domain_result.is_error())
        return {};
    return domain_result.value().to_ascii_lowercase();
}

static JsonArray serialize_bookmark_nodes(ReadonlySpan<ImportedBookmarkNode> nodes)
{
    JsonArray array;
    for (auto const& node : nodes) {
        JsonObject object;
        object.set("isFolder"sv, node.is_folder);
        object.set("title"sv, node.title);
        if (node.is_folder)
            object.set("children"sv, serialize_bookmark_nodes(node.children));
        else if (node.url.has_value())
            object.set("url"sv, *node.url);
        array.must_append(move(object));
    }
    return array;
}

static Vector<ImportedBookmarkNode> parse_bookmark_nodes(JsonArray const& array)
{
    Vector<ImportedBookmarkNode> nodes;
    array.for_each([&](JsonValue const& value) {
        if (!value.is_object())
            return;
        auto const& object = value.as_object();
        ImportedBookmarkNode node;
        node.is_folder = object.get_bool("isFolder"sv).value_or(false);
        node.title = object.get_string("title"sv).value_or(String {});
        if (node.is_folder) {
            if (auto children = object.get_array("children"sv); children.has_value())
                node.children = parse_bookmark_nodes(*children);
        } else {
            if (auto url = object.get_string("url"sv); url.has_value() && !url->is_empty())
                node.url = *url;
            else
                return;
        }
        nodes.append(move(node));
    });
    return nodes;
}

} // namespace

#if !defined(AK_OS_LINUX) && !defined(AK_OS_MACOS)
Optional<ByteString> retrieve_browser_safe_storage_password(StringView)
{
    return {};
}
#endif

Vector<ImportableBrowserProfile> discover_chromium_profiles(StringView browser_name, StringView storage_key_name, ByteString const& user_data_dir)
{
    Vector<ImportableBrowserProfile> profiles;
    if (!FileSystem::is_directory(user_data_dir))
        return profiles;

    Vector<ByteString> candidate_dirs;
    auto default_dir = LexicalPath::join(user_data_dir, "Default"sv).string();
    if (FileSystem::is_directory(default_dir))
        candidate_dirs.append("Default"sv);

    (void)Core::Directory::for_each_entry(user_data_dir, Core::DirIterator::SkipParentAndBaseDir, [&](auto const& entry, auto const&) -> ErrorOr<IterationDecision> {
        if (entry.type != Core::DirectoryEntry::Type::Directory && entry.type != Core::DirectoryEntry::Type::Unknown)
            return IterationDecision::Continue;
        if (entry.name.starts_with("Profile "sv))
            candidate_dirs.append(entry.name);
        return IterationDecision::Continue;
    });

    quick_sort(candidate_dirs, [](ByteString const& a, ByteString const& b) {
        if (a == "Default"sv)
            return true;
        if (b == "Default"sv)
            return false;
        return a < b;
    });

    for (auto const& dir_name : candidate_dirs) {
        auto profile_path = LexicalPath::join(user_data_dir, dir_name).string();
        if (!FileSystem::is_directory(profile_path))
            continue;

        bool has_bookmarks = find_arc_sidebar_path(profile_path).has_value()
            || FileSystem::exists(LexicalPath::join(profile_path, "Bookmarks"sv).string());
        bool has_cookies = find_chromium_cookies_db_path(profile_path).has_value();
        if (!has_bookmarks && !has_cookies)
            continue;

        auto display_name = chromium_profile_display_name(user_data_dir, dir_name, profile_path);
        profiles.append({
            .id = MUST(String::formatted("chromium:{}", profile_path)),
            .family = BrowserFamily::Chromium,
            .browser_name = MUST(String::from_utf8(browser_name)),
            .profile_name = move(display_name),
            .storage_key_name = MUST(String::from_utf8(storage_key_name)),
            .profile_path = move(profile_path),
            .has_bookmarks = has_bookmarks,
            .has_cookies = has_cookies,
        });
    }

    return profiles;
}

Vector<ImportableBrowserProfile> discover_firefox_profiles(StringView browser_name, ByteString const& profiles_root_dir)
{
    Vector<ImportableBrowserProfile> profiles;
    if (!FileSystem::is_directory(profiles_root_dir))
        return profiles;

    HashTable<ByteString> seen_paths;

    auto add_profile = [&](ByteString const& profile_path, StringView display_name) {
        if (seen_paths.contains(profile_path) || !FileSystem::is_directory(profile_path))
            return;
        bool has_bookmarks = FileSystem::exists(LexicalPath::join(profile_path, "places.sqlite"sv).string());
        bool has_cookies = FileSystem::exists(LexicalPath::join(profile_path, "cookies.sqlite"sv).string());
        if (!has_bookmarks && !has_cookies)
            return;

        seen_paths.set(profile_path);
        profiles.append({
            .id = MUST(String::formatted("firefox:{}", profile_path)),
            .family = BrowserFamily::Firefox,
            .browser_name = MUST(String::from_utf8(browser_name)),
            .profile_name = String::from_utf8(display_name).value_or("Default"_string),
            .storage_key_name = {},
            .profile_path = profile_path,
            .has_bookmarks = has_bookmarks,
            .has_cookies = has_cookies,
        });
    };

    // Parse profiles.ini when available to pick up official profile names and paths.
    auto profiles_ini_path = LexicalPath::join(profiles_root_dir, "profiles.ini"sv).string();
    if (auto file = Core::File::open(profiles_ini_path, Core::File::OpenMode::Read); !file.is_error()) {
        if (auto bytes = file.value()->read_until_eof(); !bytes.is_error()) {
            StringView content { bytes.value() };
            bool in_profile_section = false;
            ByteString current_name;
            ByteString current_path;
            bool is_relative = true;

            auto flush_section = [&]() {
                if (!in_profile_section || current_path.is_empty())
                    return;
                auto resolved = is_relative
                    ? LexicalPath::join(profiles_root_dir, current_path).string()
                    : current_path;
                auto resolved_base = LexicalPath::basename(resolved);
                auto label = current_name.is_empty() ? resolved_base.view() : current_name.view();
                add_profile(resolved, label);
            };

            for (auto raw_line : content.lines()) {
                auto line = raw_line.trim_whitespace();
                if (line.is_empty() || line.starts_with('#') || line.starts_with(';'))
                    continue;
                if (line.starts_with('[') && line.ends_with(']')) {
                    flush_section();
                    auto section = line.substring_view(1, line.length() - 2);
                    in_profile_section = section.starts_with("Profile"sv);
                    current_name = {};
                    current_path = {};
                    is_relative = true;
                    continue;
                }
                if (!in_profile_section)
                    continue;
                auto eq = line.find('=');
                if (!eq.has_value())
                    continue;
                auto key = line.substring_view(0, *eq).trim_whitespace();
                auto value = line.substring_view(*eq + 1).trim_whitespace();
                if (key == "Name"sv)
                    current_name = value;
                else if (key == "Path"sv)
                    current_path = value;
                else if (key == "IsRelative"sv)
                    is_relative = (value != "0"sv);
            }
            flush_section();
        }
    }

    // Also scan direct subdirectories (and Profiles/ on macOS) as fallback.
    auto scan_dir = [&](ByteString const& dir) {
        if (!FileSystem::is_directory(dir))
            return;
        (void)Core::Directory::for_each_entry(dir, Core::DirIterator::SkipParentAndBaseDir, [&](auto const& entry, auto const&) -> ErrorOr<IterationDecision> {
            if (entry.type != Core::DirectoryEntry::Type::Directory && entry.type != Core::DirectoryEntry::Type::Unknown)
                return IterationDecision::Continue;
            auto candidate = LexicalPath::join(dir, entry.name).string();
            add_profile(candidate, entry.name);
            return IterationDecision::Continue;
        });
    };
    scan_dir(profiles_root_dir);
    scan_dir(LexicalPath::join(profiles_root_dir, "Profiles"sv).string());

    return profiles;
}

Vector<ImportableBrowserProfile> discover_importable_browsers(Optional<ByteString> const& home_directory_override)
{
    ByteString home = home_directory_override.has_value()
        ? *home_directory_override
        : Core::StandardPaths::home_directory();
    if (home.is_empty())
        return {};

    Vector<ImportableBrowserProfile> results;
    HashTable<ByteString> seen_profile_paths;
    auto append_all = [&](Vector<ImportableBrowserProfile>&& found) {
        for (auto& profile : found) {
            auto canonical = FileSystem::real_path(profile.profile_path).value_or(profile.profile_path);
            if (seen_profile_paths.contains(canonical))
                continue;
            seen_profile_paths.set(move(canonical));
            results.append(move(profile));
        }
    };

#if defined(AK_OS_MACOS)
    auto app_support = LexicalPath::join(home, "Library/Application Support"sv).string();
    append_all(discover_chromium_profiles("Google Chrome"sv, "Chrome Safe Storage"sv, LexicalPath::join(app_support, "Google/Chrome"sv).string()));
    append_all(discover_chromium_profiles("Google Chrome Canary"sv, "Chrome Safe Storage"sv, LexicalPath::join(app_support, "Google/Chrome Canary"sv).string()));
    append_all(discover_chromium_profiles("Chromium"sv, "Chromium Safe Storage"sv, LexicalPath::join(app_support, "Chromium"sv).string()));
    append_all(discover_chromium_profiles("Brave"sv, "Brave Safe Storage"sv, LexicalPath::join(app_support, "BraveSoftware/Brave-Browser"sv).string()));
    append_all(discover_chromium_profiles("Arc"sv, "Arc Safe Storage"sv, LexicalPath::join(app_support, "Arc/User Data"sv).string()));
    append_all(discover_chromium_profiles("Vivaldi"sv, "Vivaldi Safe Storage"sv, LexicalPath::join(app_support, "Vivaldi"sv).string()));
    append_all(discover_chromium_profiles("Microsoft Edge"sv, "Microsoft Edge Safe Storage"sv, LexicalPath::join(app_support, "Microsoft Edge"sv).string()));

    append_all(discover_firefox_profiles("Firefox"sv, LexicalPath::join(app_support, "Firefox"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser"sv, LexicalPath::join(app_support, "zen"sv).string()));
    append_all(discover_firefox_profiles("LibreWolf"sv, LexicalPath::join(app_support, "librewolf"sv).string()));
    append_all(discover_firefox_profiles("Waterfox"sv, LexicalPath::join(app_support, "Waterfox"sv).string()));
    append_all(discover_firefox_profiles("Floorp"sv, LexicalPath::join(app_support, "Floorp"sv).string()));
#else
    auto config_home = home_directory_override.has_value()
        ? LexicalPath::join(home, ".config"sv).string()
        : Core::StandardPaths::config_directory();

    append_all(discover_chromium_profiles("Google Chrome"sv, "chrome"sv, LexicalPath::join(config_home, "google-chrome"sv).string()));
    append_all(discover_chromium_profiles("Chromium"sv, "chromium"sv, LexicalPath::join(config_home, "chromium"sv).string()));
    append_all(discover_chromium_profiles("Brave"sv, "brave"sv, LexicalPath::join(config_home, "BraveSoftware/Brave-Browser"sv).string()));
    append_all(discover_chromium_profiles("Vivaldi"sv, "vivaldi"sv, LexicalPath::join(config_home, "vivaldi"sv).string()));
    append_all(discover_chromium_profiles("Microsoft Edge"sv, "microsoft-edge"sv, LexicalPath::join(config_home, "microsoft-edge"sv).string()));
    append_all(discover_chromium_profiles("Thorium"sv, "chromium"sv, LexicalPath::join(config_home, "thorium"sv).string()));
    append_all(discover_chromium_profiles("Helium"sv, "chromium"sv, LexicalPath::join(config_home, "net.imput.helium"sv).string()));

    // Flatpak Chromium / Brave / Chrome
    append_all(discover_chromium_profiles("Google Chrome (Flatpak)"sv, "chrome"sv, LexicalPath::join(home, ".var/app/com.google.Chrome/config/google-chrome"sv).string()));
    append_all(discover_chromium_profiles("Chromium (Flatpak)"sv, "chromium"sv, LexicalPath::join(home, ".var/app/org.chromium.Chromium/config/chromium"sv).string()));
    append_all(discover_chromium_profiles("Brave (Flatpak)"sv, "brave"sv, LexicalPath::join(home, ".var/app/com.brave.Browser/config/BraveSoftware/Brave-Browser"sv).string()));

    // Firefox family (both XDG ~/.config and legacy dotfiles, plus Flatpak and Snap)
    append_all(discover_firefox_profiles("Firefox"sv, LexicalPath::join(config_home, "mozilla/firefox"sv).string()));
    append_all(discover_firefox_profiles("Firefox"sv, LexicalPath::join(home, ".mozilla/firefox"sv).string()));
    append_all(discover_firefox_profiles("Firefox (Flatpak)"sv, LexicalPath::join(home, ".var/app/org.mozilla.firefox/config/mozilla/firefox"sv).string()));
    append_all(discover_firefox_profiles("Firefox (Flatpak)"sv, LexicalPath::join(home, ".var/app/org.mozilla.firefox/.mozilla/firefox"sv).string()));
    append_all(discover_firefox_profiles("Firefox (Snap)"sv, LexicalPath::join(home, "snap/firefox/common/.mozilla/firefox"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser"sv, LexicalPath::join(config_home, "zen"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser"sv, LexicalPath::join(home, ".zen"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser (Flatpak)"sv, LexicalPath::join(home, ".var/app/app.zen_browser.zen/config/zen"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser (Flatpak)"sv, LexicalPath::join(home, ".var/app/app.zen_browser.zen/.zen"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser (Flatpak)"sv, LexicalPath::join(home, ".var/app/io.github.zen_browser.zen/config/zen"sv).string()));
    append_all(discover_firefox_profiles("Zen Browser (Flatpak)"sv, LexicalPath::join(home, ".var/app/io.github.zen_browser.zen/.zen"sv).string()));
    append_all(discover_firefox_profiles("LibreWolf"sv, LexicalPath::join(config_home, "librewolf"sv).string()));
    append_all(discover_firefox_profiles("LibreWolf"sv, LexicalPath::join(home, ".librewolf"sv).string()));
    append_all(discover_firefox_profiles("Waterfox"sv, LexicalPath::join(config_home, "waterfox"sv).string()));
    append_all(discover_firefox_profiles("Waterfox"sv, LexicalPath::join(home, ".waterfox"sv).string()));
    append_all(discover_firefox_profiles("Floorp"sv, LexicalPath::join(config_home, "floorp"sv).string()));
    append_all(discover_firefox_profiles("Floorp"sv, LexicalPath::join(home, ".floorp"sv).string()));
#endif

    return results;
}

ErrorOr<Vector<ImportedBookmarkNode>> import_chromium_bookmarks(ByteString const& bookmarks_json_path)
{
    auto file = TRY(Core::File::open(bookmarks_json_path, Core::File::OpenMode::Read));
    auto bytes = TRY(file->read_until_eof());
    auto json = TRY(JsonValue::from_string(bytes));
    if (!json.is_object())
        return Error::from_string_literal("Invalid Chromium Bookmarks JSON");

    auto roots = json.as_object().get_object("roots"sv);
    if (!roots.has_value())
        return Vector<ImportedBookmarkNode> {};

    Vector<ImportedBookmarkNode> result;
    struct RootSpec {
        StringView key;
        StringView fallback_title;
    };
    constexpr Array<RootSpec, 3> root_specs { {
        { "bookmark_bar"sv, "Bookmarks Bar"sv },
        { "other"sv, "Other Bookmarks"sv },
        { "synced"sv, "Mobile Bookmarks"sv },
    } };

    for (auto const& spec : root_specs) {
        auto root_object = roots->get_object(spec.key);
        if (!root_object.has_value())
            continue;
        ImportedBookmarkNode root_folder;
        if (!parse_chromium_bookmark_node(*root_object, root_folder))
            continue;
        if (root_folder.title == "Untitled"sv)
            root_folder.title = TRY(String::from_utf8(spec.fallback_title));
        result.append(move(root_folder));
    }

    // If only a single root folder has items (e.g. just Bookmarks Bar), unwrap it so users don't get redundant nesting.
    if (result.size() == 1 && result[0].is_folder)
        return move(result[0].children);

    return result;
}

ErrorOr<Vector<ImportedBookmarkNode>> import_arc_bookmarks(ByteString const& sidebar_json_path, StringView profile_dir_name)
{
    auto file = TRY(Core::File::open(sidebar_json_path, Core::File::OpenMode::Read));
    auto bytes = TRY(file->read_until_eof());
    auto json = TRY(JsonValue::from_string(bytes));
    if (!json.is_object())
        return Error::from_string_literal("Invalid Arc sidebar JSON");

    auto sidebar = json.as_object().get_object("sidebar"sv);
    auto containers = sidebar.has_value() ? sidebar->get_array("containers"sv) : Optional<JsonArray const&> {};
    if (!containers.has_value())
        return Error::from_string_literal("Arc sidebar has no containers");

    Vector<ImportedBookmarkNode> result;
    bool found_spaces = false;

    containers->for_each([&](JsonValue const& container_value) {
        if (!container_value.is_object())
            return;
        auto const& container = container_value.as_object();
        auto items = container.get_array("items"sv);
        auto spaces = container.get_array("spaces"sv);
        if (!items.has_value() || !spaces.has_value())
            return;
        found_spaces = true;

        // Both arrays alternate between the ID of an object and the object, which has its ID as well.
        ArcSidebarItems sidebar_items;
        items->for_each([&](JsonValue const& item) {
            if (!item.is_object())
                return;
            if (auto id = item.as_object().get_string("id"sv); id.has_value())
                sidebar_items.by_id.set(*id, &item.as_object());
        });

        // The favorites alternate between a profile and the ID of the item that contains its favorites.
        if (auto favorites = container.get_array("topAppsContainerIDs"sv); favorites.has_value()) {
            ImportedBookmarkNode folder { .is_folder = true, .title = "Favorites"_string, .url = {}, .children = {} };
            bool is_requested_profile = false;
            favorites->for_each([&](JsonValue const& value) {
                if (value.is_object())
                    is_requested_profile = is_arc_profile(value.as_object(), profile_dir_name);
                else if (value.is_string() && is_requested_profile)
                    sidebar_items.append_children(value.as_string(), folder.children);
            });
            if (!folder.children.is_empty())
                result.append(move(folder));
        }

        spaces->for_each([&](JsonValue const& space_value) {
            if (!space_value.is_object())
                return;
            auto const& space = space_value.as_object();
            auto profile = space.get_object("profile"sv);
            if (profile.has_value() ? !is_arc_profile(*profile, profile_dir_name) : profile_dir_name != "Default"sv)
                return;
            auto container_ids = space.get_array("containerIDs"sv);
            if (!container_ids.has_value())
                return;

            auto title = space.get_string("title"sv).value_or(String {});
            ImportedBookmarkNode folder { .is_folder = true, .title = title.is_empty() ? "Untitled"_string : title, .url = {}, .children = {} };

            // These alternate between "pinned" or "unpinned" and the ID of the item that contains those tabs. The
            // unpinned ones are only open tabs, which Arc archives after some time.
            bool is_pinned = false;
            container_ids->for_each([&](JsonValue const& value) {
                if (!value.is_string())
                    return;
                auto const& id = value.as_string();
                if (id == "pinned"sv || id == "unpinned"sv)
                    is_pinned = id == "pinned"sv;
                else if (is_pinned)
                    sidebar_items.append_children(id, folder.children);
            });
            if (!folder.children.is_empty())
                result.append(move(folder));
        });
    });

    if (!found_spaces)
        return Error::from_string_literal("Arc sidebar has no Spaces");

    // As for Chromium, a single folder at the root is redundant.
    if (result.size() == 1)
        return move(result[0].children);

    return result;
}

ErrorOr<Vector<ImportedBookmarkNode>> import_firefox_bookmarks(ByteString const& places_sqlite_path)
{
    auto copy = TRY(open_sqlite_copy(places_sqlite_path));
    auto& db = *copy.database;

    struct Row {
        i64 id { 0 };
        i64 parent { 0 };
        i64 type { 0 };
        i64 position { 0 };
        String title;
        Optional<String> url;
    };

    auto statement = TRY(db.prepare_statement(
        "SELECT b.id, b.parent, b.type, b.position, COALESCE(b.title, ''), COALESCE(p.url, '') "
        "FROM moz_bookmarks b LEFT JOIN moz_places p ON b.fk = p.id "
        "WHERE b.type IN (1, 2) ORDER BY b.parent, b.position, b.id;"sv));

    HashMap<i64, Vector<Row>> children_by_parent;
    HashMap<i64, Row> rows_by_id;

    TRY(db.try_execute_statement(statement, [&](auto stmt_id) -> ErrorOr<void> {
        Row row;
        row.id = db.result_column<i64>(stmt_id, 0);
        row.parent = db.result_column<i64>(stmt_id, 1);
        row.type = db.result_column<i64>(stmt_id, 2);
        row.position = db.result_column<i64>(stmt_id, 3);
        auto raw_title = db.result_column<ByteString>(stmt_id, 4);
        auto raw_url = db.result_column<ByteString>(stmt_id, 5);

        row.title = String::from_utf8(raw_title.view()).value_or(String {});
        if (!raw_url.is_empty()) {
            if (auto url = String::from_utf8(raw_url.view()); !url.is_error())
                row.url = url.release_value();
        }

        rows_by_id.set(row.id, row);
        children_by_parent.ensure(row.parent).append(move(row));
        return {};
    }));

    // Identify standard root folders by guid if available, falling back to children of parent=1.
    Vector<i64> top_root_ids;
    if (auto guid_stmt = db.prepare_statement(
            "SELECT id, guid FROM moz_bookmarks WHERE guid IN ('toolbar_____', 'menu________', 'unfiled_____', 'mobile______');"sv);
        !guid_stmt.is_error()) {
        HashMap<ByteString, i64> id_by_guid;
        auto guid_result = db.try_execute_statement(guid_stmt.value(), [&](auto stmt_id) -> ErrorOr<void> {
            auto id = db.result_column<i64>(stmt_id, 0);
            auto guid = db.result_column<ByteString>(stmt_id, 1);
            id_by_guid.set(guid, id);
            return {};
        });
        // The roots can also be found from parent=1 below, so a failed lookup is not fatal.
        if (guid_result.is_error())
            id_by_guid.clear();
        for (auto guid : { "toolbar_____"sv, "menu________"sv, "unfiled_____"sv, "mobile______"sv }) {
            if (auto id = id_by_guid.get(guid); id.has_value())
                top_root_ids.append(*id);
        }
    }

    if (top_root_ids.is_empty()) {
        if (auto root_children = children_by_parent.get(1); root_children.has_value()) {
            for (auto const& child : *root_children) {
                if (child.type == 2)
                    top_root_ids.append(child.id);
            }
        }
    }

    HashTable<i64> visited;
    auto build_children = [&](auto& self, i64 parent_id) -> Vector<ImportedBookmarkNode> {
        Vector<ImportedBookmarkNode> out;
        if (visited.contains(parent_id))
            return out;
        visited.set(parent_id);

        auto children = children_by_parent.get(parent_id);
        if (!children.has_value())
            return out;

        for (auto const& row : *children) {
            if (row.type == 2) {
                auto nested = self(self, row.id);
                if (nested.is_empty())
                    continue;
                out.append({
                    .is_folder = true,
                    .title = row.title.is_empty() ? "Untitled"_string : row.title,
                    .url = {},
                    .children = move(nested),
                });
            } else if (row.type == 1 && row.url.has_value() && is_importable_bookmark_url(*row.url)) {
                out.append({
                    .is_folder = false,
                    .title = row.title.is_empty() ? *row.url : row.title,
                    .url = *row.url,
                    .children = {},
                });
            }
        }
        return out;
    };

    Vector<ImportedBookmarkNode> roots;
    for (auto root_id : top_root_ids) {
        auto children = build_children(build_children, root_id);
        if (children.is_empty())
            continue;
        auto title = rows_by_id.get(root_id).map([](auto const& r) { return r.title; }).value_or(String {});
        if (title.is_empty())
            title = "Bookmarks"_string;
        roots.append({
            .is_folder = true,
            .title = move(title),
            .url = {},
            .children = move(children),
        });
    }

    if (roots.size() == 1 && roots[0].is_folder)
        return move(roots[0].children);

    return roots;
}

ErrorOr<ByteBuffer> derive_chromium_cookie_key(StringView password, int pbkdf2_iterations)
{
    static constexpr auto SALT = "saltysalt"sv;
    auto key = TRY(ByteBuffer::create_uninitialized(16));
    int ok = PKCS5_PBKDF2_HMAC_SHA1(
        password.characters_without_null_termination(),
        static_cast<int>(password.length()),
        reinterpret_cast<unsigned char const*>(SALT.characters_without_null_termination()),
        static_cast<int>(SALT.length()),
        pbkdf2_iterations,
        static_cast<int>(key.size()),
        key.data());
    if (ok != 1)
        return Error::from_string_literal("PBKDF2 key derivation failed");
    return key;
}

Optional<String> decrypt_chromium_cookie_value(ReadonlyBytes encrypted_value, ReadonlyBytes key, bool strip_sha256_domain_digest, StringView host_key)
{
    if (encrypted_value.size() <= 3 || key.size() != 16)
        return {};
    auto prefix = StringView { encrypted_value.slice(0, 3) };
    if (prefix != "v10"sv && prefix != "v11"sv)
        return {};

    auto ciphertext = encrypted_value.slice(3);
    if (ciphertext.is_empty() || (ciphertext.size() % 16) != 0)
        return {};

    unsigned char iv[16];
    memset(iv, ' ', sizeof(iv));

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    ScopeGuard free_ctx = [&] { EVP_CIPHER_CTX_free(ctx); };

    if (EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key.data(), iv) != 1)
        return {};

    auto plaintext_buf = ByteBuffer::create_uninitialized(ciphertext.size() + 16);
    if (plaintext_buf.is_error())
        return {};
    auto plaintext = plaintext_buf.release_value();

    int out_len1 = 0;
    if (EVP_DecryptUpdate(ctx, plaintext.data(), &out_len1, ciphertext.data(), static_cast<int>(ciphertext.size())) != 1)
        return {};

    int out_len2 = 0;
    if (EVP_DecryptFinal_ex(ctx, plaintext.data() + out_len1, &out_len2) != 1)
        return {};

    size_t total_len = static_cast<size_t>(out_len1 + out_len2);
    ReadonlyBytes decrypted = plaintext.bytes().slice(0, total_len);

    // Chromium cookie DB schema v24+ prefixes plaintext with SHA-256(host_key) (32 bytes).
    if (strip_sha256_domain_digest && decrypted.size() >= SHA256_DIGEST_SIZE) {
        unsigned char expected_digest[SHA256_DIGEST_SIZE];
        SHA256(reinterpret_cast<unsigned char const*>(host_key.characters_without_null_termination()), host_key.length(), expected_digest);
        if (memcmp(decrypted.data(), expected_digest, SHA256_DIGEST_SIZE) == 0)
            decrypted = decrypted.slice(SHA256_DIGEST_SIZE);
    }

    // Reject values containing NUL bytes or invalid UTF-8 (strong signal of a mismatched decryption key).
    for (u8 byte : decrypted) {
        if (byte == 0)
            return {};
    }

    auto value = String::from_utf8(StringView { decrypted });
    if (value.is_error())
        return {};
    return value.release_value();
}

ErrorOr<ImportedCookiesOutcome> import_chromium_cookies(ByteString const& cookies_sqlite_path, StringView storage_key_name, Optional<ByteString> const& password_override)
{
    auto copy = TRY(open_sqlite_copy(cookies_sqlite_path));
    auto& db = *copy.database;

    int db_version = 0;
    if (auto meta_stmt = db.prepare_statement("SELECT value FROM meta WHERE key = 'version';"sv); !meta_stmt.is_error()) {
        // Unlike a missing meta table (no prepared statement), a failure to read it means the copy is unreadable.
        TRY(db.try_execute_statement(meta_stmt.value(), [&](Database::StatementID stmt_id) -> ErrorOr<void> {
            auto value_str = db.result_column<ByteString>(stmt_id, 0);
            if (auto parsed = value_str.to_number<int>(); parsed.has_value())
                db_version = *parsed;
            return {};
        }));
    }
    bool const has_domain_digest_prefix = db_version >= 24;

#if defined(AK_OS_MACOS)
    constexpr int pbkdf2_iterations = 1003;
#else
    constexpr int pbkdf2_iterations = 1;
#endif

    Optional<ByteBuffer> v10_key;
    Optional<ByteBuffer> v11_key;
    bool attempted_platform_secret = false;
    bool platform_secret_unavailable = false;

    auto ensure_v10_key = [&]() -> Optional<ReadonlyBytes> {
        if (v10_key.has_value())
            return v10_key->bytes();
#if defined(AK_OS_MACOS)
        Optional<ByteString> password = password_override;
        if (!password.has_value() && !attempted_platform_secret) {
            attempted_platform_secret = true;
            password = retrieve_browser_safe_storage_password(storage_key_name);
            if (!password.has_value())
                platform_secret_unavailable = true;
        }
        if (!password.has_value())
            return {};
        auto derived = derive_chromium_cookie_key(*password, pbkdf2_iterations);
#else
        auto password = password_override.value_or("peanuts"sv);
        auto derived = derive_chromium_cookie_key(password, pbkdf2_iterations);
#endif
        if (derived.is_error())
            return {};
        v10_key = derived.release_value();
        return v10_key->bytes();
    };

    auto ensure_v11_key = [&]() -> Optional<ReadonlyBytes> {
        if (v11_key.has_value())
            return v11_key->bytes();
        Optional<ByteString> password = password_override;
        if (!password.has_value() && !attempted_platform_secret) {
            attempted_platform_secret = true;
            password = retrieve_browser_safe_storage_password(storage_key_name);
            if (!password.has_value())
                platform_secret_unavailable = true;
        }
        if (!password.has_value())
            return {};
        auto derived = derive_chromium_cookie_key(*password, pbkdf2_iterations);
        if (derived.is_error())
            return {};
        v11_key = derived.release_value();
        return v11_key->bytes();
    };

    auto statement = TRY(db.prepare_statement(
        "SELECT host_key, name, value, encrypted_value, path, expires_utc, is_secure, is_httponly, samesite, creation_utc, last_access_utc, has_expires "
        "FROM cookies;"sv));

    ImportedCookiesOutcome outcome;
    auto now = UnixDateTime::now();

    TRY(db.try_execute_statement(statement, [&](auto stmt_id) -> ErrorOr<void> {
        auto raw_host = db.result_column<ByteString>(stmt_id, 0);
        auto raw_name = db.result_column<ByteString>(stmt_id, 1);
        auto raw_value = db.result_column<ByteString>(stmt_id, 2);
        auto encrypted_value = db.result_column<ByteBuffer>(stmt_id, 3);
        auto raw_path = db.result_column<ByteString>(stmt_id, 4);
        auto expires_utc = db.result_column<i64>(stmt_id, 5);
        auto is_secure = db.result_column<int>(stmt_id, 6) != 0;
        auto is_httponly = db.result_column<int>(stmt_id, 7) != 0;
        auto samesite = db.result_column<int>(stmt_id, 8);
        auto creation_utc = db.result_column<i64>(stmt_id, 9);
        auto last_access_utc = db.result_column<i64>(stmt_id, 10);
        auto has_expires = db.result_column<int>(stmt_id, 11) != 0;

        bool host_only = true;
        auto domain = normalize_cookie_domain(raw_host, host_only);
        if (!domain.has_value())
            return {};

        auto name = String::from_utf8(raw_name.view());
        if (name.is_error() || name.value().is_empty())
            return {};

        auto path = String::from_utf8(raw_path.view()).value_or("/"_string);
        if (path.is_empty())
            path = "/"_string;

        UnixDateTime expiry_time;
        bool persistent = false;
        if (has_expires && expires_utc > 0) {
            expiry_time = chromium_utc_microseconds_to_unix(expires_utc);
            if (expiry_time <= now)
                return {};
            persistent = true;
        } else {
            expiry_time = UnixDateTime::from_unix_time_parts(3000, 1, 1, 0, 0, 0, 0);
            persistent = false;
        }

        Optional<String> cookie_value;
        if (!raw_value.is_empty()) {
            if (auto utf8 = String::from_utf8(raw_value.view()); !utf8.is_error())
                cookie_value = utf8.release_value();
        } else if (encrypted_value.size() > 3) {
            auto prefix = StringView { encrypted_value.bytes().slice(0, 3) };
            Optional<ReadonlyBytes> key;
            if (prefix == "v10"sv)
                key = ensure_v10_key();
            else if (prefix == "v11"sv)
                key = ensure_v11_key();

            if (key.has_value())
                cookie_value = decrypt_chromium_cookie_value(encrypted_value.bytes(), *key, has_domain_digest_prefix, raw_host);

            if (!cookie_value.has_value()) {
                ++outcome.skipped_encrypted;
                return {};
            }
        } else {
            cookie_value = String {};
        }

        if (!cookie_value.has_value())
            return {};

        HTTP::Cookie::Cookie cookie;
        cookie.name = name.release_value();
        cookie.value = cookie_value.release_value();
        cookie.same_site = chromium_samesite_to_cookie(samesite);
        cookie.creation_time = creation_utc > 0 ? chromium_utc_microseconds_to_unix(creation_utc) : now;
        cookie.last_access_time = last_access_utc > 0 ? chromium_utc_microseconds_to_unix(last_access_utc) : now;
        cookie.expiry_time = expiry_time;
        cookie.domain = domain.release_value();
        cookie.path = move(path);
        cookie.secure = is_secure;
        cookie.http_only = is_httponly;
        cookie.host_only = host_only;
        cookie.persistent = persistent;
        outcome.cookies.append(move(cookie));
        return {};
    }));

    if (outcome.skipped_encrypted > 0 && platform_secret_unavailable) {
        outcome.warning = MUST(String::formatted(
            "Skipped {} encrypted cookies because the system keyring could not be unlocked or accessed.",
            outcome.skipped_encrypted));
    } else if (outcome.skipped_encrypted > 0 && outcome.cookies.is_empty()) {
        outcome.warning = MUST(String::formatted(
            "Could not decrypt {} encrypted cookies from this profile.",
            outcome.skipped_encrypted));
    }

    return outcome;
}

ErrorOr<ImportedCookiesOutcome> import_firefox_cookies(ByteString const& cookies_sqlite_path)
{
    auto copy = TRY(open_sqlite_copy(cookies_sqlite_path));
    auto& db = *copy.database;

    auto statement = TRY(db.prepare_statement(
        "SELECT host, name, value, path, expiry, isSecure, isHttpOnly, sameSite, creationTime, lastAccessed "
        "FROM moz_cookies;"sv));

    ImportedCookiesOutcome outcome;
    auto now = UnixDateTime::now();

    TRY(db.try_execute_statement(statement, [&](auto stmt_id) -> ErrorOr<void> {
        auto raw_host = db.result_column<ByteString>(stmt_id, 0);
        auto raw_name = db.result_column<ByteString>(stmt_id, 1);
        auto raw_value = db.result_column<ByteString>(stmt_id, 2);
        auto raw_path = db.result_column<ByteString>(stmt_id, 3);
        auto expiry_seconds = db.result_column<i64>(stmt_id, 4);
        auto is_secure = db.result_column<int>(stmt_id, 5) != 0;
        auto is_httponly = db.result_column<int>(stmt_id, 6) != 0;
        auto samesite = db.result_column<int>(stmt_id, 7);
        auto creation_us = db.result_column<i64>(stmt_id, 8);
        auto last_accessed_us = db.result_column<i64>(stmt_id, 9);

        bool host_only = true;
        auto domain = normalize_cookie_domain(raw_host, host_only);
        if (!domain.has_value())
            return {};

        auto name = String::from_utf8(raw_name.view());
        auto value = String::from_utf8(raw_value.view());
        if (name.is_error() || name.value().is_empty() || value.is_error())
            return {};

        auto path = String::from_utf8(raw_path.view()).value_or("/"_string);
        if (path.is_empty())
            path = "/"_string;

        UnixDateTime expiry_time;
        bool persistent = false;
        if (expiry_seconds > 0) {
            expiry_time = UnixDateTime::from_seconds_since_epoch(expiry_seconds);
            if (expiry_time <= now)
                return {};
            persistent = true;
        } else {
            expiry_time = UnixDateTime::from_unix_time_parts(3000, 1, 1, 0, 0, 0, 0);
            persistent = false;
        }

        HTTP::Cookie::Cookie cookie;
        cookie.name = name.release_value();
        cookie.value = value.release_value();
        cookie.same_site = firefox_samesite_to_cookie(samesite);
        cookie.creation_time = creation_us > 0 ? UnixDateTime::from_seconds_since_epoch(creation_us / 1'000'000LL) : now;
        cookie.last_access_time = last_accessed_us > 0 ? UnixDateTime::from_seconds_since_epoch(last_accessed_us / 1'000'000LL) : now;
        cookie.expiry_time = expiry_time;
        cookie.domain = domain.release_value();
        cookie.path = move(path);
        cookie.secure = is_secure;
        cookie.http_only = is_httponly;
        cookie.host_only = host_only;
        cookie.persistent = persistent;
        outcome.cookies.append(move(cookie));
        return {};
    }));

    return outcome;
}

size_t count_imported_bookmarks(ReadonlySpan<ImportedBookmarkNode> nodes)
{
    size_t count = 0;
    for (auto const& node : nodes) {
        if (node.is_folder)
            count += count_imported_bookmarks(node.children);
        else
            ++count;
    }
    return count;
}

ErrorOr<BrowserImportResult> import_browser_data(BrowserImportRequest const& request, CookieJar* target_cookie_jar)
{
    BrowserImportResult result;

    if (request.import_bookmarks) {
        if (auto sidebar_path = find_arc_sidebar_path(request.profile_path); request.family == BrowserFamily::Chromium && sidebar_path.has_value()) {
            // Do not fall back to the Bookmarks file, which can be long out of date.
            auto bookmarks = import_arc_bookmarks(*sidebar_path, LexicalPath::basename(request.profile_path));
            if (!bookmarks.is_error()) {
                result.bookmarks = bookmarks.release_value();
                result.bookmark_count = count_imported_bookmarks(result.bookmarks);
            } else {
                result.warning = MUST(String::formatted("Could not read the bookmarks in Arc's sidebar: {}.", bookmarks.error()));
            }
        } else if (request.family == BrowserFamily::Chromium) {
            auto bookmarks_path = LexicalPath::join(request.profile_path, "Bookmarks"sv).string();
            if (FileSystem::exists(bookmarks_path)) {
                auto bookmarks = import_chromium_bookmarks(bookmarks_path);
                if (!bookmarks.is_error()) {
                    result.bookmarks = bookmarks.release_value();
                    result.bookmark_count = count_imported_bookmarks(result.bookmarks);
                }
            }
        } else {
            auto places_path = LexicalPath::join(request.profile_path, "places.sqlite"sv).string();
            if (FileSystem::exists(places_path)) {
                auto bookmarks = import_firefox_bookmarks(places_path);
                if (!bookmarks.is_error()) {
                    result.bookmarks = bookmarks.release_value();
                    result.bookmark_count = count_imported_bookmarks(result.bookmarks);
                }
            }
        }
    }

    if (request.import_cookies) {
        auto add_warning = [&](String warning) {
            result.warning = result.warning.has_value() ? MUST(String::formatted("{} {}", *result.warning, warning)) : move(warning);
        };

        if (request.family == BrowserFamily::Chromium) {
            if (auto cookies_path = find_chromium_cookies_db_path(request.profile_path); cookies_path.has_value()) {
                auto cookies = import_chromium_cookies(*cookies_path, request.storage_key_name);
                if (!cookies.is_error()) {
                    result.cookies = move(cookies.value().cookies);
                    result.skipped_encrypted_cookies = cookies.value().skipped_encrypted;
                    if (auto& warning = cookies.value().warning; warning.has_value())
                        add_warning(warning.release_value());
                } else {
                    add_warning(MUST(String::formatted("Could not read cookies database: {}", cookies.error())));
                }
            }
        } else {
            auto cookies_path = LexicalPath::join(request.profile_path, "cookies.sqlite"sv).string();
            if (FileSystem::exists(cookies_path)) {
                auto cookies = import_firefox_cookies(cookies_path);
                if (!cookies.is_error()) {
                    result.cookies = move(cookies.value().cookies);
                    result.skipped_encrypted_cookies = cookies.value().skipped_encrypted;
                    if (auto& warning = cookies.value().warning; warning.has_value())
                        add_warning(warning.release_value());
                } else {
                    add_warning(MUST(String::formatted("Could not read cookies database: {}", cookies.error())));
                }
            }
        }

        if (target_cookie_jar && !result.cookies.is_empty())
            result.imported_cookies_count = target_cookie_jar->import_cookies(result.cookies);
        else
            result.imported_cookies_count = result.cookies.size();
    }

    return result;
}

String serialize_importable_profiles_json(ReadonlySpan<ImportableBrowserProfile> profiles)
{
    JsonArray array;
    for (auto const& profile : profiles) {
        JsonObject object;
        object.set("id"sv, profile.id);
        object.set("family"sv, profile.family == BrowserFamily::Firefox ? "firefox"sv : "chromium"sv);
        object.set("browserName"sv, profile.browser_name);
        object.set("profileName"sv, profile.profile_name);
        object.set("storageKeyName"sv, profile.storage_key_name);
        object.set("profilePath"sv, profile.profile_path.view());
        object.set("hasBookmarks"sv, profile.has_bookmarks);
        object.set("hasCookies"sv, profile.has_cookies);
        array.must_append(move(object));
    }
    return JsonValue(move(array)).serialized();
}

Vector<ImportableBrowserProfile> parse_importable_profiles_json(StringView json_text)
{
    Vector<ImportableBrowserProfile> profiles;
    auto parsed = JsonValue::from_string(json_text);
    if (parsed.is_error() || !parsed.value().is_array())
        return profiles;

    parsed.value().as_array().for_each([&](JsonValue const& value) {
        if (!value.is_object())
            return;
        auto const& object = value.as_object();
        auto id = object.get_string("id"sv);
        auto browser_name = object.get_string("browserName"sv);
        auto profile_path = object.get_string("profilePath"sv);
        if (!id.has_value() || !browser_name.has_value() || !profile_path.has_value())
            return;

        auto family_str = object.get_string("family"sv).value_or("chromium"_string);
        profiles.append({
            .id = *id,
            .family = family_str == "firefox"sv ? BrowserFamily::Firefox : BrowserFamily::Chromium,
            .browser_name = *browser_name,
            .profile_name = object.get_string("profileName"sv).value_or("Default"_string),
            .storage_key_name = object.get_string("storageKeyName"sv).value_or(String {}),
            .profile_path = profile_path->to_byte_string(),
            .has_bookmarks = object.get_bool("hasBookmarks"sv).value_or(false),
            .has_cookies = object.get_bool("hasCookies"sv).value_or(false),
        });
    });

    return profiles;
}

String serialize_browser_import_request_json(BrowserImportRequest const& request)
{
    JsonObject object;
    object.set("profilePath"sv, request.profile_path.view());
    object.set("family"sv, request.family == BrowserFamily::Firefox ? "firefox"sv : "chromium"sv);
    object.set("browserName"sv, request.browser_name);
    object.set("storageKeyName"sv, request.storage_key_name);
    object.set("importBookmarks"sv, request.import_bookmarks);
    object.set("importCookies"sv, request.import_cookies);
    return JsonValue(move(object)).serialized();
}

Optional<BrowserImportRequest> parse_browser_import_request_json(StringView json_text)
{
    auto parsed = JsonValue::from_string(json_text);
    if (parsed.is_error() || !parsed.value().is_object())
        return {};
    auto const& object = parsed.value().as_object();
    auto profile_path = object.get_string("profilePath"sv);
    if (!profile_path.has_value() || profile_path->is_empty())
        return {};
    auto family_str = object.get_string("family"sv).value_or("chromium"_string);
    return BrowserImportRequest {
        .profile_path = profile_path->to_byte_string(),
        .family = family_str == "firefox"sv ? BrowserFamily::Firefox : BrowserFamily::Chromium,
        .browser_name = object.get_string("browserName"sv).value_or(String {}),
        .storage_key_name = object.get_string("storageKeyName"sv).value_or(String {}),
        .import_bookmarks = object.get_bool("importBookmarks"sv).value_or(true),
        .import_cookies = object.get_bool("importCookies"sv).value_or(true),
    };
}

String serialize_browser_import_result_json(BrowserImportResult const& result)
{
    JsonObject object;
    object.set("bookmarks"sv, serialize_bookmark_nodes(result.bookmarks));
    object.set("bookmarkCount"sv, result.bookmark_count);
    object.set("importedCookiesCount"sv, result.imported_cookies_count);
    object.set("skippedEncryptedCookies"sv, result.skipped_encrypted_cookies);
    if (result.warning.has_value())
        object.set("warning"sv, *result.warning);
    return JsonValue(move(object)).serialized();
}

BrowserImportResult parse_browser_import_result_json(StringView json_text)
{
    BrowserImportResult result;
    auto parsed = JsonValue::from_string(json_text);
    if (parsed.is_error() || !parsed.value().is_object())
        return result;
    auto const& object = parsed.value().as_object();
    if (auto bookmarks = object.get_array("bookmarks"sv); bookmarks.has_value())
        result.bookmarks = parse_bookmark_nodes(*bookmarks);
    result.bookmark_count = object.get_integer<size_t>("bookmarkCount"sv).value_or(count_imported_bookmarks(result.bookmarks));
    result.imported_cookies_count = object.get_integer<size_t>("importedCookiesCount"sv).value_or(0);
    result.skipped_encrypted_cookies = object.get_integer<size_t>("skippedEncryptedCookies"sv).value_or(0);
    if (auto warning = object.get_string("warning"sv); warning.has_value() && !warning->is_empty())
        result.warning = *warning;
    return result;
}

}
