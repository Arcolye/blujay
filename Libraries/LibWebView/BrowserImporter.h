/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <LibHTTP/Cookie/Cookie.h>
#include <LibWebView/Forward.h>

namespace WebView {

enum class BrowserFamily : u8 {
    Chromium,
    Firefox,
};

struct ImportableBrowserProfile {
    String id;
    BrowserFamily family { BrowserFamily::Chromium };
    String browser_name;
    String profile_name;
    String storage_key_name;
    ByteString profile_path;
    bool has_bookmarks { false };
    bool has_cookies { false };
};

struct ImportedBookmarkNode {
    bool is_folder { false };
    String title;
    Optional<String> url;
    Vector<ImportedBookmarkNode> children;
};

struct BrowserImportRequest {
    ByteString profile_path;
    BrowserFamily family { BrowserFamily::Chromium };
    String browser_name;
    String storage_key_name;
    bool import_bookmarks { true };
    bool import_cookies { true };
};

struct BrowserImportResult {
    Vector<ImportedBookmarkNode> bookmarks;
    size_t bookmark_count { 0 };
    Vector<HTTP::Cookie::Cookie> cookies;
    size_t imported_cookies_count { 0 };
    size_t skipped_encrypted_cookies { 0 };
    Optional<String> warning;
};

struct ImportedCookiesOutcome {
    Vector<HTTP::Cookie::Cookie> cookies;
    size_t skipped_encrypted { 0 };
    Optional<String> warning;
};

// Platform-specific retrieval of a Chromium-family browser's Safe Storage password
// (Freedesktop Secret Service on Linux, Keychain on macOS).
Optional<ByteString> retrieve_browser_safe_storage_password(StringView storage_key_name);

WEBVIEW_API Vector<ImportableBrowserProfile> discover_importable_browsers(Optional<ByteString> const& home_directory_override = {});
WEBVIEW_API Vector<ImportableBrowserProfile> discover_chromium_profiles(StringView browser_name, StringView storage_key_name, ByteString const& user_data_dir);
WEBVIEW_API Vector<ImportableBrowserProfile> discover_firefox_profiles(StringView browser_name, ByteString const& profiles_root_dir);

WEBVIEW_API ErrorOr<Vector<ImportedBookmarkNode>> import_chromium_bookmarks(ByteString const& bookmarks_json_path);
WEBVIEW_API ErrorOr<Vector<ImportedBookmarkNode>> import_arc_bookmarks(ByteString const& sidebar_json_path, StringView profile_dir_name);
WEBVIEW_API ErrorOr<Vector<ImportedBookmarkNode>> import_firefox_bookmarks(ByteString const& places_sqlite_path);

WEBVIEW_API ErrorOr<ByteBuffer> derive_chromium_cookie_key(StringView password, int pbkdf2_iterations);
WEBVIEW_API Optional<String> decrypt_chromium_cookie_value(ReadonlyBytes encrypted_value, ReadonlyBytes key, bool strip_sha256_domain_digest, StringView host_key);

WEBVIEW_API ErrorOr<ImportedCookiesOutcome> import_chromium_cookies(ByteString const& cookies_sqlite_path, StringView storage_key_name, Optional<ByteString> const& password_override = {});
WEBVIEW_API ErrorOr<ImportedCookiesOutcome> import_firefox_cookies(ByteString const& cookies_sqlite_path);

WEBVIEW_API size_t count_imported_bookmarks(ReadonlySpan<ImportedBookmarkNode>);
WEBVIEW_API ErrorOr<BrowserImportResult> import_browser_data(BrowserImportRequest const&, CookieJar* target_cookie_jar = nullptr);

WEBVIEW_API String serialize_importable_profiles_json(ReadonlySpan<ImportableBrowserProfile>);
WEBVIEW_API Vector<ImportableBrowserProfile> parse_importable_profiles_json(StringView);

WEBVIEW_API String serialize_browser_import_request_json(BrowserImportRequest const&);
WEBVIEW_API Optional<BrowserImportRequest> parse_browser_import_request_json(StringView);

WEBVIEW_API String serialize_browser_import_result_json(BrowserImportResult const&);
WEBVIEW_API BrowserImportResult parse_browser_import_result_json(StringView);

}
