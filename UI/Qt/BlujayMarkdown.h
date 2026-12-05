/*
 * Blujay: export and import Desk and Shelf tabs and folders as Markdown.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Vector.h>

namespace Ladybird {

struct BlujayMarkdownNode {
    String title;
    // Empty for folders; set for tabs and bookmarks.
    Optional<String> url;
    Vector<BlujayMarkdownNode> children;

    bool is_folder() const { return !url.has_value(); }
};

struct BlujayMarkdownSection {
    // Optional top-level heading (e.g. "Desk" or "Shelf").
    String heading;
    Vector<BlujayMarkdownNode> items;
};

enum class BlujayMarkdownPasteAction : u8 {
    // Plain text or a single bare URL: let the URL bar paste normally.
    None,
    // A single standalone Markdown link (no folder, no children): paste its clean URL into the URL bar and remember its title.
    FillSingleUrl,
    // Multiple links, nested links, or a titled folder: add deferred tabs/folders to the Desk without closing the overlay.
    ImportToDesk,
};

struct BlujayMarkdownImportResult {
    Vector<BlujayMarkdownNode> items;
    BlujayMarkdownPasteAction paste_action { BlujayMarkdownPasteAction::None };
};

// Serializes one or more sections (e.g. Desk and Shelf) into clean, readable Markdown.
// Top-level folders inside a section render as subheadings; nested folders render as bold list items;
// tabs with forked children render as indented Markdown lists.
String export_blujay_markdown(ReadonlySpan<BlujayMarkdownSection> sections);

// Convenience helper for exporting a single list of nodes (optionally under a heading).
String export_blujay_markdown_nodes(ReadonlySpan<BlujayMarkdownNode> nodes, StringView heading = {});

// Parses pasted Markdown or plain text into Desk folders and nested tabs.
BlujayMarkdownImportResult parse_blujay_markdown_import(StringView text);

// Counts total link nodes across the given nodes or sections.
size_t count_blujay_markdown_links(ReadonlySpan<BlujayMarkdownNode> nodes);
size_t count_blujay_markdown_links(ReadonlySpan<BlujayMarkdownSection> sections);

}
