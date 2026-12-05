/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayAutocomplete.h>

using Ladybird::partition_blujay_autocomplete_suggestions;
using Ladybird::url_for_blujay_search_suggestion;
using WebView::AutocompleteSuggestion;
using WebView::AutocompleteSuggestionSource;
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
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::History, "https://github.com/"_string, "GitHub"_string));
    suggestions.append(make_suggestion(AutocompleteSuggestionSource::Adaptive, "github.com"_string, "GitHub"_string));

    auto partition = partition_blujay_autocomplete_suggestions("git"sv, suggestions, true);
    EXPECT_EQ(partition.history.size(), 1uz);
    EXPECT_EQ(partition.history[0].url, "https://github.com/"sv);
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
