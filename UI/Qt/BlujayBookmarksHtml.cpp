/*
 * Blujay: Netscape bookmarks.html import and export for the Shelf.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/StringBuilder.h>
#include <LibURL/Parser.h>
#include <UI/Qt/BlujayBookmarksHtml.h>

namespace Ladybird {

static bool is_blank_bookmark_url(StringView url)
{
    auto trimmed = url.trim_whitespace();
    return trimmed.is_empty()
        || trimmed.equals_ignoring_ascii_case("about:blank"sv)
        || trimmed.equals_ignoring_ascii_case("about:newtab"sv);
}

static Optional<String> normalize_imported_html_url(StringView raw_url)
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
    if (is_blank_bookmark_url(serialized))
        return {};
    return serialized;
}

static String collapse_and_trim_whitespace(StringView text)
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

static String decode_html_entities(StringView text)
{
    StringBuilder builder;
    size_t i = 0;
    while (i < text.length()) {
        if (text[i] != '&') {
            builder.append(text[i]);
            ++i;
            continue;
        }

        // Numeric character reference: &#123; or &#x1A; (also tolerates omitted trailing ';' as produced by older Ladybird exports).
        if (i + 2 < text.length() && text[i + 1] == '#') {
            size_t pos = i + 2;
            bool is_hex = false;
            if (pos < text.length() && (text[pos] == 'x' || text[pos] == 'X')) {
                is_hex = true;
                ++pos;
            }
            size_t digits_start = pos;
            u32 code_point = 0;
            bool overflow = false;
            while (pos < text.length()) {
                auto ch = text[pos];
                u32 digit = 0;
                if (is_hex) {
                    if (ch >= '0' && ch <= '9')
                        digit = static_cast<u32>(ch - '0');
                    else if (ch >= 'a' && ch <= 'f')
                        digit = static_cast<u32>(ch - 'a' + 10);
                    else if (ch >= 'A' && ch <= 'F')
                        digit = static_cast<u32>(ch - 'A' + 10);
                    else
                        break;
                } else {
                    if (ch >= '0' && ch <= '9')
                        digit = static_cast<u32>(ch - '0');
                    else
                        break;
                }
                if (code_point > 0x10FFFF) {
                    overflow = true;
                } else {
                    code_point = code_point * (is_hex ? 16u : 10u) + digit;
                }
                ++pos;
            }
            if (pos > digits_start && !overflow && code_point != 0 && code_point <= 0x10FFFF
                && !(code_point >= 0xD800 && code_point <= 0xDFFF)) {
                if (pos < text.length() && text[pos] == ';')
                    ++pos;
                builder.append_code_point(code_point);
                i = pos;
                continue;
            }
        }

        // Named character references.
        auto remaining = text.substring_view(i);
        auto try_named = [&](StringView entity, char replacement) -> bool {
            if (remaining.starts_with(entity, CaseSensitivity::CaseInsensitive)) {
                builder.append(replacement);
                i += entity.length();
                return true;
            }
            return false;
        };
        if (try_named("&amp;"sv, '&')
            || try_named("&lt;"sv, '<')
            || try_named("&gt;"sv, '>')
            || try_named("&quot;"sv, '"')
            || try_named("&apos;"sv, '\'')
            || try_named("&nbsp;"sv, ' ')) {
            continue;
        }

        builder.append('&');
        ++i;
    }
    return MUST(builder.to_string());
}

static String escape_html(StringView text)
{
    StringBuilder builder;
    for (auto ch : text) {
        switch (ch) {
        case '&':
            builder.append("&amp;"sv);
            break;
        case '<':
            builder.append("&lt;"sv);
            break;
        case '>':
            builder.append("&gt;"sv);
            break;
        case '"':
            builder.append("&quot;"sv);
            break;
        case '\'':
            builder.append("&#39;"sv);
            break;
        default:
            builder.append(ch);
            break;
        }
    }
    return MUST(builder.to_string());
}

static Optional<UnixDateTime> parse_netscape_timestamp(StringView raw)
{
    auto trimmed = raw.trim_whitespace();
    if (trimmed.is_empty())
        return {};
    auto parsed = trimmed.to_number<i64>();
    if (!parsed.has_value() || *parsed <= 0)
        return {};
    auto value = *parsed;
    // Netscape format specifies Unix seconds, though some tools emit milliseconds or microseconds.
    if (value > 100'000'000'000'000LL)
        return UnixDateTime::from_milliseconds_since_epoch(value / 1000);
    if (value > 100'000'000'000LL)
        return UnixDateTime::from_milliseconds_since_epoch(value);
    return UnixDateTime::from_seconds_since_epoch(value);
}

static Optional<String> parse_png_data_uri_base64(StringView raw_icon)
{
    auto trimmed = raw_icon.trim_whitespace();
    static constexpr auto prefix = "data:image/png;base64,"sv;
    if (!trimmed.starts_with(prefix, CaseSensitivity::CaseInsensitive))
        return {};
    auto payload = trimmed.substring_view(prefix.length());
    StringBuilder clean;
    for (auto ch : payload) {
        if (!is_ascii_space(ch))
            clean.append(ch);
    }
    if (clean.is_empty())
        return {};
    return MUST(clean.to_string());
}

struct ParsedTag {
    String name;
    bool is_closing { false };
    Optional<String> href;
    Optional<String> add_date;
    Optional<String> last_modified;
    Optional<String> icon;
    size_t next_pos { 0 };
};

static Optional<ParsedTag> parse_tag_at(StringView html, size_t start)
{
    if (start >= html.length() || html[start] != '<')
        return {};

    // Skip comments: <!-- ... -->
    if (html.substring_view(start).starts_with("<!--"sv)) {
        auto end = html.find("-->"sv, start + 4);
        ParsedTag comment;
        comment.next_pos = end.has_value() ? *end + 3 : html.length();
        return comment;
    }

    // Skip declarations/processing instructions: <!DOCTYPE ...>, <?xml ...?>
    if (start + 1 < html.length() && (html[start + 1] == '!' || html[start + 1] == '?')) {
        auto end = html.find('>', start + 2);
        ParsedTag decl;
        decl.next_pos = end.has_value() ? *end + 1 : html.length();
        return decl;
    }

    size_t pos = start + 1;
    while (pos < html.length() && is_ascii_space(html[pos]))
        ++pos;

    bool is_closing = false;
    if (pos < html.length() && html[pos] == '/') {
        is_closing = true;
        ++pos;
        while (pos < html.length() && is_ascii_space(html[pos]))
            ++pos;
    }

    size_t name_start = pos;
    while (pos < html.length() && !is_ascii_space(html[pos]) && html[pos] != '>' && html[pos] != '/')
        ++pos;
    if (pos == name_start)
        return {};

    ParsedTag tag;
    tag.is_closing = is_closing;
    StringBuilder name_builder;
    for (auto ch : html.substring_view(name_start, pos - name_start))
        name_builder.append(static_cast<char>(to_ascii_lowercase(ch)));
    tag.name = MUST(name_builder.to_string());

    bool collect_attrs = !is_closing && (tag.name == "a"sv || tag.name == "h3"sv);

    while (pos < html.length()) {
        while (pos < html.length() && is_ascii_space(html[pos]))
            ++pos;
        if (pos >= html.length())
            break;
        if (html[pos] == '>') {
            ++pos;
            break;
        }
        if (html[pos] == '/') {
            ++pos;
            continue;
        }

        size_t attr_start = pos;
        while (pos < html.length() && !is_ascii_space(html[pos]) && html[pos] != '=' && html[pos] != '>' && html[pos] != '/')
            ++pos;
        auto attr_name = html.substring_view(attr_start, pos - attr_start);

        while (pos < html.length() && is_ascii_space(html[pos]))
            ++pos;

        Optional<StringView> raw_value;
        if (pos < html.length() && html[pos] == '=') {
            ++pos;
            while (pos < html.length() && is_ascii_space(html[pos]))
                ++pos;
            if (pos < html.length() && (html[pos] == '"' || html[pos] == '\'')) {
                auto quote = html[pos++];
                size_t val_start = pos;
                while (pos < html.length() && html[pos] != quote)
                    ++pos;
                raw_value = html.substring_view(val_start, pos - val_start);
                if (pos < html.length() && html[pos] == quote)
                    ++pos;
            } else {
                size_t val_start = pos;
                while (pos < html.length() && !is_ascii_space(html[pos]) && html[pos] != '>')
                    ++pos;
                raw_value = html.substring_view(val_start, pos - val_start);
            }
        }

        if (collect_attrs && raw_value.has_value()) {
            if (attr_name.equals_ignoring_ascii_case("href"sv))
                tag.href = decode_html_entities(*raw_value);
            else if (attr_name.equals_ignoring_ascii_case("add_date"sv))
                tag.add_date = decode_html_entities(*raw_value);
            else if (attr_name.equals_ignoring_ascii_case("last_modified"sv))
                tag.last_modified = decode_html_entities(*raw_value);
            else if (attr_name.equals_ignoring_ascii_case("icon"sv))
                tag.icon = decode_html_entities(*raw_value);
        }
    }

    tag.next_pos = pos;
    return tag;
}

static String read_element_text(StringView html, size_t& pos, StringView closing_tag_name)
{
    StringBuilder raw_text;
    while (pos < html.length()) {
        if (html[pos] == '<') {
            auto tag = parse_tag_at(html, pos);
            if (!tag.has_value()) {
                raw_text.append('<');
                ++pos;
                continue;
            }
            if (tag->is_closing && tag->name == closing_tag_name) {
                pos = tag->next_pos;
                break;
            }
            // Guard against malformed unclosed <A> or <H3> swallowing subsequent bookmark entries.
            if (tag->name.is_one_of("dl"sv, "dt"sv, "dd"sv, "h3"sv, "a"sv))
                break;
            pos = tag->next_pos;
            continue;
        }
        raw_text.append(html[pos]);
        ++pos;
    }
    return collapse_and_trim_whitespace(decode_html_entities(raw_text.string_view()));
}

Vector<BlujayBookmarkHtmlNode> parse_blujay_bookmarks_html(StringView html)
{
    Vector<BlujayBookmarkHtmlNode> roots;
    Vector<Vector<size_t>> dl_stack;
    Optional<Vector<size_t>> pending_folder_path;

    auto current_path = [&]() -> Vector<size_t> {
        if (dl_stack.is_empty())
            return {};
        return dl_stack.last();
    };

    auto append_node = [&](Vector<size_t> const& parent_path, BlujayBookmarkHtmlNode node) -> Vector<size_t> {
        Vector<BlujayBookmarkHtmlNode>* container = &roots;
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

    size_t pos = 0;
    while (pos < html.length()) {
        auto next_lt = html.find('<', pos);
        if (!next_lt.has_value())
            break;
        pos = *next_lt;

        auto tag = parse_tag_at(html, pos);
        if (!tag.has_value()) {
            ++pos;
            continue;
        }
        pos = tag->next_pos;

        if (tag->name.is_empty())
            continue;

        if (tag->name == "dl"sv) {
            if (!tag->is_closing) {
                if (pending_folder_path.has_value()) {
                    dl_stack.append(pending_folder_path.release_value());
                } else {
                    dl_stack.append(current_path());
                }
            } else {
                if (!dl_stack.is_empty())
                    dl_stack.take_last();
                pending_folder_path.clear();
            }
            continue;
        }

        if (!tag->is_closing && tag->name == "h3"sv) {
            auto title = read_element_text(html, pos, "h3"sv);
            BlujayBookmarkHtmlNode folder;
            folder.is_folder = true;
            if (!title.is_empty())
                folder.title = move(title);
            if (tag->add_date.has_value())
                folder.date_added = parse_netscape_timestamp(*tag->add_date);
            if (tag->last_modified.has_value())
                folder.last_modified = parse_netscape_timestamp(*tag->last_modified);
            pending_folder_path = append_node(current_path(), move(folder));
            continue;
        }

        if (!tag->is_closing && tag->name == "a"sv) {
            pending_folder_path.clear();
            auto title = read_element_text(html, pos, "a"sv);
            if (!tag->href.has_value())
                continue;
            auto normalized_url = normalize_imported_html_url(*tag->href);
            if (!normalized_url.has_value())
                continue;

            BlujayBookmarkHtmlNode bookmark;
            bookmark.is_folder = false;
            bookmark.url = normalized_url.release_value();
            if (!title.is_empty())
                bookmark.title = move(title);
            if (tag->icon.has_value())
                bookmark.favicon_base64_png = parse_png_data_uri_base64(*tag->icon);
            if (tag->add_date.has_value())
                bookmark.date_added = parse_netscape_timestamp(*tag->add_date);
            if (tag->last_modified.has_value())
                bookmark.last_modified = parse_netscape_timestamp(*tag->last_modified);
            (void)append_node(current_path(), move(bookmark));
            continue;
        }
    }

    return roots;
}

static void append_html_indent(StringBuilder& builder, size_t indent)
{
    for (size_t i = 0; i < indent; ++i)
        builder.append("    "sv);
}

static void write_html_list(StringBuilder& builder, ReadonlySpan<BlujayBookmarkHtmlNode> items, size_t indent)
{
    append_html_indent(builder, indent);
    builder.append("<DL><p>\n"sv);

    for (auto const& item : items) {
        if (item.is_folder) {
            auto raw_title = (item.title.has_value() && !item.title->is_empty()) ? item.title->bytes_as_string_view() : "Untitled Folder"sv;
            auto title = escape_html(raw_title);
            auto add_date = item.date_added.has_value() ? item.date_added->seconds_since_epoch() : 0;
            auto last_modified = item.last_modified.has_value() ? item.last_modified->seconds_since_epoch() : 0;

            append_html_indent(builder, indent + 1);
            builder.appendff("<DT><H3 ADD_DATE=\"{}\" LAST_MODIFIED=\"{}\">{}</H3>\n", add_date, last_modified, title);
            write_html_list(builder, item.children, indent + 1);
            continue;
        }

        if (!item.url.has_value() || is_blank_bookmark_url(*item.url))
            continue;

        auto escaped_url = escape_html(*item.url);
        auto raw_title = (item.title.has_value() && !item.title->is_empty()) ? item.title->bytes_as_string_view() : item.url->bytes_as_string_view();
        auto escaped_title = escape_html(raw_title);
        auto add_date = item.date_added.has_value() ? item.date_added->seconds_since_epoch() : 0;

        append_html_indent(builder, indent + 1);
        builder.appendff("<DT><A HREF=\"{}\" ADD_DATE=\"{}\"", escaped_url, add_date);
        if (item.last_modified.has_value() && item.last_modified->seconds_since_epoch() > 0)
            builder.appendff(" LAST_MODIFIED=\"{}\"", item.last_modified->seconds_since_epoch());
        if (item.favicon_base64_png.has_value() && !item.favicon_base64_png->is_empty())
            builder.appendff(" ICON=\"data:image/png;base64,{}\"", escape_html(*item.favicon_base64_png));
        builder.appendff(">{}</A>\n", escaped_title);
    }

    append_html_indent(builder, indent);
    builder.append("</DL><p>\n"sv);
}

String export_blujay_bookmarks_html(ReadonlySpan<BlujayBookmarkHtmlNode> items)
{
    StringBuilder builder;
    builder.append("<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"sv);
    builder.append("<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"sv);
    builder.append("<TITLE>Bookmarks</TITLE>\n"sv);
    builder.append("<H1>Bookmarks</H1>\n"sv);
    write_html_list(builder, items, 0);
    return MUST(builder.to_string());
}

size_t count_blujay_bookmarks_html_links(ReadonlySpan<BlujayBookmarkHtmlNode> items)
{
    size_t count = 0;
    for (auto const& item : items) {
        if (item.is_folder)
            count += count_blujay_bookmarks_html_links(item.children);
        else if (item.url.has_value() && !is_blank_bookmark_url(*item.url))
            ++count;
    }
    return count;
}

bool looks_like_blujay_bookmarks_html(StringView text)
{
    auto trimmed = text.trim_whitespace();
    if (trimmed.is_empty())
        return false;

    auto sample = trimmed.substring_view(0, min(trimmed.length(), static_cast<size_t>(8192)));
    auto contains_ci = [&](StringView needle) -> bool {
        if (needle.length() > sample.length())
            return false;
        for (size_t i = 0; i + needle.length() <= sample.length(); ++i) {
            if (sample.substring_view(i, needle.length()).equals_ignoring_ascii_case(needle))
                return true;
        }
        return false;
    };

    return contains_ci("NETSCAPE-Bookmark-file-1"sv)
        || (contains_ci("<DL"sv) && (contains_ci("<DT>"sv) || contains_ci("<A "sv) || contains_ci("<H3"sv)));
}

}
