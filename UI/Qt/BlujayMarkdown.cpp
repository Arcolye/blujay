/*
 * Blujay: export Desk and Shelf tabs and folders as Markdown.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/StringBuilder.h>
#include <LibURL/Parser.h>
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

static Optional<String> normalize_import_url(StringView raw_url)
{
    auto trimmed = raw_url.trim_whitespace();
    if (trimmed.is_empty())
        return {};
    auto parsed = URL::Parser::basic_parse(trimmed);
    if (!parsed.has_value())
        return {};
    if (!parsed->scheme().is_one_of("http"sv, "https"sv, "file"sv, "about"sv))
        return {};
    auto serialized = parsed->serialize();
    if (is_blank_export_url(serialized))
        return {};
    return serialized;
}

static String unescape_markdown_label(StringView text)
{
    StringBuilder builder;
    for (size_t i = 0; i < text.length(); ++i) {
        if (text[i] == '\\' && i + 1 < text.length()) {
            auto next = text[i + 1];
            if (next == '[' || next == ']' || next == '\\' || next == '(' || next == ')' || next == '*' || next == '_') {
                builder.append(next);
                ++i;
                continue;
            }
        }
        builder.append(text[i]);
    }
    return sanitize_inline_text(builder.string_view());
}

static String strip_markdown_emphasis(StringView text)
{
    auto trimmed = text.trim_whitespace();
    while (trimmed.length() >= 4
        && ((trimmed.starts_with("**"sv) && trimmed.ends_with("**"sv))
            || (trimmed.starts_with("__"sv) && trimmed.ends_with("__"sv)))) {
        trimmed = trimmed.substring_view(2, trimmed.length() - 4).trim_whitespace();
    }
    while (trimmed.length() >= 2
        && ((trimmed.starts_with('*') && trimmed.ends_with('*'))
            || (trimmed.starts_with('_') && trimmed.ends_with('_')))) {
        trimmed = trimmed.substring_view(1, trimmed.length() - 2).trim_whitespace();
    }
    return sanitize_inline_text(trimmed);
}

struct ExtractedLink {
    String title;
    String url;
    bool from_markdown_link { false };
};

static StringView trim_trailing_url_punctuation(StringView candidate)
{
    while (!candidate.is_empty()) {
        auto last = candidate[candidate.length() - 1];
        if (last == '.' || last == ',' || last == ';' || last == ':' || last == '!' || last == '?' || last == '"' || last == '\'' || last == '>' || last == ']') {
            candidate = candidate.substring_view(0, candidate.length() - 1);
            continue;
        }
        if (last == ')') {
            size_t opens = 0;
            size_t closes = 0;
            for (auto ch : candidate) {
                if (ch == '(')
                    ++opens;
                else if (ch == ')')
                    ++closes;
            }
            if (closes > opens) {
                candidate = candidate.substring_view(0, candidate.length() - 1);
                continue;
            }
        }
        break;
    }
    return candidate;
}

static Vector<ExtractedLink> extract_links_from_line(StringView line)
{
    Vector<ExtractedLink> links;
    size_t i = 0;
    while (i < line.length()) {
        // Check for Markdown link: [label](destination) (skipping image syntax ![alt](src)).
        if (line[i] == '[' && (i == 0 || line[i - 1] != '!')) {
            size_t label_start = i + 1;
            size_t j = label_start;
            while (j < line.length()) {
                if (line[j] == '\\' && j + 1 < line.length()) {
                    j += 2;
                    continue;
                }
                if (line[j] == ']')
                    break;
                ++j;
            }
            if (j < line.length() && j + 1 < line.length() && line[j + 1] == '(') {
                auto raw_label = line.substring_view(label_start, j - label_start);
                size_t dest_pos = j + 2;
                while (dest_pos < line.length() && is_ascii_space(line[dest_pos]))
                    ++dest_pos;

                Optional<StringView> raw_url;
                size_t close_paren = 0;
                if (dest_pos < line.length() && line[dest_pos] == '<') {
                    size_t angle_end = dest_pos + 1;
                    while (angle_end < line.length() && line[angle_end] != '>')
                        ++angle_end;
                    if (angle_end < line.length()) {
                        size_t after_angle = angle_end + 1;
                        while (after_angle < line.length() && line[after_angle] != ')')
                            ++after_angle;
                        if (after_angle < line.length()) {
                            raw_url = line.substring_view(dest_pos + 1, angle_end - (dest_pos + 1));
                            close_paren = after_angle;
                        }
                    }
                } else {
                    int paren_depth = 0;
                    size_t url_start = dest_pos;
                    size_t url_end = url_start;
                    size_t scan = url_start;
                    bool found_url_end = false;
                    while (scan < line.length()) {
                        auto ch = line[scan];
                        if (ch == '(') {
                            ++paren_depth;
                        } else if (ch == ')') {
                            if (paren_depth == 0) {
                                if (!found_url_end)
                                    url_end = scan;
                                close_paren = scan;
                                raw_url = line.substring_view(url_start, url_end - url_start);
                                break;
                            }
                            --paren_depth;
                        } else if (is_ascii_space(ch) && !found_url_end) {
                            url_end = scan;
                            found_url_end = true;
                        }
                        ++scan;
                    }
                }

                if (raw_url.has_value()) {
                    if (auto normalized = normalize_import_url(*raw_url); normalized.has_value()) {
                        links.append({
                            .title = unescape_markdown_label(raw_label),
                            .url = normalized.release_value(),
                            .from_markdown_link = true,
                        });
                        i = close_paren + 1;
                        continue;
                    }
                }
            }
        }

        // Check for bare URL (http://, https://, file://).
        auto remaining = line.substring_view(i);
        if (remaining.starts_with("https://"sv, CaseSensitivity::CaseInsensitive)
            || remaining.starts_with("http://"sv, CaseSensitivity::CaseInsensitive)
            || remaining.starts_with("file://"sv, CaseSensitivity::CaseInsensitive)) {
            size_t end = i;
            while (end < line.length() && !is_ascii_space(line[end]) && line[end] != '<' && line[end] != '>')
                ++end;
            auto candidate = trim_trailing_url_punctuation(line.substring_view(i, end - i));
            if (auto normalized = normalize_import_url(candidate); normalized.has_value()) {
                links.append({
                    .title = String {},
                    .url = normalized.release_value(),
                    .from_markdown_link = false,
                });
                i = end;
                continue;
            }
        }

        ++i;
    }
    return links;
}

struct ParsedHeading {
    size_t level { 0 };
    String title;
};

static Optional<ParsedHeading> parse_heading_line(StringView trimmed)
{
    size_t hashes = 0;
    while (hashes < trimmed.length() && hashes < 6 && trimmed[hashes] == '#')
        ++hashes;
    if (hashes == 0 || hashes >= trimmed.length() || !is_ascii_space(trimmed[hashes]))
        return {};
    auto rest = trimmed.substring_view(hashes).trim_whitespace();
    // Strip optional closing ATX hashes (e.g. "## Research ##").
    while (!rest.is_empty() && rest[rest.length() - 1] == '#')
        rest = rest.substring_view(0, rest.length() - 1).trim_whitespace();
    auto title = strip_markdown_emphasis(rest);
    if (title.is_empty())
        return {};
    return ParsedHeading { .level = hashes, .title = move(title) };
}

struct ParsedListPrefix {
    size_t indent { 0 };
    StringView content;
};

static Optional<ParsedListPrefix> parse_list_prefix(StringView raw_line)
{
    size_t indent = 0;
    size_t pos = 0;
    while (pos < raw_line.length()) {
        if (raw_line[pos] == ' ')
            ++indent;
        else if (raw_line[pos] == '\t')
            indent += 2;
        else
            break;
        ++pos;
    }

    auto rest = raw_line.substring_view(pos);
    if (rest.is_empty())
        return {};

    StringView content;
    if ((rest[0] == '-' || rest[0] == '*' || rest[0] == '+') && rest.length() >= 2 && is_ascii_space(rest[1])) {
        content = rest.substring_view(2).trim_whitespace();
    } else if (is_ascii_digit(rest[0])) {
        size_t digits = 0;
        while (digits < rest.length() && is_ascii_digit(rest[digits]))
            ++digits;
        if (digits > 0 && digits + 1 < rest.length() && (rest[digits] == '.' || rest[digits] == ')') && is_ascii_space(rest[digits + 1]))
            content = rest.substring_view(digits + 2).trim_whitespace();
        else
            return {};
    } else {
        return {};
    }

    // Strip optional Markdown task-list checkbox prefix: [ ] / [x] / [X].
    if (content.length() >= 4
        && content[0] == '['
        && (content[1] == ' ' || content[1] == 'x' || content[1] == 'X')
        && content[2] == ']'
        && is_ascii_space(content[3])) {
        content = content.substring_view(4).trim_whitespace();
    }

    return ParsedListPrefix { .indent = indent, .content = content };
}

static bool is_container_section_heading(ParsedHeading const& heading)
{
    return heading.level <= 2
        && (heading.title.bytes_as_string_view().equals_ignoring_ascii_case("Desk"sv)
            || heading.title.bytes_as_string_view().equals_ignoring_ascii_case("Shelf"sv));
}

BlujayMarkdownImportResult parse_blujay_markdown_import(StringView text)
{
    BlujayMarkdownImportResult result;
    Vector<BlujayMarkdownNode> roots;

    // Optional active heading-defined folder index inside `roots`.
    Optional<size_t> active_folder_index;

    // Stack of list items for indentation-based parent-child nesting.
    struct StackFrame {
        size_t indent { 0 };
        Vector<size_t> path;
    };
    Vector<StackFrame> list_stack;

    bool saw_markdown_structure = false;

    auto append_at_path = [&](Vector<size_t> const& parent_path, BlujayMarkdownNode node) -> Vector<size_t> {
        Vector<BlujayMarkdownNode>* container = &roots;
        for (auto index : parent_path)
            container = &(*container)[index].children;
        container->append(move(node));
        Vector<size_t> new_path;
        new_path.ensure_capacity(parent_path.size() + 1);
        for (auto index : parent_path)
            new_path.unchecked_append(index);
        new_path.unchecked_append(container->size() - 1);
        return new_path;
    };

    auto base_path = [&]() -> Vector<size_t> {
        Vector<size_t> path;
        if (active_folder_index.has_value())
            path.append(*active_folder_index);
        return path;
    };

    text.for_each_split_view('\n', SplitBehavior::KeepEmpty, [&](StringView raw_line) {
        if (!raw_line.is_empty() && raw_line[raw_line.length() - 1] == '\r')
            raw_line = raw_line.substring_view(0, raw_line.length() - 1);

        auto trimmed = raw_line.trim_whitespace();
        if (trimmed.is_empty())
            return;

        if (auto heading = parse_heading_line(trimmed); heading.has_value()) {
            saw_markdown_structure = true;
            list_stack.clear();
            if (is_container_section_heading(*heading)) {
                active_folder_index.clear();
            } else {
                roots.append({
                    .title = heading->title,
                    .url = {},
                    .children = {},
                });
                active_folder_index = roots.size() - 1;
            }
            return;
        }

        if (auto list_item = parse_list_prefix(raw_line); list_item.has_value()) {
            saw_markdown_structure = true;
            while (!list_stack.is_empty() && list_stack.last().indent >= list_item->indent)
                list_stack.take_last();

            auto parent_path = list_stack.is_empty() ? base_path() : list_stack.last().path;
            auto links = extract_links_from_line(list_item->content);
            if (!links.is_empty()) {
                for (size_t idx = 0; idx < links.size(); ++idx) {
                    if (links[idx].from_markdown_link)
                        saw_markdown_structure = true;
                    auto node_path = append_at_path(parent_path, {
                        .title = links[idx].title,
                        .url = links[idx].url,
                        .children = {},
                    });
                    if (idx == 0)
                        list_stack.append({ .indent = list_item->indent, .path = move(node_path) });
                }
            } else {
                // A plain/bold bullet with no URL can act as a folder for indented links below it.
                auto folder_title = strip_markdown_emphasis(list_item->content);
                if (!folder_title.is_empty()) {
                    auto folder_path = append_at_path(parent_path, {
                        .title = move(folder_title),
                        .url = {},
                        .children = {},
                    });
                    list_stack.append({ .indent = list_item->indent, .path = move(folder_path) });
                }
            }
            return;
        }

        // Plain non-list line: extract any Markdown links or bare URLs from it.
        list_stack.clear();
        auto links = extract_links_from_line(trimmed);
        for (auto& link : links) {
            if (link.from_markdown_link)
                saw_markdown_structure = true;
            append_at_path(base_path(), {
                .title = move(link.title),
                .url = move(link.url),
                .children = {},
            });
        }
    });

    result.items = prune_nodes(roots);
    auto total_links = count_blujay_markdown_links(result.items);
    if (total_links == 0) {
        result.paste_action = BlujayMarkdownPasteAction::None;
    } else if (total_links == 1 && result.items.size() == 1 && !result.items[0].is_folder() && result.items[0].children.is_empty()) {
        result.paste_action = saw_markdown_structure
            ? BlujayMarkdownPasteAction::FillSingleUrl
            : BlujayMarkdownPasteAction::None;
    } else {
        result.paste_action = BlujayMarkdownPasteAction::ImportToDesk;
    }
    return result;
}

}
