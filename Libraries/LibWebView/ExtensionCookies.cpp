/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <LibHTTP/Cookie/ParsedCookie.h>
#include <LibURL/Parser.h>
#include <LibWebView/Application.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CookieJar.h>
#include <LibWebView/Extension.h>
#include <LibWebView/ExtensionCookies.h>
#include <LibWebView/ExtensionRegistry.h>
#include <LibWebView/ExtensionTabs.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>

namespace WebView::ExtensionCookies {

static constexpr StringView DEFAULT_COOKIE_STORE_ID = "firefox-default"sv;
static constexpr StringView PRIVATE_COOKIE_STORE_ID = "firefox-private"sv;

String cookie_store_id(IsPrivate is_private, Optional<String> const& session_key)
{
    if (session_key.has_value() && !session_key->is_empty()) {
        if (is_private == IsPrivate::Yes)
            return MUST(String::formatted("firefox-private-{}", *session_key));
        return MUST(String::formatted("firefox-container-{}", *session_key));
    }
    return is_private == IsPrivate::Yes ? MUST(String::from_utf8(PRIVATE_COOKIE_STORE_ID)) : MUST(String::from_utf8(DEFAULT_COOKIE_STORE_ID));
}

String cookie_store_id(BrowsingSession const& session)
{
    return cookie_store_id(session.is_private(), session.storage_key());
}

static StringView same_site_name(HTTP::Cookie::SameSite same_site)
{
    switch (same_site) {
    case HTTP::Cookie::SameSite::None:
        return "no_restriction"sv;
    case HTTP::Cookie::SameSite::Lax:
        return "lax"sv;
    case HTTP::Cookie::SameSite::Strict:
        return "strict"sv;
    case HTTP::Cookie::SameSite::Default:
        break;
    }
    return "unspecified"sv;
}

// The cookie of the jar of a session, as cookies.rs reads it, see JarCookie::from_json().
static JsonObject cookie_json(HTTP::Cookie::Cookie const& cookie, IsPrivate is_private, StringView store_id)
{
    JsonObject object;
    object.set("private"sv, is_private == IsPrivate::Yes);
    object.set("storeId"sv, MUST(String::from_utf8(store_id)));
    object.set("name"sv, cookie.name);
    object.set("value"sv, cookie.value);
    object.set("domain"sv, cookie.domain);
    object.set("hostOnly"sv, cookie.host_only);
    object.set("path"sv, cookie.path);
    object.set("secure"sv, cookie.secure);
    object.set("httpOnly"sv, cookie.http_only);
    object.set("sameSite"sv, same_site_name(cookie.same_site));
    if (cookie.persistent)
        object.set("expiry"sv, cookie.expiry_time.milliseconds_since_epoch());
    object.set("creation"sv, cookie.creation_time.milliseconds_since_epoch());
    object.set("partitionKey"sv, cookie.partition_key.to_utf8());
    return object;
}

// The cookies of the jar that the call may find, as cookies.rs reads them, which picks from them: for details with a
// URL, those that the host of the URL may get; else for details with a domain, those of the domain and its subdomains;
// and of those, the ones with the name of the details, if they have one. set() and getAllCookieStores() find none.
static void append_candidate_cookies(JsonArray& cookies, CookieJar& jar, IsPrivate is_private, StringView store_id, StringView function_name, StringView arguments_json)
{
    if (!function_name.is_one_of("get"sv, "getAll"sv, "remove"sv))
        return;
    auto arguments = JsonValue::from_string(arguments_json);
    if (arguments.is_error() || !arguments.value().is_array() || arguments.value().as_array().is_empty() || !arguments.value().as_array().at(0).is_object())
        return;
    auto const& details = arguments.value().as_array().at(0).as_object();
    Optional<ByteString> host;
    Optional<ByteString> domain;
    if (auto url_string = details.get_string("url"sv); url_string.has_value()) {
        auto url = URL::Parser::basic_parse(*url_string);
        if (!url.has_value() || !url->host().has_value())
            return;
        host = url->serialized_host().to_byte_string().to_lowercase();
    } else if (auto domain_string = details.get_string("domain"sv); domain_string.has_value()) {
        auto lowercase = domain_string->to_byte_string().to_lowercase();
        domain = lowercase.starts_with('.') ? lowercase.substring(1) : lowercase;
    }
    auto name = details.get_string("name"sv);
    // NB: A domain and its subdomains, in either direction.
    auto is_same_or_subdomain = [](StringView subdomain, StringView domain) {
        return subdomain == domain || (subdomain.ends_with(domain) && subdomain.length() > domain.length() && subdomain[subdomain.length() - domain.length() - 1] == '.');
    };
    for (auto const& cookie : jar.get_all_cookies()) {
        if (name.has_value() && cookie.name != *name)
            continue;
        if (host.has_value() && !is_same_or_subdomain(*host, cookie.domain))
            continue;
        if (domain.has_value() && !is_same_or_subdomain(cookie.domain, *domain))
            continue;
        cookies.must_append(cookie_json(cookie, is_private, store_id));
    }
}

// Sets the cookie that cookies.rs describes, see CookieToSet::to_json(), as a Set-Cookie header of a response from its
// URL would, so that the jar refuses what such a header could not set.
static Optional<HTTP::Cookie::Cookie> set_cookie(CookieJar& jar, StringView json)
{
    auto parsed = JsonValue::from_string(json);
    if (parsed.is_error() || !parsed.value().is_object())
        return {};
    auto const& object = parsed.value().as_object();
    auto url = URL::Parser::basic_parse(object.get_string("url"sv).value_or({}));
    if (!url.has_value())
        return {};
    HTTP::Cookie::ParsedCookie cookie;
    cookie.name = object.get_string("name"sv).value_or({});
    cookie.value = object.get_string("value"sv).value_or({});
    if (auto domain = object.get_string("domain"sv); domain.has_value())
        cookie.domain = *domain;
    if (auto path = object.get_string("path"sv); path.has_value())
        cookie.path = *path;
    cookie.secure_attribute_present = object.get_bool("secure"sv).value_or(false);
    cookie.http_only_attribute_present = object.get_bool("httpOnly"sv).value_or(false);
    if (auto same_site = object.get_string("sameSite"sv); same_site.has_value())
        cookie.same_site_attribute = HTTP::Cookie::same_site_from_string(*same_site);
    if (auto expiry = object.get_double_with_precision_loss("expiry"sv); expiry.has_value())
        cookie.expiry_time_from_max_age_attribute = UnixDateTime::from_milliseconds_since_epoch(static_cast<i64>(*expiry));
    Optional<HTTP::Cookie::PartitionContext> partition_context;
    if (auto site = object.get_string("partitionSite"sv); site.has_value())
        partition_context = HTTP::Cookie::PartitionContext { .top_level_site = Utf16String::from_utf8(*site), .has_cross_site_ancestor = true };
    return jar.set_cookie_and_return_it(*url, cookie, HTTP::Cookie::Source::Http, partition_context, HTTP::Cookie::SameSiteContext::same_site());
}

// Removes the cookie that cookies.rs names, see JarCookie::from_json().
static void remove_cookie(CookieJar& jar, StringView json)
{
    auto parsed = JsonValue::from_string(json);
    if (parsed.is_error() || !parsed.value().is_object())
        return;
    auto const& object = parsed.value().as_object();
    (void)jar.delete_cookie({
        .name = object.get_string("name"sv).value_or({}),
        .domain = object.get_string("domain"sv).value_or({}),
        .host_only = object.get_bool("hostOnly"sv).value_or(false),
        .path = object.get_string("path"sv).value_or({}),
        .partition_key = Utf16String::from_utf8(object.get_string("partitionKey"sv).value_or({})),
    });
}

void handle_request(WebContentPage& page, Extension const& extension, Web::HTML::CrossProcessId document_id, u64 request_id, StringView function_name, StringView arguments_json)
{
    auto respond = [&](ExtensionAPIAnswer answer) {
        if (answer.kind == ExtensionAPIAnswer::Kind::Result)
            page.async_deliver_extension_api_response(document_id, {}, request_id, {}, move(answer.value));
        else
            page.async_deliver_extension_api_response(document_id, {}, request_id, move(answer.value), {});
    };
    // NB: Private stores are open only to extensions allowed in private sessions.
    auto sessions = Application::active_browsing_sessions();
    auto tabs_by_store = ExtensionTabs::tab_ids_by_cookie_store();
    struct StoreEntry {
        String id;
        NonnullRefPtr<BrowsingSession> session;
    };
    Vector<StoreEntry> accessible_stores;
    for (auto& session : sessions) {
        if (session->is_private() == IsPrivate::Yes && !extension.may_run_in(IsPrivate::Yes))
            continue;
        if (!session->cookie_jar)
            continue;
        accessible_stores.append({ cookie_store_id(*session), session });
    }

    auto store_of = [&](StringView request_cookie_json) -> StoreEntry* {
        auto parsed = JsonValue::from_string(request_cookie_json);
        if (parsed.is_error() || !parsed.value().is_object())
            return nullptr;
        auto const& obj = parsed.value().as_object();
        auto store_id = obj.get_string("storeId"sv);
        if (!store_id.has_value() || store_id->is_empty()) {
            auto is_private = obj.get_bool("private"sv).value_or(false);
            store_id = is_private ? MUST(String::from_utf8(PRIVATE_COOKIE_STORE_ID)) : MUST(String::from_utf8(DEFAULT_COOKIE_STORE_ID));
        }
        for (auto& entry : accessible_stores) {
            if (entry.id == *store_id)
                return &entry;
        }
        return nullptr;
    };

    JsonArray candidates;
    JsonArray extra_stores;
    Vector<u64> default_tab_ids;
    Optional<Vector<u64>> singleton_private_tab_ids;
    for (auto const& entry : accessible_stores) {
        append_candidate_cookies(candidates, *entry.session->cookie_jar, entry.session->is_private(), entry.id, function_name, arguments_json);
        auto tabs = tabs_by_store.get(entry.id).copy().value_or({});
        if (entry.id == DEFAULT_COOKIE_STORE_ID) {
            default_tab_ids = move(tabs);
        } else if (entry.id == PRIVATE_COOKIE_STORE_ID) {
            singleton_private_tab_ids = move(tabs);
        } else {
            JsonObject extra;
            extra.set("id"sv, entry.id);
            extra.set("incognito"sv, entry.session->is_private() == IsPrivate::Yes);
            JsonArray tab_array;
            for (auto tab_id : tabs)
                tab_array.must_append(tab_id);
            extra.set("tabIds"sv, move(tab_array));
            extra_stores.must_append(move(extra));
        }
    }

    Optional<ReadonlySpan<u64>> private_tab_span;
    if (singleton_private_tab_ids.has_value())
        private_tab_span = singleton_private_tab_ids->span();
    auto caller_store_id = cookie_store_id(page.client().session());
    auto answer = extension.handle_cookies_request(function_name, arguments_json, candidates.serialized(), default_tab_ids.span(), private_tab_span, extra_stores.serialized(), caller_store_id, page.client().is_private());
    switch (answer.kind) {
    case ExtensionCookiesAnswer::Kind::Result:
        respond({ ExtensionAPIAnswer::Kind::Result, move(answer.value) });
        break;
    case ExtensionCookiesAnswer::Kind::Error:
        respond({ ExtensionAPIAnswer::Kind::Error, move(answer.value) });
        break;
    case ExtensionCookiesAnswer::Kind::Set: {
        auto* target = store_of(answer.cookie_json);
        auto stored = target ? set_cookie(*target->session->cookie_jar, answer.cookie_json) : Optional<HTTP::Cookie::Cookie> {};
        respond(extension.cookies_set_result(answer.cookie_json, (target && stored.has_value()) ? cookie_json(*stored, target->session->is_private(), target->id).serialized() : String {}));
        break;
    }
    case ExtensionCookiesAnswer::Kind::Remove:
        if (auto* target = store_of(answer.cookie_json))
            remove_cookie(*target->session->cookie_jar, answer.cookie_json);
        respond({ ExtensionAPIAnswer::Kind::Result, move(answer.value) });
        break;
    }
}

void cookie_did_change(HTTP::Cookie::Cookie const& cookie, CookieChange change, IsPrivate is_private, Optional<StringView> store_id)
{
    Optional<String> json;
    auto effective_store_id = store_id.value_or(is_private == IsPrivate::Yes ? PRIVATE_COOKIE_STORE_ID : DEFAULT_COOKIE_STORE_ID);
    auto cause = [&] {
        switch (change.cause) {
        case CookieChange::Cause::Overwrite:
            return "overwrite"sv;
        case CookieChange::Cause::Expired:
            return "expired"sv;
        case CookieChange::Cause::ExpiredOverwrite:
            return "expired_overwrite"sv;
        case CookieChange::Cause::Explicit:
            break;
        }
        return "explicit"sv;
    }();
    for (auto const& extension : Application::extension_registry().extensions()) {
        if (!extension->is_loaded() || !extension->has_cookie_access())
            continue;
        if (!json.has_value())
            json = cookie_json(cookie, is_private, effective_store_id).serialized();
        auto arguments = extension->cookie_changed_event(*json, change.removed, cause);
        if (!arguments.has_value())
            continue;
        auto event_name = "cookies.onChanged"_string;
        WebContentPage::for_each_extension_document(*extension, [&](WebContentPage& page, Web::HTML::CrossProcessId document_id) { page.async_deliver_extension_event(document_id, {}, 0, event_name, *arguments); }, WebContentPage::IncludeDocumentsToCommit::Yes);
    }
}

}
