/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayAutocomplete.h>

using Ladybird::BlujayMatchCandidate;
using Ladybird::BlujayMatchKind;
using Ladybird::BlujayPickKind;
using Ladybird::make_blujay_overlay_engagement;
using Ladybird::partition_blujay_autocomplete_suggestions;
using Ladybird::score_blujay_filter_match;
using Ladybird::should_prioritize_blujay_literal_url;
using Ladybird::url_for_blujay_search_suggestion;
using WebView::AutocompleteSuggestion;
using WebView::AutocompleteSuggestionSource;
using WebView::OmniboxDestinationKind;
using WebView::SearchEngine;

static AutocompleteSuggestion make_suggestion(
    AutocompleteSuggestionSource source,
    String text,
    Optional<String> title = {},
    bool is_verbatim = false)
{
    AutocompleteSuggestion suggestion;
    suggestion.source = source;
    suggestion.text = move(text);
    suggestion.title = move(title);
    suggestion.is_verbatim = is_verbatim;
    return suggestion;
}

TEST_CASE(blujay_autocomplete_partitions_history_and_search_suggestions)
{
    Vector<AutocompleteSuggestion> suggestions;
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Search, "rust"_string, {}, true));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::History, "https://doc.rust-lang.org/book/"_string, "The Rust Programming Language"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Adaptive, "rust-lang.org"_string, "Rust"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Search, "rust borrow checker"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Search, "RUST"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Search, "rust borrow checker"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::RemoteURL, "crates.io"_string));

    auto partition = partition_blujay_autocomplete_suggestions("rust"sv, suggestions, true);
    EXPECT_EQ(partition.history.size(), 3uz);
    EXPECT_EQ(partition.history[0].url, "https://doc.rust-lang.org/book/"sv);
    EXPECT_EQ(partition.history[0].title, "The Rust Programming Language"sv);
    EXPECT_EQ(partition.history[1].url, "https://rust-lang.org/"sv);
    EXPECT_EQ(partition.history[2].url, "https://crates.io/"sv);

    // Verbatim and exact-duplicate search suggestions are filtered out; distinct ones are kept.
    EXPECT_EQ(partition.search_suggestions.size(), 1uz);
    EXPECT_EQ(partition.search_suggestions[0].query, "rust borrow checker"sv);
}

TEST_CASE(blujay_autocomplete_omits_remote_suggestions_in_local_search_mode)
{
    Vector<AutocompleteSuggestion> suggestions;
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::History, "https://example.com/"_string, "Example"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::RemoteURL, "example.org"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Search, "example search"_string));

    auto partition = partition_blujay_autocomplete_suggestions("exam"sv, suggestions, false);
    EXPECT_EQ(partition.history.size(), 1uz);
    EXPECT_EQ(partition.history[0].url, "https://example.com/"sv);
    EXPECT(partition.search_suggestions.is_empty());
}

TEST_CASE(blujay_autocomplete_deduplicates_normalized_history_urls)
{
    Vector<AutocompleteSuggestion> suggestions;
    auto history_suggestion = make_suggestion(AutocompleteSuggestionSource::History, "https://github.com/"_string, "GitHub"_string);
    history_suggestion.can_be_automatically_selected = false;
    auto adaptive_suggestion = make_suggestion(AutocompleteSuggestionSource::Adaptive, "github.com"_string, "GitHub"_string);
    adaptive_suggestion.can_be_automatically_selected = true;
    auto webui_suggestion = make_suggestion(AutocompleteSuggestionSource::WebUI, "about:extensions"_string, "Extensions"_string);
    webui_suggestion.can_be_automatically_selected = true;

    suggestions.append(move(history_suggestion));
    suggestions.append(move(adaptive_suggestion));
    suggestions.append(move(webui_suggestion));

    auto partition = partition_blujay_autocomplete_suggestions("git"sv, suggestions, true);
    EXPECT_EQ(partition.history.size(), 2uz);
    EXPECT_EQ(partition.history[0].url, "https://github.com/"sv);
    EXPECT(partition.history[0].can_be_automatically_selected);
    EXPECT(!partition.history[0].is_internal_page);
    EXPECT_EQ(partition.history[1].url, "about:extensions"sv);
    EXPECT_EQ(partition.history[1].title, "Extensions"sv);
    EXPECT(partition.history[1].can_be_automatically_selected);
    EXPECT(partition.history[1].is_internal_page);
}

TEST_CASE(blujay_search_suggestion_url_formats_query_with_engine)
{
    SearchEngine engine {
        .name = "Kagi"_string,
        .query_url = "https://kagi.com/search?q=%s"_string,
    };

    auto url = url_for_blujay_search_suggestion("  ladybird browser  "sv, engine);
    EXPECT(url.has_value());
    EXPECT_EQ(url->serialize(), "https://kagi.com/search?q=ladybird%20browser"sv);

    EXPECT(!url_for_blujay_search_suggestion("   "sv, engine).has_value());
    EXPECT(!url_for_blujay_search_suggestion("ladybird"sv, Optional<SearchEngine> {}).has_value());
}

TEST_CASE(blujay_overlay_engagement_maps_picks_to_omnibox_engagements)
{
    auto history_pick = make_blujay_overlay_engagement("gh"sv, BlujayPickKind::History, "https://github.com/"sv);
    EXPECT(history_pick.has_value());
    EXPECT_EQ(history_pick->input, "gh"sv);
    EXPECT_EQ(history_pick->destination_kind, OmniboxDestinationKind::URL);
    EXPECT_EQ(history_pick->destination, "https://github.com/"sv);
    EXPECT(history_pick->was_explicit);

    auto bookmark_pick = make_blujay_overlay_engagement("docs"sv, BlujayPickKind::Bookmark, "https://doc.rust-lang.org/"sv);
    EXPECT(bookmark_pick.has_value());
    EXPECT_EQ(bookmark_pick->destination_kind, OmniboxDestinationKind::URL);
    EXPECT(bookmark_pick->was_explicit);

    auto tab_pick = make_blujay_overlay_engagement("mail"sv, BlujayPickKind::OpenTab, "https://mail.example.com/"sv);
    EXPECT(tab_pick.has_value());
    EXPECT_EQ(tab_pick->destination_kind, OmniboxDestinationKind::URL);
    EXPECT(tab_pick->was_explicit);

    // Blank / newtab pages should not pollute engagement history.
    EXPECT(!make_blujay_overlay_engagement("new"sv, BlujayPickKind::OpenTab, "about:newtab"sv).has_value());
    EXPECT(!make_blujay_overlay_engagement("blank"sv, BlujayPickKind::OpenTab, "about:blank"sv).has_value());

    auto search_pick = make_blujay_overlay_engagement("rust"sv, BlujayPickKind::SearchSuggestion, "rust borrow checker"sv);
    EXPECT(search_pick.has_value());
    EXPECT_EQ(search_pick->destination_kind, OmniboxDestinationKind::Search);
    EXPECT_EQ(search_pick->destination, "rust borrow checker"sv);
    EXPECT(search_pick->was_explicit);

    auto go_url_pick = make_blujay_overlay_engagement("github.com"sv, BlujayPickKind::Go, "github.com"sv);
    EXPECT(go_url_pick.has_value());
    EXPECT_EQ(go_url_pick->destination_kind, OmniboxDestinationKind::URL);
    EXPECT(!go_url_pick->was_explicit);

    auto go_search_pick = make_blujay_overlay_engagement("how to cook rice"sv, BlujayPickKind::Go, "how to cook rice"sv);
    EXPECT(go_search_pick.has_value());
    EXPECT_EQ(go_search_pick->destination_kind, OmniboxDestinationKind::Search);
    EXPECT(!go_search_pick->was_explicit);

    EXPECT(!make_blujay_overlay_engagement("   "sv, BlujayPickKind::History, "https://github.com/"sv).has_value());
    EXPECT(!make_blujay_overlay_engagement("gh"sv, BlujayPickKind::History, "   "sv).has_value());
}

TEST_CASE(blujay_literal_url_detection_distinguishes_queries_from_addresses)
{
    EXPECT(!should_prioritize_blujay_literal_url(""sv));
    EXPECT(!should_prioritize_blujay_literal_url("   "sv));
    EXPECT(!should_prioritize_blujay_literal_url("x"sv));
    EXPECT(!should_prioritize_blujay_literal_url("flux"sv));
    EXPECT(!should_prioritize_blujay_literal_url("flux sleep mattress"sv));
    EXPECT(!should_prioritize_blujay_literal_url("hacker n"sv));
    EXPECT(!should_prioritize_blujay_literal_url("home"sv));
    EXPECT(!should_prioritize_blujay_literal_url("CMakeLists.txt"sv));

    EXPECT(should_prioritize_blujay_literal_url("x.com"sv));
    EXPECT(should_prioritize_blujay_literal_url("https://x.com/home"sv));
    EXPECT(should_prioritize_blujay_literal_url("github.com/LadybirdBrowser/ladybird"sv));
    EXPECT(should_prioritize_blujay_literal_url("localhost:3000"sv));
    EXPECT(should_prioritize_blujay_literal_url("127.0.0.1"sv));
    EXPECT(should_prioritize_blujay_literal_url("about:settings"sv));
    EXPECT(should_prioritize_blujay_literal_url("/"sv));
}

TEST_CASE(blujay_filter_match_scoring_prefers_strong_matches_across_desk_and_shelf)
{
    // Exact host stem on Shelf ("x.com") beats substring match on Desk ("Flux Sleep").
    auto shelf_x = score_blujay_filter_match("x"sv, {
        .kind = BlujayMatchKind::ShelfBookmark,
        .title = "X"sv,
        .url = "https://x.com/"sv,
    });
    auto desk_flux = score_blujay_filter_match("x"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Flux Sleep Water Cooled Mattress Pad | Shop Now"sv,
        .url = "https://fluxsleep.com/products/pad"sv,
    });
    EXPECT(shelf_x.has_value());
    EXPECT(desk_flux.has_value());
    EXPECT(*shelf_x > *desk_flux);

    // Typing "flux" strongly matches Flux Sleep on the Desk.
    auto desk_flux_prefix = score_blujay_filter_match("flux"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Flux Sleep Water Cooled Mattress Pad | Shop Now"sv,
        .url = "https://fluxsleep.com/products/pad"sv,
    });
    auto shelf_other_flux = score_blujay_filter_match("flux"sv, {
        .kind = BlujayMatchKind::ShelfBookmark,
        .title = "InfluxDB Docs"sv,
        .url = "https://docs.influxdata.com/"sv,
    });
    EXPECT(desk_flux_prefix.has_value());
    EXPECT(shelf_other_flux.has_value());
    EXPECT(*desk_flux_prefix > *shelf_other_flux);

    // Live Desk tab beats identical Shelf bookmark on tie.
    auto desk_x = score_blujay_filter_match("x"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Home / X"sv,
        .url = "https://x.com/home"sv,
    });
    EXPECT(desk_x.has_value());
    EXPECT(*desk_x > *shelf_x);

    // Multi-word matching requires every word to match somewhere.
    auto multi_match = score_blujay_filter_match("flux mattress"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Flux Sleep Water Cooled Mattress Pad | Shop Now"sv,
        .url = "https://fluxsleep.com/products/pad"sv,
    });
    auto multi_miss = score_blujay_filter_match("flux review"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Flux Sleep Water Cooled Mattress Pad | Shop Now"sv,
        .url = "https://fluxsleep.com/products/pad"sv,
    });
    EXPECT(multi_match.has_value());
    EXPECT(!multi_miss.has_value());

    // An exact folder match beats a weak substring tab match, while a tab beats a folder at the same tier.
    auto exact_folder = score_blujay_filter_match("work"sv, {
        .kind = BlujayMatchKind::DeskFolder,
        .title = "Work"sv,
    });
    auto substring_tab = score_blujay_filter_match("work"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Network Diagnostics"sv,
        .url = "https://example.com/net"sv,
    });
    auto prefix_tab = score_blujay_filter_match("wor"sv, {
        .kind = BlujayMatchKind::DeskTab,
        .title = "Workday"sv,
        .url = "https://workday.com/"sv,
    });
    auto prefix_folder = score_blujay_filter_match("wor"sv, {
        .kind = BlujayMatchKind::DeskFolder,
        .title = "Work"sv,
    });
    EXPECT(exact_folder.has_value());
    EXPECT(substring_tab.has_value());
    EXPECT(*exact_folder > *substring_tab);
    EXPECT(prefix_tab.has_value());
    EXPECT(prefix_folder.has_value());
    EXPECT(*prefix_tab > *prefix_folder);
}
