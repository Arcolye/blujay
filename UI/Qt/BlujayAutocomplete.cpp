/*
 * Blujay: adapts Ladybird's autocomplete suggestions for the overlay's history and search sections.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <LibURL/Parser.h>
#include <LibURL/PublicSuffixData.h>
#include <LibWebView/URL.h>
#include <UI/Qt/BlujayAutocomplete.h>

namespace Ladybird {

BlujayAutocompletePartition partition_blujay_autocomplete_suggestions(
    StringView typed_query,
    ReadonlySpan<WebView::AutocompleteSuggestion> suggestions,
    bool include_search_suggestions)
{
    BlujayAutocompletePartition partition;
    auto trimmed_typed = typed_query.trim_whitespace();

    for (auto const& suggestion : suggestions) {
        switch (suggestion.source) {
        case WebView::AutocompleteSuggestionSource::History:
        case WebView::AutocompleteSuggestionSource::Adaptive:
        case WebView::AutocompleteSuggestionSource::RemoteURL:
        case WebView::AutocompleteSuggestionSource::WebUI: {
            if (suggestion.source == WebView::AutocompleteSuggestionSource::RemoteURL && !include_search_suggestions)
                continue;

            bool is_internal_page = suggestion.source == WebView::AutocompleteSuggestionSource::WebUI;
            Optional<URL::URL> url;
            if (suggestion.source == WebView::AutocompleteSuggestionSource::History || is_internal_page)
                url = URL::Parser::basic_parse(suggestion.text);
            else
                // NB: Adaptive and remote URL suggestions can hold addresses without a scheme, such as "github.com".
                url = WebView::sanitize_url(suggestion.text);

            if (!url.has_value())
                continue;

            auto serialized = url->serialize();
            if (auto existing = partition.history.find_if([&](auto const& row) { return row.url == serialized; }); !existing.is_end()) {
                existing->can_be_automatically_selected = existing->can_be_automatically_selected || suggestion.can_be_automatically_selected;
                existing->is_internal_page = existing->is_internal_page || is_internal_page;
                continue;
            }

            auto title = suggestion.title.value_or(String {});
            Optional<ByteBuffer> favicon_copy;
            if (suggestion.favicon_png.has_value()) {
                if (auto copied = ByteBuffer::copy(suggestion.favicon_png->bytes()); !copied.is_error())
                    favicon_copy = copied.release_value();
            }
            partition.history.append({
                .title = move(title),
                .url = move(serialized),
                .favicon_png = move(favicon_copy),
                .can_be_automatically_selected = suggestion.can_be_automatically_selected,
                .is_internal_page = is_internal_page,
            });
            break;
        }
        case WebView::AutocompleteSuggestionSource::Search: {
            if (!include_search_suggestions || suggestion.is_verbatim)
                continue;

            auto trimmed_suggestion = suggestion.text.bytes_as_string_view().trim_whitespace();
            if (trimmed_suggestion.is_empty())
                continue;

            // Skip suggestions that merely repeat what is already in the top "Go to ..." row.
            if (!trimmed_typed.is_empty() && trimmed_suggestion.equals_ignoring_ascii_case(trimmed_typed))
                continue;

            if (any_of(partition.search_suggestions, [&](auto const& row) {
                    return row.query.bytes_as_string_view().equals_ignoring_ascii_case(trimmed_suggestion);
                })) {
                continue;
            }

            partition.search_suggestions.append({
                .query = MUST(String::from_utf8(trimmed_suggestion)),
            });
            break;
        }
        case WebView::AutocompleteSuggestionSource::LiteralURL:
        case WebView::AutocompleteSuggestionSource::Bookmark:
        case WebView::AutocompleteSuggestionSource::ChooseSearchEngine:
            break;
        }
    }

    return partition;
}

Optional<URL::URL> url_for_blujay_search_suggestion(
    StringView query,
    Optional<WebView::SearchEngine> const& search_engine)
{
    auto trimmed = query.trim_whitespace();
    if (trimmed.is_empty() || !search_engine.has_value())
        return {};
    return URL::Parser::basic_parse(search_engine->format_search_query_for_navigation(trimmed));
}

bool should_prioritize_blujay_literal_url(StringView typed_input)
{
    auto trimmed = typed_input.trim_whitespace();
    if (trimmed.is_empty())
        return false;
    return WebView::classify_user_input(trimmed).classification != WebView::UserInputClassification::Search;
}

static bool contains_word_start_ignoring_ascii_case(StringView haystack, StringView needle)
{
    if (needle.is_empty() || needle.length() > haystack.length())
        return false;

    auto last_start = haystack.length() - needle.length();
    for (size_t i = 0; i <= last_start; ++i) {
        if (i > 0 && is_ascii_alphanumeric(haystack[i - 1]))
            continue;
        if (haystack.substring_view(i, needle.length()).equals_ignoring_ascii_case(needle))
            return true;
    }
    return false;
}

Optional<i32> score_blujay_filter_match(StringView query, BlujayMatchCandidate const& candidate)
{
    auto trimmed_query = query.trim_whitespace();
    if (trimmed_query.is_empty())
        return {};

    auto trimmed_title = candidate.title.trim_whitespace();

    String host_storage;
    StringView display_host;
    StringView host_stem;
    StringView host_registrable_label;
    if (!candidate.url.is_empty()) {
        if (auto parsed_url = URL::Parser::basic_parse(candidate.url); parsed_url.has_value() && parsed_url->host().has_value() && parsed_url->host()->is_domain()) {
            host_storage = parsed_url->host()->get<String>();
            display_host = host_storage.bytes_as_string_view();
            if (display_host.starts_with("www."sv, CaseSensitivity::CaseInsensitive) && display_host.length() > 4)
                display_host = display_host.substring_view(4);

            auto public_suffix = URL::PublicSuffixData::find_matching_public_suffix(display_host, URL::PublicSuffixData::IncludeStarRule::No);
            if (public_suffix.has_value()) {
                auto suffix_length = public_suffix->byte_count();
                if (display_host.length() > suffix_length + 1 && display_host[display_host.length() - suffix_length - 1] == '.') {
                    host_stem = display_host.substring_view(0, display_host.length() - suffix_length - 1);
                    if (auto last_dot = host_stem.find_last('.'); last_dot.has_value() && *last_dot + 1 < host_stem.length())
                        host_registrable_label = host_stem.substring_view(*last_dot + 1);
                }
            }
        }
    }

    bool all_words_matched = true;
    bool all_words_start = true;
    bool any_word_start = false;
    bool any_in_title_or_host = false;

    trimmed_query.for_each_split_view(' ', SplitBehavior::Nothing, [&](StringView word) {
        if (!all_words_matched)
            return;

        bool in_title = !trimmed_title.is_empty() && trimmed_title.contains(word, CaseSensitivity::CaseInsensitive);
        bool in_host = !display_host.is_empty() && display_host.contains(word, CaseSensitivity::CaseInsensitive);
        bool in_url = !candidate.url.is_empty() && candidate.url.contains(word, CaseSensitivity::CaseInsensitive);
        bool in_folder_path = !candidate.folder_path.is_empty() && candidate.folder_path.contains(word, CaseSensitivity::CaseInsensitive);

        if (!in_title && !in_url && !in_folder_path) {
            all_words_matched = false;
            return;
        }

        bool word_start = contains_word_start_ignoring_ascii_case(trimmed_title, word)
            || contains_word_start_ignoring_ascii_case(display_host, word);
        if (!word_start)
            all_words_start = false;
        if (word_start)
            any_word_start = true;
        if (in_title || in_host)
            any_in_title_or_host = true;
    });

    if (!all_words_matched)
        return {};

    i32 base_score = 120;
    if (any_in_title_or_host)
        base_score = max(base_score, 180);
    if (any_word_start)
        base_score = max(base_score, 260);
    if (all_words_start)
        base_score = max(base_score, 360);
    if (!trimmed_title.is_empty() && trimmed_title.starts_with(trimmed_query, CaseSensitivity::CaseInsensitive))
        base_score = max(base_score, 440);
    if (!display_host.is_empty() && display_host.starts_with(trimmed_query, CaseSensitivity::CaseInsensitive))
        base_score = max(base_score, 480);
    if (!host_registrable_label.is_empty() && host_registrable_label.equals_ignoring_ascii_case(trimmed_query))
        base_score = max(base_score, 520);
    if (!trimmed_title.is_empty() && trimmed_title.equals_ignoring_ascii_case(trimmed_query))
        base_score = max(base_score, 560);
    if ((!display_host.is_empty() && display_host.equals_ignoring_ascii_case(trimmed_query))
        || (!host_stem.is_empty() && host_stem.equals_ignoring_ascii_case(trimmed_query))) {
        base_score = max(base_score, 600);
    }

    i32 kind_bonus = 0;
    switch (candidate.kind) {
    case BlujayMatchKind::DeskTab:
        kind_bonus = 20;
        break;
    case BlujayMatchKind::ShelfBookmark:
        kind_bonus = 15;
        break;
    case BlujayMatchKind::DeskFolder:
        kind_bonus = 5;
        break;
    case BlujayMatchKind::ShelfFolder:
        kind_bonus = 0;
        break;
    }

    return base_score + kind_bonus;
}

Optional<WebView::OmniboxEngagement> make_blujay_overlay_engagement(
    StringView typed_input,
    BlujayPickKind pick_kind,
    StringView destination)
{
    auto trimmed_input = typed_input.trim_whitespace();
    auto trimmed_destination = destination.trim_whitespace();
    if (trimmed_input.is_empty() || trimmed_destination.is_empty())
        return {};

    WebView::OmniboxDestinationKind destination_kind = WebView::OmniboxDestinationKind::URL;
    bool was_explicit = true;

    switch (pick_kind) {
    case BlujayPickKind::Go: {
        auto classification = WebView::classify_user_input(trimmed_destination).classification;
        destination_kind = classification == WebView::UserInputClassification::Search
            ? WebView::OmniboxDestinationKind::Search
            : WebView::OmniboxDestinationKind::URL;
        was_explicit = false;
        break;
    }
    case BlujayPickKind::SearchSuggestion:
        destination_kind = WebView::OmniboxDestinationKind::Search;
        was_explicit = true;
        break;
    case BlujayPickKind::OpenTab:
        if (trimmed_destination.equals_ignoring_ascii_case("about:blank"sv)
            || trimmed_destination.equals_ignoring_ascii_case("about:newtab"sv)) {
            return {};
        }
        destination_kind = WebView::OmniboxDestinationKind::URL;
        was_explicit = true;
        break;
    case BlujayPickKind::Bookmark:
    case BlujayPickKind::History:
        destination_kind = WebView::OmniboxDestinationKind::URL;
        was_explicit = true;
        break;
    }

    WebView::OmniboxEngagement engagement;
    engagement.input = MUST(String::from_utf8(trimmed_input));
    engagement.destination_kind = destination_kind;
    engagement.destination = MUST(String::from_utf8(trimmed_destination));
    engagement.was_explicit = was_explicit;
    return engagement;
}

}
