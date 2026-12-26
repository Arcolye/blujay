/*
 * Blujay: about:import, which discovers other browsers and imports bookmarks & cookies.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/Platform.h>
#include <LibURL/Parser.h>
#include <LibWebView/BrowserImporter.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayImportPage.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/HubConnection.h>

namespace Ladybird {

namespace {

static URL::URL about_import_url()
{
    return URL::Parser::basic_parse("about:import"sv).release_value();
}

static bool is_import_page_on_shelf()
{
    return Application::bookmark_store().find_bookmark_by_url(about_import_url()).has_value();
}

static void insert_imported_nodes(
    BookmarkStore& store,
    ReadonlySpan<WebView::ImportedBookmarkNode> nodes,
    Optional<String> const& parent_folder_id,
    size_t& imported_count)
{
    for (auto const& node : nodes) {
        if (node.is_folder) {
            if (WebView::count_imported_bookmarks(node.children) == 0)
                continue;
            auto title = node.title.is_empty() ? "Imported"_string : node.title;
            Optional<String const&> parent_ref;
            if (parent_folder_id.has_value())
                parent_ref = *parent_folder_id;
            auto folder_id = store.add_folder(title, parent_ref);
            Optional<String> folder_opt = folder_id;
            insert_imported_nodes(store, node.children, folder_opt, imported_count);
            continue;
        }

        if (!node.url.has_value())
            continue;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            continue;

        Optional<String> title = node.title.is_empty() ? Optional<String> {} : Optional<String> { node.title };
        Optional<String const&> parent_ref;
        if (parent_folder_id.has_value())
            parent_ref = *parent_folder_id;
        store.add_bookmark(*parsed_url, move(title), {}, parent_ref, false);
        ++imported_count;
    }
}

} // namespace

void BlujayImportPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "loadProfiles"sv) {
        JsonArray profiles_array;
        if (auto* hub = HubConnection::the_if_connected()) {
            auto profiles_json = hub->discover_importable_browsers();
            if (auto parsed = JsonValue::from_string(profiles_json); !parsed.is_error() && parsed.value().is_array())
                profiles_array = parsed.release_value().as_array();
        }

        JsonObject response;
        response.set("profiles"sv, move(profiles_array));
#if defined(AK_OS_MACOS)
        response.set("platform"sv, "macos"sv);
#else
        response.set("platform"sv, "linux"sv);
#endif
        response.set("isOnShelf"sv, is_import_page_on_shelf());
        send_message("profilesLoaded"_string, move(response));
        return;
    }

    if (name == "importProfile"sv) {
        JsonObject response;
        auto* hub = HubConnection::the_if_connected();
        if (!hub || !data.is_object()) {
            response.set("warning"sv, "Invalid browser import request."sv);
            response.set("isOnShelf"sv, is_import_page_on_shelf());
            send_message("importFinished"_string, move(response));
            return;
        }

        auto request = WebView::parse_browser_import_request_json(data.serialized());
        if (!request.has_value()) {
            response.set("warning"sv, "Invalid browser import request."sv);
            response.set("isOnShelf"sv, is_import_page_on_shelf());
            send_message("importFinished"_string, move(response));
            return;
        }

        auto result_json = hub->import_browser_data(WebView::serialize_browser_import_request_json(*request));
        auto result = WebView::parse_browser_import_result_json(result_json);

        size_t imported_bookmarks = 0;
        if (request->import_bookmarks && !result.bookmarks.is_empty()) {
            auto& store = Application::bookmark_store();
            auto folder_title = request->browser_name.is_empty()
                ? "Imported"_string
                : MUST(String::formatted("Imported from {}", request->browser_name));
            auto wrapper_id = store.add_folder(folder_title);
            Optional<String> destination = wrapper_id;
            insert_imported_nodes(store, result.bookmarks, destination, imported_bookmarks);
        }

        response.set("browserName"sv, request->browser_name);
        response.set("importedBookmarks"sv, imported_bookmarks);
        response.set("importedCookies"sv, result.imported_cookies_count);
        response.set("skippedEncryptedCookies"sv, result.skipped_encrypted_cookies);
        if (result.warning.has_value())
            response.set("warning"sv, *result.warning);
        response.set("isOnShelf"sv, is_import_page_on_shelf());
        send_message("importFinished"_string, move(response));
        return;
    }

    if (name == "removeFromShelf"sv) {
        auto& store = Application::bookmark_store();
        if (auto item = store.find_bookmark_by_url(about_import_url()); item.has_value())
            store.remove_item(item->id);
        JsonObject response;
        response.set("isOnShelf"sv, is_import_page_on_shelf());
        send_message("shelfStatusChanged"_string, move(response));
    }
}

}
