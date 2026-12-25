/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <AK/LexicalPath.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibTest/TestCase.h>
#include <LibWebView/Settings.h>

static ByteString settings_path(StringView suffix)
{
    return LexicalPath::join(Core::StandardPaths::tempfile_directory(), ByteString::formatted("test-blujay-defaults-{}-{}.json", suffix, Core::System::getpid())).string();
}

static void remove_if_exists(ByteString const& path)
{
    if (FileSystem::exists(path))
        MUST(FileSystem::remove(path, FileSystem::RecursionMode::Disallowed));
}

TEST_CASE(blujay_default_page_zoom_is_110_percent)
{
    auto path = settings_path("zoom-default"sv);
    remove_if_exists(path);

    auto settings = WebView::Settings::create(path);
    EXPECT_EQ(settings.content_settings().default_zoom_level_factor, 1.1);
    EXPECT_EQ(settings.zoom_for_host("example.com"sv), 1.1);
    EXPECT_EQ(settings.zoom_for_host(""sv), 1.1);

    // Setting a host override and returning to 110% clears the override.
    settings.set_zoom_for_host("example.com"_string, 1.25);
    EXPECT_EQ(settings.zoom_for_host("example.com"sv), 1.25);
    EXPECT_EQ(settings.content_settings().zoom_per_host.size(), 1u);

    settings.set_zoom_for_host("example.com"_string, 1.1);
    EXPECT_EQ(settings.zoom_for_host("example.com"sv), 1.1);
    EXPECT(settings.content_settings().zoom_per_host.is_empty());

    // Explicit saved defaultZoomLevelFactor overrides the 110% initial default.
    auto content = settings.content_settings();
    content.default_zoom_level_factor = 1.0;
    settings.set_content_settings(move(content));

    auto reloaded = WebView::Settings::create(path);
    EXPECT_EQ(reloaded.content_settings().default_zoom_level_factor, 1.0);
    EXPECT_EQ(reloaded.zoom_for_host("example.com"sv), 1.0);

    remove_if_exists(path);
}

TEST_CASE(blujay_unscaled_initial_default_zoom_preserves_per_host_and_explicit_default)
{
    auto path = settings_path("zoom-unscaled"sv);
    remove_if_exists(path);

    {
        auto file = MUST(Core::File::open(path, Core::File::OpenMode::Write));
        MUST(file->write_until_depleted(R"({"content":{"zoomPerHost":{"127.0.0.1":1.8}}})"sv.bytes()));
    }

    auto unscaled = WebView::Settings::create(path, {}, 1.0);
    EXPECT_EQ(unscaled.content_settings().default_zoom_level_factor, 1.0);
    EXPECT_EQ(unscaled.zoom_for_host("localhost"sv), 1.0);
    EXPECT_EQ(unscaled.zoom_for_host("127.0.0.1"sv), 1.8);

    {
        auto file = MUST(Core::File::open(path, Core::File::OpenMode::Write));
        MUST(file->write_until_depleted(R"({"content":{"defaultZoomLevelFactor":1.25}})"sv.bytes()));
    }

    auto explicit_default = WebView::Settings::create(path, {}, 1.0);
    EXPECT_EQ(explicit_default.content_settings().default_zoom_level_factor, 1.25);

    remove_if_exists(path);
}

TEST_CASE(blujay_complete_first_run_notifies_on_persist_for_in_memory_settings)
{
    auto settings = WebView::Settings::create_from_json(JsonObject {});
    EXPECT(!settings.first_run_complete());

    bool persisted_first_run = false;
    settings.on_persist = [&](JsonValue const& json) {
        persisted_first_run = json.as_object().get_bool("firstRunComplete"sv).value_or(false);
    };

    MUST(settings.complete_first_run());
    EXPECT(settings.first_run_complete());
    EXPECT(persisted_first_run);
}

TEST_CASE(blujay_onboarding_defaults_search_and_ad_blocking)
{
    auto path = settings_path("onboarding-defaults"sv);
    remove_if_exists(path);

    {
        auto settings = WebView::Settings::create(path);

        EXPECT(settings.search_engine_settings().engine.has_value());
        EXPECT_EQ(settings.search_engine_settings().engine->name, "DuckDuckGo"sv);
        EXPECT(settings.search_engine_settings().suggestions);

        EXPECT(settings.content_blocker_enabled());
        EXPECT(settings.filter_list_updates_enabled());
        EXPECT(settings.automatic_filter_list_updates_allowed());

        auto easy_list = settings.content_blocker_list("easyList"sv);
        auto easy_privacy = settings.content_blocker_list("easyPrivacy"sv);
        auto cookie_list = settings.content_blocker_list("easyListCookie"sv);
        EXPECT(easy_list.has_value() && easy_list->enabled);
        EXPECT(easy_privacy.has_value() && easy_privacy->enabled);
        EXPECT(cookie_list.has_value() && !cookie_list->enabled);

        // Explicitly disabling each default persists and reloads cleanly.
        settings.set_search_engine_settings({ {}, false });
        settings.set_content_blocker_enabled(false);
        settings.set_filter_list_updates_enabled(false);
        settings.set_content_blocker_list_enabled("easyList"sv, false);
        settings.set_content_blocker_list_enabled("easyPrivacy"sv, false);
    }

    auto reloaded = WebView::Settings::create(path);
    EXPECT(!reloaded.search_engine_settings().engine.has_value());
    EXPECT(!reloaded.search_engine_settings().suggestions);
    EXPECT(!reloaded.content_blocker_enabled());
    EXPECT(!reloaded.filter_list_updates_enabled());
    EXPECT(!reloaded.content_blocker_list("easyList"sv)->enabled);
    EXPECT(!reloaded.content_blocker_list("easyPrivacy"sv)->enabled);

    remove_if_exists(path);
}
