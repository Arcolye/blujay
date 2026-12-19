/*
 * Blujay: adapts Ladybird's autocomplete suggestions for the overlay's history and search sections.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <LibURL/URL.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/OmniboxEngagement.h>
#include <LibWebView/SearchEngine.h>

namespace Ladybird {

struct BlujayHistoryMatch {
    String title;
    String url;
    Optional<ByteBuffer> favicon_png;
    bool can_be_automatically_selected { false };
    bool is_internal_page { false };
};

struct BlujaySearchSuggestion {
    String query;
};

struct BlujayAutocompletePartition {
    Vector<BlujayHistoryMatch> history;
    Vector<BlujaySearchSuggestion> search_suggestions;
};

BlujayAutocompletePartition partition_blujay_autocomplete_suggestions(
    StringView typed_query,
    ReadonlySpan<WebView::AutocompleteSuggestion> suggestions,
    bool include_search_suggestions);

Optional<URL::URL> url_for_blujay_search_suggestion(
    StringView query,
    Optional<WebView::SearchEngine> const& search_engine);

// Whether typed input looks like an address (e.g. "x.com", "https://...", "localhost:3000", "about:settings")
// rather than a filter/search query. Ignores relative local files in the working directory.
bool should_prioritize_blujay_literal_url(StringView typed_input);

enum class BlujayMatchKind : u8 {
    DeskTab,
    DeskFolder,
    ShelfBookmark,
    ShelfFolder,
};

struct BlujayMatchCandidate {
    BlujayMatchKind kind;
    StringView title;
    StringView url {};
    StringView folder_path {};
};

// Scores how strongly a Desk or Shelf row matches the filter query. Returns empty if any query word does not match.
Optional<i32> score_blujay_filter_match(StringView query, BlujayMatchCandidate const& candidate);

enum class BlujayPickKind : u8 {
    Go,
    OpenTab,
    Bookmark,
    History,
    SearchSuggestion,
};

Optional<WebView::OmniboxEngagement> make_blujay_overlay_engagement(
    StringView typed_input,
    BlujayPickKind pick_kind,
    StringView destination);

}
