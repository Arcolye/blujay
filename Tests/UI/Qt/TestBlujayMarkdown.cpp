/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayMarkdown.h>

using Ladybird::BlujayMarkdownNode;
using Ladybird::BlujayMarkdownSection;
using Ladybird::count_blujay_markdown_links;
using Ladybird::export_blujay_markdown;
using Ladybird::export_blujay_markdown_nodes;

static BlujayMarkdownNode make_link(String title, String url, Vector<BlujayMarkdownNode> children = {})
{
    return {
        .title = move(title),
        .url = move(url),
        .children = move(children),
    };
}

static BlujayMarkdownNode make_folder(String title, Vector<BlujayMarkdownNode> children)
{
    return {
        .title = move(title),
        .url = {},
        .children = move(children),
    };
}

TEST_CASE(blujay_markdown_export_renders_nested_tabs_and_folders)
{
    Vector<BlujayMarkdownNode> nested_children;
    nested_children.append(make_link("Child Reference"_string, "https://example.com/child"_string));

    Vector<BlujayMarkdownNode> research_tabs;
    research_tabs.append(make_link("Paper A"_string, "https://arxiv.org/abs/1"_string));
    research_tabs.append(make_link("Paper B"_string, "https://arxiv.org/abs/2"_string));

    Vector<BlujayMarkdownNode> desk_items;
    desk_items.append(make_link("Loose Tab"_string, "https://example.com/"_string, move(nested_children)));
    desk_items.append(make_folder("Research"_string, move(research_tabs)));

    Vector<BlujayMarkdownNode> subfolder_items;
    subfolder_items.append(make_link("Nested Link"_string, "https://example.org/nested"_string));

    Vector<BlujayMarkdownNode> reading_list;
    reading_list.append(make_link("Book"_string, "https://example.org/book"_string));
    reading_list.append(make_folder("Subfolder"_string, move(subfolder_items)));

    Vector<BlujayMarkdownNode> shelf_items;
    shelf_items.append(make_link("Mail"_string, "https://mail.example.com/"_string));
    shelf_items.append(make_folder("Reading List"_string, move(reading_list)));

    Vector<BlujayMarkdownSection> sections;
    sections.append({ .heading = "Desk"_string, .items = move(desk_items) });
    sections.append({ .heading = "Shelf"_string, .items = move(shelf_items) });

    EXPECT_EQ(count_blujay_markdown_links(sections), 7uz);

    auto markdown = export_blujay_markdown(sections);
    auto expected =
        "## Desk\n\n"
        "- [Loose Tab](https://example.com/)\n"
        "  - [Child Reference](https://example.com/child)\n\n"
        "### Research\n\n"
        "- [Paper A](https://arxiv.org/abs/1)\n"
        "- [Paper B](https://arxiv.org/abs/2)\n\n"
        "## Shelf\n\n"
        "- [Mail](https://mail.example.com/)\n\n"
        "### Reading List\n\n"
        "- [Book](https://example.org/book)\n"
        "- **Subfolder**\n"
        "  - [Nested Link](https://example.org/nested)\n"sv;

    EXPECT_EQ(markdown, expected);
}

TEST_CASE(blujay_markdown_export_escapes_special_titles_and_parenthesized_urls)
{
    Vector<BlujayMarkdownNode> nodes;
    nodes.append(make_link("Rust [2026]\nEdition"_string, "https://en.wikipedia.org/wiki/Rust_(programming_language)"_string));
    nodes.append(make_link(String {}, "https://bare.example.com/"_string));

    auto markdown = export_blujay_markdown_nodes(nodes);
    auto expected =
        "- [Rust \\[2026\\] Edition](<https://en.wikipedia.org/wiki/Rust_(programming_language)>)\n"
        "- https://bare.example.com/\n"sv;

    EXPECT_EQ(markdown, expected);
}

TEST_CASE(blujay_markdown_export_skips_blank_tabs_and_empty_folders_while_promoting_children)
{
    Vector<BlujayMarkdownNode> children_under_blank;
    children_under_blank.append(make_link("Real Child"_string, "https://example.com/real"_string));

    Vector<BlujayMarkdownNode> nodes;
    nodes.append(make_link("New Tab"_string, "about:newtab"_string, move(children_under_blank)));
    nodes.append(make_folder("Empty Folder"_string, {}));
    nodes.append(make_folder("Blank Only Folder"_string, { make_link("Blank"_string, "about:blank"_string) }));

    EXPECT_EQ(count_blujay_markdown_links(nodes), 1uz);
    auto markdown = export_blujay_markdown_nodes(nodes, "Desk"sv);
    auto expected =
        "## Desk\n\n"
        "- [Real Child](https://example.com/real)\n"sv;
    EXPECT_EQ(markdown, expected);
}

TEST_CASE(blujay_markdown_export_single_tab_is_inline_link)
{
    Vector<BlujayMarkdownNode> single_tab;
    single_tab.append(make_link("Rust Book"_string, "https://doc.rust-lang.org/book/"_string));
    EXPECT_EQ(export_blujay_markdown_nodes(single_tab), "[Rust Book](https://doc.rust-lang.org/book/)"sv);

    // Even if a single tab had a blank child that gets pruned, it still exports as a clean inline link.
    Vector<BlujayMarkdownNode> single_with_blank_child;
    single_with_blank_child.append(make_link("Ladybird"_string, "https://ladybird.org/"_string, { make_link("New Tab"_string, "about:newtab"_string) }));
    EXPECT_EQ(export_blujay_markdown_nodes(single_with_blank_child), "[Ladybird](https://ladybird.org/)"sv);

    // A single untitled tab exports as a bare URL without a bullet or trailing newline.
    Vector<BlujayMarkdownNode> untitled_tab;
    untitled_tab.append(make_link(String {}, "https://example.com/"_string));
    EXPECT_EQ(export_blujay_markdown_nodes(untitled_tab), "https://example.com/"sv);

    // A single tab with a real child still exports as a nested list.
    Vector<BlujayMarkdownNode> tab_with_child;
    tab_with_child.append(make_link("Parent"_string, "https://example.com/"_string, { make_link("Child"_string, "https://example.com/child"_string) }));
    EXPECT_EQ(export_blujay_markdown_nodes(tab_with_child),
        "- [Parent](https://example.com/)\n"
        "  - [Child](https://example.com/child)\n"sv);
}
