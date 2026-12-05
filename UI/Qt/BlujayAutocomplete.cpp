/*
 * Blujay: adapts Ladybird's autocomplete suggestions for the overlay's history and search sections.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibURL/Parser.h>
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
        case WebView::AutocompleteSuggestionSource::RemoteURL: {
            if (suggestion.source == WebView::AutocompleteSuggestionSource::RemoteURL && !include_search_suggestions)
                continue;

            Optional<URL::URL> url;
            if (suggestion.source == WebView::AutocompleteSuggestionSource::History)
                url = URL::Parser::basic_parse(suggestion.text);
            else
                // NB: Adaptive and remote URL suggestions can hold addresses without a scheme, such as "github.com".
                url = WebView::sanitize_url(suggestion.text);

            if (!url.has_value())
                continue;

            auto serialized = url->serialize();
            if (any_of(partition.history, [&](auto const& row) { return row.url == serialized; }))
                continue;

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
        case WebView::AutocompleteSuggestionSource::WebUI:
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
