/*
 * Blujay: export Desk and Shelf tabs and folders as Markdown.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/StringBuilder.h>
#include <UI/Qt/BlujayMarkdown.h>

namespace Ladybird {

static bool is_blank_export_url(StringView url)
{
    auto trimmed = url.trim_whitespace();
    return trimmed.is_empty()
        || trimmed.equals_ignoring_ascii_case("about:blank"sv)
        || trimmed.equals_ignoring_ascii_case("about:newtab"sv);
}

static String sanitize_inline_text(StringView text)
{
    StringBuilder builder;
    bool pending_space = false;
    for (auto ch : text.trim_whitespace()) {
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
            if (!builder.is_empty())
                pending_space = true;
            continue;
        }
        if (pending_space) {
            builder.append(' ');
            pending_space = false;
        }
        builder.append(ch);
    }
    return MUST(builder.to_string());
}

static String escape_markdown_link_label(StringView text)
{
    auto clean = sanitize_inline_text(text);
    StringBuilder builder;
    for (auto ch : clean.bytes_as_string_view()) {
        if (ch == '[' || ch == ']' || ch == '\\')
            builder.append('\\');
        builder.append(ch);
    }
    return MUST(builder.to_string());
}

static String format_markdown_destination(StringView url)
{
    auto trimmed = url.trim_whitespace();
    bool needs_angle_brackets = false;
    for (auto ch : trimmed) {
        if (ch == '(' || ch == ')' || is_ascii_space(ch)) {
            needs_angle_brackets = true;
            break;
        }
    }
    if (!needs_angle_brackets)
        return MUST(String::from_utf8(trimmed));

    StringBuilder builder;
    builder.append('<');
    for (auto ch : trimmed) {
        if (ch == '<')
            builder.append("%3C"sv);
        else if (ch == '>')
            builder.append("%3E"sv);
        else
            builder.append(ch);
    }
    builder.append('>');
    return MUST(builder.to_string());
}

static Vector<BlujayMarkdownNode> prune_nodes(ReadonlySpan<BlujayMarkdownNode> nodes)
{
    Vector<BlujayMarkdownNode> result;
    for (auto const& node : nodes) {
        auto pruned_children = prune_nodes(node.children);
        if (node.is_folder()) {
            if (pruned_children.is_empty())
                continue;
            result.append({
                .title = node.title,
                .url = {},
                .children = move(pruned_children),
            });
            continue;
        }

        if (is_blank_export_url(*node.url)) {
            // Promote any real child tabs out of a blank placeholder tab rather than dropping them.
            for (auto& child : pruned_children)
                result.append(move(child));
            continue;
        }

        result.append({
            .title = node.title,
            .url = node.url,
            .children = move(pruned_children),
        });
    }
    return result;
}

static void append_indent(StringBuilder& builder, size_t depth)
{
    for (size_t i = 0; i < depth; ++i)
        builder.append("  "sv);
}

static void append_inline_link(StringBuilder& builder, BlujayMarkdownNode const& node)
{
    auto clean_url = node.url->bytes_as_string_view().trim_whitespace();
    auto label = escape_markdown_link_label(node.title);
    if (label.is_empty() || label == clean_url) {
        builder.append(clean_url);
    } else {
        builder.append('[');
        builder.append(label);
        builder.append("]("sv);
        builder.append(format_markdown_destination(clean_url));
        builder.append(')');
    }
}

static void append_list_node(StringBuilder& builder, BlujayMarkdownNode const& node, size_t depth)
{
    append_indent(builder, depth);
    builder.append("- "sv);

    if (node.is_folder()) {
        auto label = sanitize_inline_text(node.title);
        if (label.is_empty())
            label = "Untitled folder"_string;
        builder.append("**"sv);
        builder.append(label);
        builder.append("**\n"sv);
    } else {
        append_inline_link(builder, node);
        builder.append('\n');
    }

    for (auto const& child : node.children)
        append_list_node(builder, child, depth + 1);
}

static void append_nodes_with_headings(StringBuilder& builder, ReadonlySpan<BlujayMarkdownNode> nodes, size_t folder_heading_level)
{
    bool has_written_any = false;
    bool last_was_list = false;

    for (auto const& node : nodes) {
        if (node.is_folder()) {
            if (has_written_any)
                builder.append('\n');
            auto folder_title = sanitize_inline_text(node.title);
            if (folder_title.is_empty())
                folder_title = "Untitled folder"_string;
            for (size_t i = 0; i < folder_heading_level; ++i)
                builder.append('#');
            builder.append(' ');
            builder.append(folder_title);
            builder.append("\n\n"sv);
            for (auto const& child : node.children)
                append_list_node(builder, child, 0);
            has_written_any = true;
            last_was_list = false;
        } else {
            if (has_written_any && !last_was_list)
                builder.append('\n');
            append_list_node(builder, node, 0);
            has_written_any = true;
            last_was_list = true;
        }
    }
}

String export_blujay_markdown(ReadonlySpan<BlujayMarkdownSection> sections)
{
    StringBuilder builder;
    bool wrote_section = false;

    for (auto const& section : sections) {
        auto pruned = prune_nodes(section.items);
        if (pruned.is_empty())
            continue;

        auto heading = sanitize_inline_text(section.heading);
        // A single standalone tab/link with no heading or children exports as a clean inline Markdown link, not a list item.
        if (sections.size() == 1 && heading.is_empty() && pruned.size() == 1 && !pruned[0].is_folder() && pruned[0].children.is_empty()) {
            append_inline_link(builder, pruned[0]);
            return MUST(builder.to_string());
        }

        if (wrote_section)
            builder.append('\n');

        if (!heading.is_empty()) {
            builder.append("## "sv);
            builder.append(heading);
            builder.append("\n\n"sv);
            append_nodes_with_headings(builder, pruned, 3);
        } else {
            append_nodes_with_headings(builder, pruned, 2);
        }
        wrote_section = true;
    }

    return MUST(builder.to_string());
}

String export_blujay_markdown_nodes(ReadonlySpan<BlujayMarkdownNode> nodes, StringView heading)
{
    Vector<BlujayMarkdownSection> sections;
    BlujayMarkdownSection section;
    section.heading = MUST(String::from_utf8(heading));
    for (auto const& node : nodes)
        section.items.append(node);
    sections.append(move(section));
    return export_blujay_markdown(sections);
}

size_t count_blujay_markdown_links(ReadonlySpan<BlujayMarkdownNode> nodes)
{
    size_t count = 0;
    for (auto const& node : nodes) {
        if (!node.is_folder() && !is_blank_export_url(*node.url))
            ++count;
        count += count_blujay_markdown_links(node.children);
    }
    return count;
}

size_t count_blujay_markdown_links(ReadonlySpan<BlujayMarkdownSection> sections)
{
    size_t count = 0;
    for (auto const& section : sections)
        count += count_blujay_markdown_links(section.items);
    return count;
}

}
