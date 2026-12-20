/*
 * Blujay: Netscape bookmarks.html import and export for the Shelf.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Time.h>
#include <AK/Vector.h>

namespace Ladybird {

struct BlujayBookmarkHtmlNode {
    bool is_folder { false };
    Optional<String> title;
    Optional<String> url;
    // Raw base64-encoded PNG payload (without the "data:image/png;base64," prefix).
    Optional<String> favicon_base64_png;
    Optional<UnixDateTime> date_added;
    Optional<UnixDateTime> last_modified;
    Vector<BlujayBookmarkHtmlNode> children;
};

// Parses a Netscape Bookmark HTML document (as exported by Chrome, Firefox, Safari, Edge, and Ladybird)
// into a nested hierarchy of folders and bookmarks.
Vector<BlujayBookmarkHtmlNode> parse_blujay_bookmarks_html(StringView html);

// Serializes a hierarchy of folders and bookmarks into a Netscape Bookmark HTML document.
String export_blujay_bookmarks_html(ReadonlySpan<BlujayBookmarkHtmlNode> items);

// Counts total bookmark link nodes across the tree.
size_t count_blujay_bookmarks_html_links(ReadonlySpan<BlujayBookmarkHtmlNode> items);

// Returns true if the given text appears to be a Netscape bookmarks.html document.
bool looks_like_blujay_bookmarks_html(StringView text);

}
