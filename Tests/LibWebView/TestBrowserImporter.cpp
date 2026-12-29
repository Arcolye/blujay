/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/LexicalPath.h>
#include <AK/Random.h>
#include <AK/ScopeGuard.h>
#include <AK/Time.h>
#include <LibCore/Directory.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibDatabase/Database.h>
#include <LibFileSystem/FileSystem.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/BrowserImporter.h>
#include <LibWebView/CookieJar.h>

#include <openssl/evp.h>
#include <openssl/sha.h>
#include <string.h>

namespace {

static ByteString make_temp_dir(StringView tag)
{
    auto dir = LexicalPath::join(
        Core::StandardPaths::tempfile_directory(),
        ByteString::formatted("test-browser-importer-{}-{}-{}", tag, Core::System::getpid(), get_random<u64>()))
                   .string();
    MUST(Core::Directory::create(dir, Core::Directory::CreateDirectories::Yes));
    return dir;
}

static void write_text_file(ByteString const& path, StringView contents)
{
    auto parent = LexicalPath::dirname(path);
    MUST(Core::Directory::create(parent, Core::Directory::CreateDirectories::Yes));
    auto file = MUST(Core::File::open(path, Core::File::OpenMode::Write));
    MUST(file->write_until_depleted(contents.bytes()));
}

static ByteBuffer encrypt_chromium_cookie(StringView prefix, ReadonlyBytes key, StringView plaintext, Optional<StringView> sha256_host_key = {})
{
    ByteBuffer input;
    if (sha256_host_key.has_value()) {
        unsigned char digest[32];
        SHA256(reinterpret_cast<unsigned char const*>(sha256_host_key->characters_without_null_termination()), sha256_host_key->length(), digest);
        MUST(input.try_append(digest, sizeof(digest)));
    }
    MUST(input.try_append(plaintext.bytes()));

    unsigned char iv[16];
    memset(iv, ' ', sizeof(iv));

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    VERIFY(ctx);
    ScopeGuard free_ctx = [&] { EVP_CIPHER_CTX_free(ctx); };

    VERIFY(EVP_EncryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key.data(), iv) == 1);
    auto cipher = MUST(ByteBuffer::create_uninitialized(input.size() + 32));
    int len1 = 0;
    VERIFY(EVP_EncryptUpdate(ctx, cipher.data(), &len1, input.data(), static_cast<int>(input.size())) == 1);
    int len2 = 0;
    VERIFY(EVP_EncryptFinal_ex(ctx, cipher.data() + len1, &len2) == 1);

    ByteBuffer result;
    MUST(result.try_append(prefix.bytes()));
    MUST(result.try_append(cipher.bytes().slice(0, static_cast<size_t>(len1 + len2))));
    return result;
}

} // namespace

TEST_CASE(chromium_profile_discovery_and_bookmarks)
{
    auto root = make_temp_dir("chromium-discovery"sv);
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(root, FileSystem::RecursionMode::Allowed); };

    auto user_data = LexicalPath::join(root, "google-chrome"sv).string();
    write_text_file(
        LexicalPath::join(user_data, "Local State"sv).string(),
        R"({"profile":{"info_cache":{"Default":{"name":"Personal"},"Profile 1":{"name":"Work"}}}})"sv);

    auto default_bookmarks = LexicalPath::join(user_data, "Default/Bookmarks"sv).string();
    write_text_file(default_bookmarks, R"({
        "roots": {
            "bookmark_bar": {
                "type": "folder",
                "name": "Bookmarks bar",
                "children": [
                    { "type": "url", "name": "Blujay", "url": "https://blujaybrowser.com/" },
                    { "type": "url", "name": "Internal", "url": "chrome://settings" },
                    {
                        "type": "folder",
                        "name": "Dev",
                        "children": [
                            { "type": "url", "name": "Docs", "url": "https://docs.example.com/guide" }
                        ]
                    }
                ]
            },
            "other": { "type": "folder", "name": "Other bookmarks", "children": [] }
        }
    })"sv);

    // Profile 1 has a Cookies file only.
    write_text_file(LexicalPath::join(user_data, "Profile 1/Network/Cookies"sv).string(), ""sv);

    auto profiles = WebView::discover_chromium_profiles("Google Chrome"sv, "chrome"sv, user_data);
    EXPECT_EQ(profiles.size(), 2u);
    EXPECT_EQ(profiles[0].profile_name, "Personal"sv);
    EXPECT(profiles[0].has_bookmarks);
    EXPECT(!profiles[0].has_cookies);
    EXPECT_EQ(profiles[1].profile_name, "Work"sv);
    EXPECT(!profiles[1].has_bookmarks);
    EXPECT(profiles[1].has_cookies);

    auto bookmarks = MUST(WebView::import_chromium_bookmarks(default_bookmarks));
    // Single populated root ("bookmark_bar") is unwrapped into its direct children.
    EXPECT_EQ(bookmarks.size(), 2u);
    EXPECT(!bookmarks[0].is_folder);
    EXPECT_EQ(bookmarks[0].title, "Blujay"sv);
    EXPECT_EQ(bookmarks[0].url.value(), "https://blujaybrowser.com/"sv);
    EXPECT(bookmarks[1].is_folder);
    EXPECT_EQ(bookmarks[1].title, "Dev"sv);
    EXPECT_EQ(bookmarks[1].children.size(), 1u);
    EXPECT_EQ(bookmarks[1].children[0].url.value(), "https://docs.example.com/guide"sv);
    EXPECT_EQ(WebView::count_imported_bookmarks(bookmarks), 2u);
}

TEST_CASE(arc_sidebar_bookmarks)
{
    auto root = make_temp_dir("arc-sidebar"sv);
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(root, FileSystem::RecursionMode::Allowed); };

    auto sidebar_path = LexicalPath::join(root, "StorableSidebar.json"sv).string();
    write_text_file(sidebar_path, R"({
        "sidebar": { "containers": [
            { "global": {} },
            {
                "topAppsContainerIDs": [
                    { "default": true }, "favorites",
                    { "custom": { "_0": { "directoryBasename": "Profile 1" } } }, "work-favorites"
                ],
                "spaces": [
                    "s1", { "id": "s1", "title": "Home", "profile": { "default": true }, "containerIDs": ["unpinned", "s1-unpinned", "pinned", "s1-pinned"] },
                    "s2", { "id": "s2", "title": "Work", "profile": { "custom": { "_0": { "directoryBasename": "Profile 1" } } }, "containerIDs": ["pinned", "s2-pinned", "unpinned", "s2-unpinned"] }
                ],
                "items": [
                    "favorites", { "id": "favorites", "title": null, "childrenIds": ["mail"], "data": { "itemContainer": {} } },
                    "mail", { "id": "mail", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Mail", "savedURL": "https://mail.example.com/" } } },
                    "work-favorites", { "id": "work-favorites", "title": null, "childrenIds": [], "data": { "itemContainer": {} } },
                    "s1-unpinned", { "id": "s1-unpinned", "title": null, "childrenIds": ["open"], "data": { "itemContainer": {} } },
                    "open", { "id": "open", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Open", "savedURL": "https://open.example.com/" } } },
                    "s1-pinned", { "id": "s1-pinned", "title": null, "childrenIds": ["renamed", "folder", "empty", "internal", "missing"], "data": { "itemContainer": {} } },
                    "folder", { "id": "folder", "title": "Folder", "childrenIds": ["split", "untitled", "folder"], "data": { "list": {} } },
                    "split", { "id": "split", "title": null, "childrenIds": ["left", "right"], "data": { "splitView": {} } },
                    "right", { "id": "right", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Right", "savedURL": "https://right.example.com/" } } },
                    "left", { "id": "left", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Left", "savedURL": "https://left.example.com/" } } },
                    "untitled", { "id": "untitled", "title": null, "childrenIds": [], "data": { "tab": { "savedURL": "https://untitled.example.com/" } } },
                    "renamed", { "id": "renamed", "title": "My name", "childrenIds": [], "data": { "tab": { "savedTitle": "Page title", "savedURL": "https://renamed.example.com/" } } },
                    "empty", { "id": "empty", "title": "Empty", "childrenIds": [], "data": { "list": {} } },
                    "internal", { "id": "internal", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Settings", "savedURL": "arc://settings" } } },
                    "s2-pinned", { "id": "s2-pinned", "title": null, "childrenIds": ["tracker"], "data": { "itemContainer": {} } },
                    "tracker", { "id": "tracker", "title": null, "childrenIds": [], "data": { "tab": { "savedTitle": "Tracker", "savedURL": "https://tracker.example.com/" } } }
                ]
            }
        ] }
    })"sv);

    // Arc can also have this file, with bookmarks that are out of date.
    auto user_data = LexicalPath::join(root, "User Data"sv).string();
    write_text_file(LexicalPath::join(user_data, "Default/Bookmarks"sv).string(),
        R"({ "roots": { "bookmark_bar": { "type": "folder", "name": "Old", "children": [{ "type": "url", "name": "Old", "url": "https://old.example.com/" }] } } })"sv);
    MUST(Core::Directory::create(LexicalPath::join(user_data, "Profile 1"sv).string(), Core::Directory::CreateDirectories::Yes));

    auto profiles = WebView::discover_chromium_profiles("Arc"sv, "Arc Safe Storage"sv, user_data);
    EXPECT_EQ(profiles.size(), 2u);
    EXPECT(profiles[0].has_bookmarks);
    EXPECT(profiles[1].has_bookmarks);

    auto import_profile = [&](WebView::ImportableBrowserProfile const& profile) {
        return MUST(WebView::import_browser_data({
            .profile_path = profile.profile_path,
            .family = profile.family,
            .browser_name = profile.browser_name,
            .storage_key_name = profile.storage_key_name,
            .import_bookmarks = true,
            .import_cookies = true,
        }));
    };

    auto result = import_profile(profiles[0]);
    EXPECT(!result.warning.has_value());
    EXPECT_EQ(result.bookmark_count, 5u);
    EXPECT_EQ(result.bookmarks.size(), 2u);
    EXPECT_EQ(result.bookmarks[0].title, "Favorites"sv);
    EXPECT_EQ(result.bookmarks[0].children.size(), 1u);
    EXPECT_EQ(result.bookmarks[0].children[0].title, "Mail"sv);

    auto const& home = result.bookmarks[1];
    EXPECT_EQ(home.title, "Home"sv);
    EXPECT_EQ(home.children.size(), 2u);
    EXPECT_EQ(home.children[0].title, "My name"sv);
    EXPECT_EQ(home.children[0].url.value(), "https://renamed.example.com/"sv);

    auto const& folder = home.children[1];
    EXPECT(folder.is_folder);
    EXPECT_EQ(folder.title, "Folder"sv);
    EXPECT_EQ(folder.children.size(), 3u);
    EXPECT_EQ(folder.children[0].title, "Left"sv);
    EXPECT_EQ(folder.children[1].title, "Right"sv);
    EXPECT_EQ(folder.children[2].title, "https://untitled.example.com/"sv);

    // The only folder of the other profile is unwrapped.
    result = import_profile(profiles[1]);
    EXPECT_EQ(result.bookmarks.size(), 1u);
    EXPECT_EQ(result.bookmarks[0].title, "Tracker"sv);

    // A sidebar that cannot be read is reported, and does not import the old bookmarks instead.
    write_text_file(sidebar_path, R"({ "sidebar": {} })"sv);
    result = import_profile(profiles[0]);
    EXPECT(result.bookmarks.is_empty());
    EXPECT(result.warning.has_value());
}

TEST_CASE(chromium_cookie_decryption_v24_and_import)
{
    auto root = make_temp_dir("chromium-cookies"sv);
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(root, FileSystem::RecursionMode::Allowed); };

    {
        // Chromium keeps its Cookies database in rollback-journal (DELETE) mode. The importer switches its copy to
        // WAL, so SQLite creates the copy's -wal / -shm files on the first query: this is what crashed when the copy's
        // directory had already been removed.
        auto db = MUST(Database::Database::create(root, "Cookies"sv, { .journal_mode = Database::Database::JournalMode::Delete }));
        auto create_meta = MUST(db->prepare_statement("CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT);"sv));
        db->execute_statement(create_meta, {});
        auto insert_meta = MUST(db->prepare_statement("INSERT INTO meta (key, value) VALUES ('version', '24');"sv));
        db->execute_statement(insert_meta, {});

        auto create_cookies = MUST(db->prepare_statement(
            "CREATE TABLE cookies ("
            "host_key TEXT, name TEXT, value TEXT, encrypted_value BLOB, path TEXT, "
            "expires_utc INTEGER, is_secure INTEGER, is_httponly INTEGER, samesite INTEGER, "
            "creation_utc INTEGER, last_access_utc INTEGER, has_expires INTEGER);"sv));
        db->execute_statement(create_cookies, {});

#if defined(AK_OS_MACOS)
        constexpr int iterations = 1003;
#else
        constexpr int iterations = 1;
#endif
        auto key = MUST(WebView::derive_chromium_cookie_key("test-secret"sv, iterations));
        auto enc_v24 = encrypt_chromium_cookie("v10"sv, key.bytes(), "session_abc_123"sv, ".example.com"sv);
        auto enc_v11 = encrypt_chromium_cookie("v11"sv, key.bytes(), "token_xyz"sv, "app.example.org"sv);

        // Future Chromium expiry timestamp (year 2099 in microseconds since 1601).
        i64 future_us = (4070908800LL + 11644473600LL) * 1'000'000LL;
        i64 past_us = (1577836800LL + 11644473600LL) * 1'000'000LL;

        auto insert_cookie = MUST(db->prepare_statement(
            "INSERT INTO cookies VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);"sv));

        db->execute_statement(insert_cookie, {}, ".example.com"_string, "sid"_string, ""_string, enc_v24.bytes(), "/"_string, future_us, 1, 1, 1, future_us, future_us, 1);
        db->execute_statement(insert_cookie, {}, "app.example.org"_string, "auth"_string, ""_string, enc_v11.bytes(), "/api"_string, future_us, 1, 0, 2, future_us, future_us, 1);
        db->execute_statement(insert_cookie, {}, "plain.test"_string, "theme"_string, "dark"_string, ReadonlyBytes {}, "/"_string, 0LL, 0, 0, 0, 0LL, 0LL, 0);
        db->execute_statement(insert_cookie, {}, "expired.test"_string, "old"_string, "gone"_string, ReadonlyBytes {}, "/"_string, past_us, 0, 0, 1, past_us, past_us, 1);
    }

    auto db_path = LexicalPath::join(root, "Cookies.db"sv).string();
    auto outcome = MUST(WebView::import_chromium_cookies(db_path, "chrome"sv, ByteString { "test-secret" }));
    EXPECT_EQ(outcome.skipped_encrypted, 0u);
    EXPECT_EQ(outcome.cookies.size(), 3u);

    auto jar = WebView::CookieJar::create(WebView::IsPrivate::No);
    EXPECT_EQ(jar->import_cookies(outcome.cookies), 3u);

    auto example_url = URL::Parser::basic_parse("https://sub.example.com/"sv).release_value();
    auto example_cookie = jar->get_cookie(example_url, HTTP::Cookie::Source::Http, {}, HTTP::Cookie::SameSiteContext::same_site());
    EXPECT_EQ(example_cookie, "sid=session_abc_123"sv);

    auto app_url = URL::Parser::basic_parse("https://app.example.org/api/v1"sv).release_value();
    auto app_cookie = jar->get_cookie(app_url, HTTP::Cookie::Source::Http, {}, HTTP::Cookie::SameSiteContext::same_site());
    EXPECT_EQ(app_cookie, "auth=token_xyz"sv);
}

TEST_CASE(firefox_discovery_bookmarks_and_cookies)
{
    auto root = make_temp_dir("firefox-import"sv);
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(root, FileSystem::RecursionMode::Allowed); };

    auto profile_dir = LexicalPath::join(root, "abcd1234.default-release"sv).string();
    MUST(Core::Directory::create(profile_dir, Core::Directory::CreateDirectories::Yes));

    write_text_file(
        LexicalPath::join(root, "profiles.ini"sv).string(),
        "[Profile0]\nName=default-release\nIsRelative=1\nPath=abcd1234.default-release\nDefault=1\n"sv);

    // Create synthetic places.sqlite
    {
        auto db = MUST(Database::Database::create(profile_dir, "places_tmp"sv));
        auto s1 = MUST(db->prepare_statement("CREATE TABLE moz_places (id INTEGER PRIMARY KEY, url TEXT);"sv));
        db->execute_statement(s1, {});
        auto s2 = MUST(db->prepare_statement("CREATE TABLE moz_bookmarks (id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER, parent INTEGER, position INTEGER, title TEXT, guid TEXT);"sv));
        db->execute_statement(s2, {});

        auto ins_place = MUST(db->prepare_statement("INSERT INTO moz_places (id, url) VALUES (?, ?);"sv));
        db->execute_statement(ins_place, {}, 10, "https://ladybird.org/"_string);
        db->execute_statement(ins_place, {}, 11, "place:type=6&sort=14"_string);
        db->execute_statement(ins_place, {}, 12, "https://news.ycombinator.com/"_string);

        auto ins_bm = MUST(db->prepare_statement("INSERT INTO moz_bookmarks (id, type, fk, parent, position, title, guid) VALUES (?, ?, ?, ?, ?, ?, ?);"sv));
        db->execute_statement(ins_bm, {}, 1, 2, 0, 0, 0, ""_string, "root________"_string);
        db->execute_statement(ins_bm, {}, 2, 2, 0, 1, 0, "Bookmarks Toolbar"_string, "toolbar_____"_string);
        db->execute_statement(ins_bm, {}, 3, 1, 10, 2, 0, "Ladybird"_string, "bm1_________"_string);
        db->execute_statement(ins_bm, {}, 4, 1, 11, 2, 1, "Smart Query"_string, "bm2_________"_string);
        db->execute_statement(ins_bm, {}, 5, 2, 0, 2, 2, "Reading"_string, "fld1________"_string);
        db->execute_statement(ins_bm, {}, 6, 1, 12, 5, 0, "Hacker News"_string, "bm3_________"_string);
    }
    MUST(Core::System::rename(
        LexicalPath::join(profile_dir, "places_tmp.db"sv).string(),
        LexicalPath::join(profile_dir, "places.sqlite"sv).string()));

    // Create synthetic cookies.sqlite
    {
        auto db = MUST(Database::Database::create(profile_dir, "cookies_tmp"sv));
        auto s1 = MUST(db->prepare_statement(
            "CREATE TABLE moz_cookies ("
            "host TEXT, name TEXT, value TEXT, path TEXT, expiry INTEGER, "
            "isSecure INTEGER, isHttpOnly INTEGER, sameSite INTEGER, creationTime INTEGER, lastAccessed INTEGER);"sv));
        db->execute_statement(s1, {});

        i64 future_sec = 4070908800LL;
        i64 past_sec = 1577836800LL;
        auto ins_cookie = MUST(db->prepare_statement("INSERT INTO moz_cookies VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);"sv));
        db->execute_statement(ins_cookie, {}, ".mozilla.org"_string, "session"_string, "ff_val"_string, "/"_string, future_sec, 1, 1, 1, 0LL, 0LL);
        db->execute_statement(ins_cookie, {}, "expired.org"_string, "old"_string, "nope"_string, "/"_string, past_sec, 0, 0, 0, 0LL, 0LL);
    }
    MUST(Core::System::rename(
        LexicalPath::join(profile_dir, "cookies_tmp.db"sv).string(),
        LexicalPath::join(profile_dir, "cookies.sqlite"sv).string()));

    auto profiles = WebView::discover_firefox_profiles("Firefox"sv, root);
    EXPECT_EQ(profiles.size(), 1u);
    EXPECT_EQ(profiles[0].profile_name, "default-release"sv);
    EXPECT(profiles[0].has_bookmarks);
    EXPECT(profiles[0].has_cookies);

    auto jar = WebView::CookieJar::create(WebView::IsPrivate::No);
    WebView::BrowserImportRequest request {
        .profile_path = profiles[0].profile_path,
        .family = WebView::BrowserFamily::Firefox,
        .browser_name = "Firefox"_string,
        .storage_key_name = {},
        .import_bookmarks = true,
        .import_cookies = true,
    };

    auto result = MUST(WebView::import_browser_data(request, jar.ptr()));
    EXPECT_EQ(result.bookmark_count, 2u);
    EXPECT_EQ(result.imported_cookies_count, 1u);

    auto mozilla_url = URL::Parser::basic_parse("https://developer.mozilla.org/"sv).release_value();
    EXPECT_EQ(jar->get_cookie(mozilla_url, HTTP::Cookie::Source::Http, {}, HTTP::Cookie::SameSiteContext::same_site()), "session=ff_val"sv);

    // JSON round-trip for Hub <-> UI IPC
    auto serialized = WebView::serialize_browser_import_result_json(result);
    auto reparsed = WebView::parse_browser_import_result_json(serialized);
    EXPECT_EQ(reparsed.bookmark_count, 2u);
    EXPECT_EQ(reparsed.imported_cookies_count, 1u);
    EXPECT_EQ(reparsed.bookmarks.size(), 2u);
}

#if !defined(AK_OS_MACOS)
TEST_CASE(xdg_zen_and_firefox_discovery_on_linux)
{
    auto fake_home = make_temp_dir("xdg-discovery"sv);
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(fake_home, FileSystem::RecursionMode::Allowed); };

    auto zen_root = LexicalPath::join(fake_home, ".config/zen"sv).string();
    write_text_file(
        LexicalPath::join(zen_root, "profiles.ini"sv).string(),
        "[Profile0]\nName=Default (release)\nIsRelative=1\nPath=abc.Default (release)\n"sv);
    write_text_file(LexicalPath::join(zen_root, "abc.Default (release)/cookies.sqlite"sv).string(), ""sv);
    write_text_file(LexicalPath::join(zen_root, "abc.Default (release)/places.sqlite"sv).string(), ""sv);

    auto ff_root = LexicalPath::join(fake_home, ".config/mozilla/firefox"sv).string();
    write_text_file(
        LexicalPath::join(ff_root, "profiles.ini"sv).string(),
        "[Profile0]\nName=default-release\nIsRelative=1\nPath=xyz.default-release\n"sv);
    write_text_file(LexicalPath::join(ff_root, "xyz.default-release/cookies.sqlite"sv).string(), ""sv);

    auto profiles = WebView::discover_importable_browsers(fake_home);
    EXPECT_EQ(profiles.size(), 2u);
    bool found_zen = false;
    bool found_ff = false;
    for (auto const& profile : profiles) {
        if (profile.browser_name == "Zen Browser"sv && profile.profile_name == "Default (release)"sv)
            found_zen = profile.has_bookmarks && profile.has_cookies;
        if (profile.browser_name == "Firefox"sv && profile.profile_name == "default-release"sv)
            found_ff = profile.has_cookies;
    }
    EXPECT(found_zen);
    EXPECT(found_ff);
}
#endif
