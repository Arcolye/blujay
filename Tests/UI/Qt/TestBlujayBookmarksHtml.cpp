/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayBookmarksHtml.h>
#include <UI/Qt/BlujayKeymap.h>

#include <QKeyEvent>

using Ladybird::BlujayBookmarkHtmlNode;
using Ladybird::BlujayCommand;
using Ladybird::count_blujay_bookmarks_html_links;
using Ladybird::export_blujay_bookmarks_html;
using Ladybird::looks_like_blujay_bookmarks_html;
using Ladybird::parse_blujay_bookmarks_html;

TEST_CASE(blujay_bookmarks_html_parses_nested_chrome_and_firefox_exports)
{
    auto html =
        "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
        "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
        "<TITLE>Bookmarks</TITLE>\n"
        "<H1>Bookmarks</H1>\n"
        "<DL><p>\n"
        "    <DT><H3 ADD_DATE=\"1700000000\" LAST_MODIFIED=\"1700000100\" PERSONAL_TOOLBAR_FOLDER=\"true\">Bookmarks Bar</H3>\n"
        "    <DD>Description between heading and list should not break folder nesting\n"
        "    <DL><p>\n"
        "        <DT><A HREF=\"https://example.com/?a=1&amp;b=2\" ADD_DATE=\"1700000050\" ICON=\"data:image/png;base64,iVBORw0KGgo=\">Example &amp; Co</A>\n"
        "        <DD>Bookmark description\n"
        "        <DT><H3 ADD_DATE=\"1700000060\">Nested &lt;Dev&gt;</H3>\n"
        "        <DL><p>\n"
        "            <DT><A HREF=\"https://ladybird.org/\" LAST_MODIFIED=\"1700000070\">Ladybird&#39;s Home</A>\n"
        "        </DL><p>\n"
        "    </DL><p>\n"
        "    <DT><A HREF=\"https://news.ycombinator.com/\">Hacker News</A>\n"
        "</DL><p>\n"sv;

    EXPECT(looks_like_blujay_bookmarks_html(html));

    auto parsed = parse_blujay_bookmarks_html(html);
    EXPECT_EQ(parsed.size(), 2uz);
    EXPECT_EQ(count_blujay_bookmarks_html_links(parsed), 3uz);

    EXPECT(parsed[0].is_folder);
    EXPECT_EQ(parsed[0].title, "Bookmarks Bar"_string);
    EXPECT(parsed[0].date_added.has_value());
    EXPECT_EQ(parsed[0].date_added->seconds_since_epoch(), 1700000000);
    EXPECT(parsed[0].last_modified.has_value());
    EXPECT_EQ(parsed[0].last_modified->seconds_since_epoch(), 1700000100);
    EXPECT_EQ(parsed[0].children.size(), 2uz);

    auto const& first_link = parsed[0].children[0];
    EXPECT(!first_link.is_folder);
    EXPECT_EQ(first_link.title, "Example & Co"_string);
    EXPECT_EQ(first_link.url, "https://example.com/?a=1&b=2"_string);
    EXPECT_EQ(first_link.favicon_base64_png, "iVBORw0KGgo="_string);
    EXPECT(first_link.date_added.has_value());
    EXPECT_EQ(first_link.date_added->seconds_since_epoch(), 1700000050);

    auto const& nested_folder = parsed[0].children[1];
    EXPECT(nested_folder.is_folder);
    EXPECT_EQ(nested_folder.title, "Nested <Dev>"_string);
    EXPECT_EQ(nested_folder.children.size(), 1uz);
    EXPECT_EQ(nested_folder.children[0].title, "Ladybird's Home"_string);
    EXPECT_EQ(nested_folder.children[0].url, "https://ladybird.org/"_string);
    EXPECT(nested_folder.children[0].last_modified.has_value());
    EXPECT_EQ(nested_folder.children[0].last_modified->seconds_since_epoch(), 1700000070);

    EXPECT(!parsed[1].is_folder);
    EXPECT_EQ(parsed[1].title, "Hacker News"_string);
    EXPECT_EQ(parsed[1].url, "https://news.ycombinator.com/"_string);
}

TEST_CASE(blujay_bookmarks_html_decodes_semicolonless_numeric_entities_and_filters_unsafe_urls)
{
    // Mirrors older Ladybird about:bookmarks exports which wrote &#38 without a trailing semicolon.
    auto html =
        "<DL><p>\n"
        "    <DT><A HREF=\"https://example.com/?x=1&#38y=2\">Rock &#38 Roll &#x1F426;</A>\n"
        "    <DT><A HREF=\"javascript:alert(1)\">Bookmarklet</A>\n"
        "    <DT><A HREF=\"about:blank\">Blank</A>\n"
        "    <DT><A HREF=\"about:newtab\">New Tab</A>\n"
        "    <DT><H3>Empty Folder</H3>\n"
        "    <DT><A HREF=\"https://valid.example.org/path\">Valid</A>\n"
        "</DL><p>\n"sv;

    auto parsed = parse_blujay_bookmarks_html(html);
    EXPECT_EQ(parsed.size(), 3uz);
    EXPECT_EQ(count_blujay_bookmarks_html_links(parsed), 2uz);

    EXPECT(!parsed[0].is_folder);
    EXPECT_EQ(parsed[0].url, "https://example.com/?x=1&y=2"_string);
    EXPECT_EQ(parsed[0].title, "Rock & Roll \xF0\x9F\x90\xA6"_string);

    EXPECT(parsed[1].is_folder);
    EXPECT_EQ(parsed[1].title, "Empty Folder"_string);
    EXPECT(parsed[1].children.is_empty());

    EXPECT(!parsed[2].is_folder);
    EXPECT_EQ(parsed[2].url, "https://valid.example.org/path"_string);
}

TEST_CASE(blujay_bookmarks_html_export_round_trips_nested_folders_entities_and_favicons)
{
    Vector<BlujayBookmarkHtmlNode> inner_children;
    inner_children.append({
        .is_folder = false,
        .title = "Docs & \"Quotes\" <Test>"_string,
        .url = "https://example.org/docs?a=1&b=2"_string,
        .favicon_base64_png = "AAAA"_string,
        .date_added = UnixDateTime::from_seconds_since_epoch(1700001000),
        .last_modified = UnixDateTime::from_seconds_since_epoch(1700002000),
        .children = {},
    });

    Vector<BlujayBookmarkHtmlNode> roots;
    roots.append({
        .is_folder = true,
        .title = "Work's <Links>"_string,
        .url = {},
        .favicon_base64_png = {},
        .date_added = UnixDateTime::from_seconds_since_epoch(1700000500),
        .last_modified = UnixDateTime::from_seconds_since_epoch(1700000600),
        .children = move(inner_children),
    });
    roots.append({
        .is_folder = false,
        .title = "Home"_string,
        .url = "https://example.com/"_string,
        .favicon_base64_png = {},
        .date_added = UnixDateTime::from_seconds_since_epoch(1700003000),
        .last_modified = {},
        .children = {},
    });

    auto exported = export_blujay_bookmarks_html(roots);
    EXPECT(looks_like_blujay_bookmarks_html(exported));
    EXPECT(exported.contains("<!DOCTYPE NETSCAPE-Bookmark-file-1>"sv));
    EXPECT(exported.contains("Docs &amp; &quot;Quotes&quot; &lt;Test&gt;"sv));
    EXPECT(exported.contains("ICON=\"data:image/png;base64,AAAA\""sv));

    auto reparsed = parse_blujay_bookmarks_html(exported);
    EXPECT_EQ(reparsed.size(), 2uz);
    EXPECT_EQ(count_blujay_bookmarks_html_links(reparsed), 2uz);

    EXPECT(reparsed[0].is_folder);
    EXPECT_EQ(reparsed[0].title, "Work's <Links>"_string);
    EXPECT_EQ(reparsed[0].children.size(), 1uz);
    EXPECT_EQ(reparsed[0].children[0].title, "Docs & \"Quotes\" <Test>"_string);
    EXPECT_EQ(reparsed[0].children[0].url, "https://example.org/docs?a=1&b=2"_string);
    EXPECT_EQ(reparsed[0].children[0].favicon_base64_png, "AAAA"_string);
    EXPECT_EQ(reparsed[0].children[0].date_added->seconds_since_epoch(), 1700001000);
    EXPECT_EQ(reparsed[0].children[0].last_modified->seconds_since_epoch(), 1700002000);

    EXPECT(!reparsed[1].is_folder);
    EXPECT_EQ(reparsed[1].title, "Home"_string);
    EXPECT_EQ(reparsed[1].url, "https://example.com/"_string);
}

TEST_CASE(blujay_bookmarks_html_detection_distinguishes_markdown_from_html)
{
    EXPECT(!looks_like_blujay_bookmarks_html("## Shelf\n\n- [Ladybird](https://ladybird.org/)\n"sv));
    EXPECT(!looks_like_blujay_bookmarks_html("https://example.com/\nhttps://example.org/\n"sv));
    EXPECT(looks_like_blujay_bookmarks_html("<!DOCTYPE NETSCAPE-Bookmark-file-1>\n<DL><p></DL>"sv));
}

TEST_CASE(blujay_keymap_binds_shift_e_to_edit_shelf_address)
{
    QKeyEvent shift_e(QEvent::KeyPress, Qt::Key_E, Qt::ShiftModifier, QStringLiteral("E"));
    auto binding = Ladybird::blujay_binding_for(shift_e);
    EXPECT(binding.has_value());
    EXPECT_EQ(binding->command, BlujayCommand::EditShelfAddress);
}
