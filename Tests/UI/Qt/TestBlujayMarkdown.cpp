/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayMarkdown.h>

using Ladybird::BlujayMarkdownNode;
using Ladybird::BlujayMarkdownPasteAction;
using Ladybird::BlujayMarkdownSection;
using Ladybird::count_blujay_markdown_links;
using Ladybird::export_blujay_markdown;
using Ladybird::export_blujay_markdown_nodes;
using Ladybird::parse_blujay_markdown_import;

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

TEST_CASE(blujay_markdown_import_ignores_single_plain_url_and_plain_text)
{
    auto single_url = parse_blujay_markdown_import("https://example.com/page"sv);
    EXPECT_EQ(single_url.paste_action, BlujayMarkdownPasteAction::None);
    EXPECT_EQ(single_url.items.size(), 1uz);

    auto plain_query = parse_blujay_markdown_import("how to write markdown parsers"sv);
    EXPECT_EQ(plain_query.paste_action, BlujayMarkdownPasteAction::None);
    EXPECT(plain_query.items.is_empty());

    auto unsafe_links = parse_blujay_markdown_import("- [Bad](javascript:alert(1))\n- [Also bad](data:text/html,hi)"sv);
    EXPECT_EQ(unsafe_links.paste_action, BlujayMarkdownPasteAction::None);
    EXPECT(unsafe_links.items.is_empty());
}

TEST_CASE(blujay_markdown_import_distinguishes_single_markdown_link_from_bulk_import)
{
    auto single_md = parse_blujay_markdown_import("[Ladybird](https://ladybird.org)"sv);
    EXPECT_EQ(single_md.paste_action, BlujayMarkdownPasteAction::FillSingleUrl);
    EXPECT_EQ(single_md.items.size(), 1uz);
    EXPECT(!single_md.items[0].is_folder());
    EXPECT_EQ(single_md.items[0].title, "Ladybird"sv);
    EXPECT_EQ(*single_md.items[0].url, "https://ladybird.org/"sv);

    auto single_bullet_md = parse_blujay_markdown_import("- [Ladybird](https://ladybird.org)"sv);
    EXPECT_EQ(single_bullet_md.paste_action, BlujayMarkdownPasteAction::FillSingleUrl);
    EXPECT_EQ(single_bullet_md.items.size(), 1uz);
    EXPECT_EQ(single_bullet_md.items[0].title, "Ladybird"sv);

    // Even a single link inside a titled folder imports onto the Desk as a folder.
    auto single_in_folder = parse_blujay_markdown_import("## Research\n- [Paper](https://arxiv.org/abs/1)"sv);
    EXPECT_EQ(single_in_folder.paste_action, BlujayMarkdownPasteAction::ImportToDesk);
    EXPECT_EQ(single_in_folder.items.size(), 1uz);
    EXPECT(single_in_folder.items[0].is_folder());
    EXPECT_EQ(single_in_folder.items[0].title, "Research"sv);

    auto multi_bare = parse_blujay_markdown_import(
        "Check out https://example.com/a, and also (https://example.com/b).\n"
        "https://en.wikipedia.org/wiki/Rust_(programming_language)"sv);
    EXPECT_EQ(multi_bare.paste_action, BlujayMarkdownPasteAction::ImportToDesk);
    EXPECT_EQ(multi_bare.items.size(), 3uz);
    EXPECT_EQ(*multi_bare.items[0].url, "https://example.com/a"sv);
    EXPECT_EQ(*multi_bare.items[1].url, "https://example.com/b"sv);
    EXPECT_EQ(*multi_bare.items[2].url, "https://en.wikipedia.org/wiki/Rust_(programming_language)"sv);
}

TEST_CASE(blujay_markdown_import_preserves_hierarchy_folders_and_task_lists)
{
    auto input =
        "## Research\n"
        "- [ ] [Parent Article](https://example.com/parent)\n"
        "  - [x] [Child Note](https://example.com/child)\n"
        "    - [Grandchild](https://example.com/grandchild)\n"
        "  - [Sibling Child](https://example.com/sibling)\n"
        "\n"
        "## Empty Prose Heading\n"
        "- Just a note without a link\n"
        "\n"
        "## Reading\n"
        "1. [Book \\[1\\]](<https://en.wikipedia.org/wiki/Rust_(programming_language)>)\n"
        "2. **Subgroup**\n"
        "   - [Nested Link](https://example.org/nested)\n"sv;

    auto imported = parse_blujay_markdown_import(input);
    EXPECT_EQ(imported.paste_action, BlujayMarkdownPasteAction::ImportToDesk);
    EXPECT_EQ(imported.items.size(), 2uz);

    auto const& research = imported.items[0];
    EXPECT(research.is_folder());
    EXPECT_EQ(research.title, "Research"sv);
    EXPECT_EQ(research.children.size(), 1uz);
    EXPECT_EQ(research.children[0].title, "Parent Article"sv);
    EXPECT_EQ(research.children[0].children.size(), 2uz);
    EXPECT_EQ(research.children[0].children[0].title, "Child Note"sv);
    EXPECT_EQ(research.children[0].children[0].children.size(), 1uz);
    EXPECT_EQ(research.children[0].children[0].children[0].title, "Grandchild"sv);
    EXPECT_EQ(research.children[0].children[1].title, "Sibling Child"sv);

    auto const& reading = imported.items[1];
    EXPECT(reading.is_folder());
    EXPECT_EQ(reading.title, "Reading"sv);
    EXPECT_EQ(reading.children.size(), 2uz);
    EXPECT_EQ(reading.children[0].title, "Book [1]"sv);
    EXPECT_EQ(*reading.children[0].url, "https://en.wikipedia.org/wiki/Rust_(programming_language)"sv);
    EXPECT(reading.children[1].is_folder());
    EXPECT_EQ(reading.children[1].title, "Subgroup"sv);
    EXPECT_EQ(reading.children[1].children.size(), 1uz);
    EXPECT_EQ(*reading.children[1].children[0].url, "https://example.org/nested"sv);
}

TEST_CASE(blujay_markdown_export_and_import_round_trip)
{
    Vector<BlujayMarkdownNode> nested_children;
    nested_children.append(make_link("Child Reference"_string, "https://example.com/child"_string));

    Vector<BlujayMarkdownNode> research_tabs;
    research_tabs.append(make_link("Paper A"_string, "https://arxiv.org/abs/1"_string));
    research_tabs.append(make_link("Paper B"_string, "https://arxiv.org/abs/2"_string));

    Vector<BlujayMarkdownNode> desk_items;
    desk_items.append(make_link("Loose Tab"_string, "https://example.com/"_string, move(nested_children)));
    desk_items.append(make_folder("Research"_string, move(research_tabs)));

    Vector<BlujayMarkdownSection> sections;
    sections.append({ .heading = "Desk"_string, .items = move(desk_items) });

    auto exported = export_blujay_markdown(sections);
    auto imported = parse_blujay_markdown_import(exported);

    EXPECT_EQ(imported.paste_action, BlujayMarkdownPasteAction::ImportToDesk);
    EXPECT_EQ(imported.items.size(), 2uz);

    // Loose Desk tab stays top-level (not wrapped in a folder named "Desk") with its child intact.
    EXPECT(!imported.items[0].is_folder());
    EXPECT_EQ(imported.items[0].title, "Loose Tab"sv);
    EXPECT_EQ(*imported.items[0].url, "https://example.com/"sv);
    EXPECT_EQ(imported.items[0].children.size(), 1uz);
    EXPECT_EQ(imported.items[0].children[0].title, "Child Reference"sv);
    EXPECT_EQ(*imported.items[0].children[0].url, "https://example.com/child"sv);

    // Desk folder "Research" round-trips with its two peer tabs.
    EXPECT(imported.items[1].is_folder());
    EXPECT_EQ(imported.items[1].title, "Research"sv);
    EXPECT_EQ(imported.items[1].children.size(), 2uz);
    EXPECT_EQ(imported.items[1].children[0].title, "Paper A"sv);
    EXPECT_EQ(imported.items[1].children[1].title, "Paper B"sv);
}
