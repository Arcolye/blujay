/*
 * Blujay: Markdown export and paste-import integration for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Base64.h>
#include <LibURL/Parser.h>
#include <LibWebView/BrowserImporter.h>
#include <LibWebView/FaviconStore.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayBookmarksHtml.h>
#include <UI/Qt/BlujayBrowserImportDialog.h>
#include <UI/Qt/BlujayMarkdown.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>

#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QListWidgetItem>
#include <QStandardPaths>

namespace Ladybird {

static void append_markdown_node_at_depth(Vector<BlujayMarkdownNode>& roots, Vector<size_t>& path, size_t depth, BlujayMarkdownNode node)
{
    while (path.size() > depth)
        path.take_last();
    Vector<BlujayMarkdownNode>* target = &roots;
    for (auto index : path)
        target = &(*target)[index].children;
    target->append(AK::move(node));
    path.append(target->size() - 1);
}

static BlujayMarkdownNode shelf_item_to_markdown_node(BookmarkItem const& item)
{
    if (item.is_bookmark()) {
        auto const& bookmark = item.bookmark();
        return {
            .title = bookmark.title.value_or(String {}),
            .url = bookmark.url.serialize(),
            .children = {},
        };
    }

    auto const& folder = item.folder();
    BlujayMarkdownNode node;
    node.title = folder.title.value_or(MUST(String::from_utf8("Untitled"sv)));
    node.children.ensure_capacity(folder.children.size());
    for (auto const& child : folder.children)
        node.children.append(shelf_item_to_markdown_node(child));
    return node;
}

static BlujayBookmarkHtmlNode shelf_item_to_html_node(BookmarkStore const& store, BookmarkItem const& item)
{
    BlujayBookmarkHtmlNode node;
    node.date_added = item.date_added;
    node.last_modified = item.last_modified;

    if (item.is_bookmark()) {
        auto const& bookmark = item.bookmark();
        node.is_folder = false;
        node.title = bookmark.title;
        node.url = bookmark.url.serialize();
        if (bookmark.favicon_hash.has_value()) {
            if (auto png = store.favicon_png(*bookmark.favicon_hash); png.has_value()) {
                if (auto encoded = encode_base64(png->bytes()); !encoded.is_error())
                    node.favicon_base64_png = encoded.release_value();
            }
        }
        return node;
    }

    auto const& folder = item.folder();
    node.is_folder = true;
    node.title = folder.title;
    node.children.ensure_capacity(folder.children.size());
    for (auto const& child : folder.children)
        node.children.append(shelf_item_to_html_node(store, child));
    return node;
}

static QString sanitize_export_filename(QString raw, QString const& extension, QString const& fallback)
{
    auto slug = raw.trimmed();
    slug.replace('/', '-');
    slug.replace('\\', '-');
    slug.replace(':', '-');
    if (slug.isEmpty())
        return fallback;
    return slug + extension;
}

bool BlujayOverlay::try_import_pasted_markdown(QString const& raw_text, bool from_command_mode)
{
    if (raw_text.trimmed().isEmpty())
        return false;

    auto parsed = parse_blujay_markdown_import(ak_string_from_qstring(raw_text));
    if (parsed.paste_action == BlujayMarkdownPasteAction::None || parsed.items.is_empty())
        return false;

    if (parsed.paste_action == BlujayMarkdownPasteAction::FillSingleUrl) {
        auto const& node = parsed.items[0];
        if (!node.url.has_value())
            return false;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            return false;

        auto url_text = qstring_from_ak_string(parsed_url->serialize());
        auto has_custom_title = !node.title.is_empty() && node.title != *node.url;

        if (from_command_mode) {
            start_editing(Mode::NewTab, false);
            m_location->setText(url_text);
            if (has_custom_title) {
                m_pending_pasted_url = *parsed_url;
                m_pending_pasted_title = node.title;
            }
        } else {
            auto replaces_whole_bar = m_location->text().isEmpty() || m_location->selectedText() == m_location->text();
            if (replaces_whole_bar) {
                m_location->setText(url_text);
                if (has_custom_title) {
                    m_pending_pasted_url = *parsed_url;
                    m_pending_pasted_title = node.title;
                } else {
                    clear_pending_pasted_link();
                }
            } else {
                clear_pending_pasted_link();
                m_location->insert(url_text);
            }
        }
        rebuild_rows();
        query_history();
        return true;
    }

    auto active_scope = (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        ? m_scoped_desk_folder_id
        : Optional<BlujayTabTree::DeskFolderId> {};
    auto target_session = resolve_target_session();
    Optional<WebView::IsPrivate> import_private;
    Optional<String> import_session_key;
    if (target_session.is_private == WebView::IsPrivate::Yes || target_session.session_key.has_value()) {
        import_private = target_session.is_private;
        import_session_key = target_session.session_key;
    }

    size_t imported_tab_count = 0;
    size_t imported_folder_count = 0;
    Optional<BlujayTabTree::DeskFolderId> first_created_folder;
    QString first_folder_title;
    QPointer<Tab> first_imported_tab;

    auto add_deferred_subtree = [&](auto& self, BlujayMarkdownNode const& node, Tab* parent_tab) -> Tab* {
        if (!node.url.has_value())
            return nullptr;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            return nullptr;

        Optional<String> custom_title;
        if (!node.title.is_empty() && node.title != *node.url)
            custom_title = node.title;

        auto& tab = m_window.new_deferred_tab_from_url(*parsed_url, custom_title, BrowserWindow::TabLocation::after_current_tab(), import_private, import_session_key);
        if (!first_imported_tab)
            first_imported_tab = &tab;
        ++imported_tab_count;

        if (custom_title.has_value())
            m_tab_tree.set_custom_title(&tab, *custom_title);
        if (parent_tab)
            m_tab_tree.attach_child(&tab, parent_tab, BlujayTabTree::InsertPosition::Last);

        auto attach_children = [&](auto& recurse, Vector<BlujayMarkdownNode> const& children) -> void {
            for (auto const& child : children) {
                if (child.is_folder())
                    recurse(recurse, child.children);
                else
                    self(self, child, &tab);
            }
        };
        attach_children(attach_children, node.children);
        return &tab;
    };

    auto import_node_into = [&](auto& self, BlujayMarkdownNode const& node, Optional<BlujayTabTree::DeskFolderId> target_folder) -> void {
        if (node.is_folder()) {
            auto title = node.title.is_empty() ? MUST(String::from_utf8("Imported"sv)) : node.title;
            auto folder_mode = BlujayTabTree::FolderMode::Default;
            Optional<String> folder_session_key;
            if (target_session.is_explicit && target_folder == active_scope) {
                folder_mode = target_session.is_private == WebView::IsPrivate::Yes
                    ? BlujayTabTree::FolderMode::Private
                    : BlujayTabTree::FolderMode::Isolated;
                folder_session_key = import_session_key;
            }
            auto folder_id = m_tab_tree.create_empty_folder(title, folder_mode, AK::move(folder_session_key), target_folder);
            for (auto const& child : node.children)
                self(self, child, folder_id);
            m_tab_tree.prune_folder_if_empty(folder_id);
            if (m_tab_tree.has_folder(folder_id)) {
                ++imported_folder_count;
                if (!first_created_folder.has_value()) {
                    first_created_folder = folder_id;
                    first_folder_title = qstring_from_ak_string(title);
                }
            }
            return;
        }
        if (auto* root_tab = add_deferred_subtree(add_deferred_subtree, node, nullptr)) {
            if (target_folder.has_value())
                m_tab_tree.add_to_folder(root_tab, *target_folder, BlujayTabTree::InsertPosition::Last);
        }
    };

    for (auto const& item : parsed.items)
        import_node_into(import_node_into, item, active_scope);

    if (imported_tab_count == 0)
        return false;

    clear_pending_pasted_link();
    schedule_persist_tab_tree();

    // Keep the overlay open and show the newly added tabs/folders right on the Desk.
    if (m_is_editing)
        stop_editing();
    else
        rebuild_rows();

    set_active_pane(Pane::Desk, false);
    bool selected_imported = first_created_folder.has_value() && select_desk_folder(*first_created_folder);
    if (!selected_imported && first_imported_tab)
        select_desk_tab(first_imported_tab);

    if (active_scope.has_value()) {
        auto scope_title = display_title_for_desk_folder(*active_scope);
        show_toast(imported_tab_count == 1
                ? tr("Added 1 tab to “%1”").arg(scope_title)
                : tr("Added %1 tabs to “%2”").arg(imported_tab_count).arg(scope_title));
    } else if (imported_folder_count == 1 && !first_folder_title.isEmpty()) {
        show_toast(imported_tab_count == 1
                ? tr("Added 1 tab in “%1”").arg(first_folder_title)
                : tr("Added %1 tabs in “%2”").arg(imported_tab_count).arg(first_folder_title));
    } else if (imported_folder_count > 1) {
        show_toast(tr("Added %1 tabs in %2 folders").arg(imported_tab_count).arg(imported_folder_count));
    } else {
        show_toast(imported_tab_count == 1 ? tr("Added 1 tab to Desk") : tr("Added %1 tabs to Desk").arg(imported_tab_count));
    }
    return true;
}

Vector<BlujayMarkdownNode> BlujayOverlay::collect_desk_markdown_nodes(Optional<BlujayTabTree::DeskFolderId> scope_folder_id)
{
    auto live_tabs = all_window_tabs();
    auto recent_raw = tabs_by_recency_raw();

    auto entries = m_tab_tree.ordered_desk_entries(live_tabs, recent_raw, {
        .scope_folder_id = scope_folder_id,
        .respect_collapsed = false,
    });

    Vector<BlujayMarkdownNode> roots;
    Vector<size_t> path;
    for (auto const& entry : entries) {
        if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder) {
            append_markdown_node_at_depth(roots, path, entry.depth, {
                .title = ak_string_from_qstring(display_title_for_desk_folder(entry.folder_id)),
                .url = {},
                .children = {},
            });
            continue;
        }
        auto* tab = static_cast<Tab*>(entry.tab);
        if (!tab)
            continue;
        append_markdown_node_at_depth(roots, path, entry.depth, {
            .title = ak_string_from_qstring(display_title_for_tab(tab)),
            .url = tab->url().serialize(),
            .children = {},
        });
    }
    return roots;
}

Vector<BlujayMarkdownSection> BlujayOverlay::build_markdown_export_sections()
{
    Vector<BlujayMarkdownSection> sections;
    if (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
        sections.append({
            .heading = ak_string_from_qstring(display_title_for_desk_folder(*m_scoped_desk_folder_id)),
            .items = collect_desk_markdown_nodes(m_scoped_desk_folder_id),
        });
        return sections;
    }

    sections.append({
        .heading = MUST(String::from_utf8("Desk"sv)),
        .items = collect_desk_markdown_nodes(),
    });

    sections.append({
        .heading = MUST(String::from_utf8("Shelf"sv)),
        .items = collect_shelf_markdown_nodes(),
    });
    return sections;
}

Vector<BlujayMarkdownNode> BlujayOverlay::collect_shelf_markdown_nodes(Optional<String> folder_id)
{
    auto const& store = Application::bookmark_store();
    Vector<BlujayMarkdownNode> nodes;
    if (folder_id.has_value()) {
        auto folder = store.find_item_by_id(*folder_id);
        if (!folder.has_value() || !folder->is_folder())
            return nodes;
        nodes.ensure_capacity(folder->folder().children.size());
        for (auto const& child : folder->folder().children)
            nodes.append(shelf_item_to_markdown_node(child));
        return nodes;
    }

    auto const& root_items = store.root_items();
    nodes.ensure_capacity(root_items.size());
    for (auto const& item : root_items)
        nodes.append(shelf_item_to_markdown_node(item));
    return nodes;
}

void BlujayOverlay::copy_selected_as_markdown()
{
    Vector<BlujayMarkdownNode> nodes;
    String heading;

    if (m_active_pane == Pane::Shelf) {
        auto shelf_id = selected_shelf_id();
        if (shelf_id.isEmpty())
            return;
        auto item = Application::bookmark_store().find_item_by_id(ak_string_from_qstring(shelf_id));
        if (!item.has_value())
            return;
        nodes.append(shelf_item_to_markdown_node(*item));
    } else if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        heading = ak_string_from_qstring(display_title_for_desk_folder(*folder_id));
        nodes = collect_desk_markdown_nodes(folder_id);
    } else if (auto* tab = selected_tab()) {
        auto live_tabs = all_window_tabs();
        auto recent_raw = tabs_by_recency_raw();

        auto entries = m_tab_tree.ordered_entries(live_tabs, recent_raw, {
            .scope_root = tab,
            .respect_collapsed = false,
        });
        Vector<size_t> path;
        for (auto const& entry : entries) {
            auto* entry_tab = static_cast<Tab*>(entry.tab);
            if (!entry_tab)
                continue;
            append_markdown_node_at_depth(nodes, path, entry.depth, {
                .title = ak_string_from_qstring(display_title_for_tab(entry_tab)),
                .url = entry_tab->url().serialize(),
                .children = {},
            });
        }
    } else if (auto* item = active_list()->currentItem()) {
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::History) {
            nodes.append({
                .title = ak_string_from_qstring(item->data(ROW_TITLE_ROLE).toString()),
                .url = ak_string_from_qstring(item->data(ROW_URL_ROLE).toString()),
                .children = {},
            });
        }
    }

    auto markdown = export_blujay_markdown_nodes(nodes, heading);
    auto count = count_blujay_markdown_links(nodes);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    QGuiApplication::clipboard()->setText(qstring_from_ak_string(markdown));
    show_toast(count == 1 ? tr("Copied as Markdown") : tr("Copied %1 links as Markdown").arg(count));
}

void BlujayOverlay::export_markdown_to_clipboard()
{
    auto sections = build_markdown_export_sections();
    auto markdown = export_blujay_markdown(sections);
    auto count = count_blujay_markdown_links(sections);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    QGuiApplication::clipboard()->setText(qstring_from_ak_string(markdown));
    show_toast(count == 1 ? tr("Exported 1 link as Markdown") : tr("Exported %1 links as Markdown").arg(count));
}

void BlujayOverlay::save_markdown_to_file()
{
    auto sections = build_markdown_export_sections();
    auto markdown = export_blujay_markdown(sections);
    auto count = count_blujay_markdown_links(sections);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    auto default_name = QStringLiteral("blujay.md");
    if (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
        auto slug = display_title_for_desk_folder(*m_scoped_desk_folder_id).trimmed();
        slug.replace('/', '-');
        slug.replace('\\', '-');
        if (!slug.isEmpty())
            default_name = slug + QStringLiteral(".md");
    }

    close();
    auto file_path = QFileDialog::getSaveFileName(&m_window, tr("Export as Markdown"), default_name, tr("Markdown files (*.md);;All files (*)"));
    if (file_path.isEmpty())
        return;

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    auto utf8 = qstring_from_ak_string(markdown).toUtf8();
    if (file.write(utf8) != utf8.size()) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    file.close();
    show_toast(count == 1 ? tr("Saved 1 link to Markdown") : tr("Saved %1 links to Markdown").arg(count));
}

void BlujayOverlay::copy_shelf_as_markdown()
{
    auto nodes = collect_shelf_markdown_nodes();
    auto markdown = export_blujay_markdown_nodes(nodes, "Shelf"sv);
    auto count = count_blujay_markdown_links(nodes);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    QGuiApplication::clipboard()->setText(qstring_from_ak_string(markdown));
    show_toast(count == 1 ? tr("Copied 1 Shelf link as Markdown") : tr("Copied %1 Shelf links as Markdown").arg(count));
}

void BlujayOverlay::save_shelf_markdown_to_file(Optional<String> folder_id)
{
    auto const& store = Application::bookmark_store();
    String heading = "Shelf"_string;
    QString default_name = QStringLiteral("shelf.md");
    if (folder_id.has_value()) {
        auto folder = store.find_item_by_id(*folder_id);
        if (!folder.has_value() || !folder->is_folder())
            return;
        if (folder->folder().title.has_value() && !folder->folder().title->is_empty()) {
            heading = *folder->folder().title;
            default_name = sanitize_export_filename(qstring_from_ak_string(heading), QStringLiteral(".md"), default_name);
        }
    }

    auto nodes = collect_shelf_markdown_nodes(folder_id);
    auto markdown = export_blujay_markdown_nodes(nodes, heading);
    auto count = count_blujay_markdown_links(nodes);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    close();
    auto default_dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    auto initial_path = default_dir.isEmpty() ? default_name : (default_dir + QStringLiteral("/") + default_name);
    auto file_path = QFileDialog::getSaveFileName(&m_window, tr("Export Shelf as Markdown"), initial_path, tr("Markdown files (*.md);;All files (*)"));
    if (file_path.isEmpty())
        return;

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    auto utf8 = qstring_from_ak_string(markdown).toUtf8();
    if (file.write(utf8) != utf8.size()) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    file.close();
    show_toast(count == 1 ? tr("Saved 1 Shelf link to Markdown") : tr("Saved %1 Shelf links to Markdown").arg(count));
}

void BlujayOverlay::export_shelf_as_bookmarks_html(Optional<String> folder_id)
{
    auto const& store = Application::bookmark_store();
    Vector<BlujayBookmarkHtmlNode> nodes;
    QString default_name = QStringLiteral("bookmarks.html");

    if (folder_id.has_value()) {
        auto folder = store.find_item_by_id(*folder_id);
        if (!folder.has_value() || !folder->is_folder())
            return;
        if (folder->folder().title.has_value() && !folder->folder().title->is_empty())
            default_name = sanitize_export_filename(qstring_from_ak_string(*folder->folder().title), QStringLiteral(".html"), default_name);
        nodes.ensure_capacity(folder->folder().children.size());
        for (auto const& child : folder->folder().children)
            nodes.append(shelf_item_to_html_node(store, child));
    } else {
        auto const& root_items = store.root_items();
        nodes.ensure_capacity(root_items.size());
        for (auto const& item : root_items)
            nodes.append(shelf_item_to_html_node(store, item));
    }

    auto count = count_blujay_bookmarks_html_links(nodes);
    if (count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    auto html = export_blujay_bookmarks_html(nodes);
    close();
    auto default_dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    auto initial_path = default_dir.isEmpty() ? default_name : (default_dir + QStringLiteral("/") + default_name);
    auto file_path = QFileDialog::getSaveFileName(&m_window, tr("Export Shelf as Bookmarks HTML"), initial_path, tr("Bookmarks HTML (*.html);;All files (*)"));
    if (file_path.isEmpty())
        return;

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        show_toast(tr("Could not save HTML file"));
        return;
    }
    auto utf8 = qstring_from_ak_string(html).toUtf8();
    if (file.write(utf8) != utf8.size()) {
        show_toast(tr("Could not save HTML file"));
        return;
    }
    file.close();
    show_toast(count == 1 ? tr("Exported 1 Shelf item to HTML") : tr("Exported %1 Shelf items to HTML").arg(count));
}

template<typename AppendBookmark>
static void import_markdown_nodes_to_shelf_store(
    BookmarkStore& store,
    ReadonlySpan<BlujayMarkdownNode> nodes,
    Optional<String> const& target_folder_id,
    AppendBookmark const& append_bookmark,
    size_t& imported_links,
    Optional<String>& first_imported_id)
{
    for (auto const& node : nodes) {
        if (node.is_folder()) {
            if (count_blujay_markdown_links(node.children) == 0)
                continue;
            auto title = node.title.is_empty() ? "Imported"_string : node.title;
            Optional<String const&> parent_ref;
            if (target_folder_id.has_value())
                parent_ref = *target_folder_id;
            auto folder_id = store.add_folder(title, parent_ref);
            if (!first_imported_id.has_value())
                first_imported_id = folder_id;
            Optional<String> folder_opt = folder_id;
            import_markdown_nodes_to_shelf_store(store, node.children, folder_opt, append_bookmark, imported_links, first_imported_id);
            continue;
        }

        if (!node.url.has_value())
            continue;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            continue;

        Optional<String> title;
        if (!node.title.is_empty() && node.title != *node.url)
            title = node.title;

        auto item_id = append_bookmark(*parsed_url, title, {}, false, target_folder_id, true);
        if (item_id.has_value() && !first_imported_id.has_value())
            first_imported_id = item_id;
        ++imported_links;

        if (!node.children.is_empty())
            import_markdown_nodes_to_shelf_store(store, node.children, target_folder_id, append_bookmark, imported_links, first_imported_id);
    }
}

template<typename AppendBookmark>
static void import_html_nodes_to_shelf_store(
    BookmarkStore& store,
    ReadonlySpan<BlujayBookmarkHtmlNode> nodes,
    Optional<String> const& target_folder_id,
    AppendBookmark const& append_bookmark,
    size_t& imported_links,
    Optional<String>& first_imported_id)
{
    auto& favicon_store = Application::favicon_store(WebView::IsPrivate::No);

    for (auto const& node : nodes) {
        if (node.is_folder) {
            if (count_blujay_bookmarks_html_links(node.children) == 0)
                continue;
            auto title = (node.title.has_value() && !node.title->is_empty()) ? *node.title : "Imported"_string;
            Optional<String const&> parent_ref;
            if (target_folder_id.has_value())
                parent_ref = *target_folder_id;
            auto folder_id = store.add_folder(title, parent_ref);
            if (!first_imported_id.has_value())
                first_imported_id = folder_id;
            Optional<String> folder_opt = folder_id;
            import_html_nodes_to_shelf_store(store, node.children, folder_opt, append_bookmark, imported_links, first_imported_id);
            continue;
        }

        if (!node.url.has_value())
            continue;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            continue;

        Optional<String> favicon_hash;
        bool load_cached_favicon = true;
        if (node.favicon_base64_png.has_value()) {
            if (auto decoded = decode_base64(*node.favicon_base64_png); !decoded.is_error() && !decoded.value().is_empty()) {
                if (auto hash = favicon_store.add_favicon(decoded.release_value()); hash.has_value()) {
                    favicon_hash = hash.release_value();
                    load_cached_favicon = false;
                }
            }
        }

        auto item_id = append_bookmark(*parsed_url, node.title, favicon_hash, false, target_folder_id, load_cached_favicon);
        if (item_id.has_value() && !first_imported_id.has_value())
            first_imported_id = item_id;
        ++imported_links;
    }
}

template<typename AppendBookmark>
static void import_shelf_content(
    BookmarkStore& store,
    StringView content,
    bool prefer_html,
    Optional<String> target_folder_id,
    AppendBookmark const& append_bookmark,
    size_t& imported_links,
    Optional<String>& first_imported_id)
{
    if (prefer_html || looks_like_blujay_bookmarks_html(content)) {
        auto nodes = parse_blujay_bookmarks_html(content);
        if (count_blujay_bookmarks_html_links(nodes) > 0) {
            Optional<String> destination = target_folder_id;
            // When importing HTML at the Shelf root with multiple top-level items, group them in an "Imported" folder
            // so existing top-level Shelf items and 1-9 shortcuts stay undisturbed.
            if (!destination.has_value() && !(nodes.size() == 1 && nodes[0].is_folder)) {
                auto wrapper_id = store.add_folder("Imported"_string);
                first_imported_id = wrapper_id;
                destination = wrapper_id;
            }
            import_html_nodes_to_shelf_store(store, nodes, destination, append_bookmark, imported_links, first_imported_id);
        }
        return;
    }

    auto parsed = parse_blujay_markdown_import(content);
    if (!parsed.items.is_empty())
        import_markdown_nodes_to_shelf_store(store, parsed.items, target_folder_id, append_bookmark, imported_links, first_imported_id);
}

void BlujayOverlay::import_shelf_from_file(Optional<String> target_folder_id)
{
    close();
    auto file_path = QFileDialog::getOpenFileName(
        &m_window,
        tr("Import to Shelf"),
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
        tr("Bookmarks & Markdown (*.html *.htm *.md *.markdown *.txt);;Bookmarks HTML (*.html *.htm);;Markdown (*.md *.markdown *.txt);;All files (*)"));
    if (file_path.isEmpty())
        return;

    QFile file(file_path);
    if (!file.open(QIODevice::ReadOnly)) {
        show_toast(tr("Could not read file"));
        return;
    }
    auto content = ak_string_from_qstring(QString::fromUtf8(file.readAll()));
    file.close();

    auto& store = Application::bookmark_store();
    if (target_folder_id.has_value()) {
        auto folder = store.find_item_by_id(*target_folder_id);
        if (!folder.has_value() || !folder->is_folder())
            target_folder_id.clear();
    }

    auto append_bookmark = [&](URL::URL const& url, Optional<String> const& title, Optional<String> const& favicon_hash, bool favicon_is_site_fallback, Optional<String> const& parent_id, bool load_cached_favicon) {
        return append_bookmark_to_shelf_store(store, url, title, favicon_hash, favicon_is_site_fallback, parent_id, {}, load_cached_favicon);
    };

    size_t imported_links = 0;
    Optional<String> first_imported_id;
    bool prefer_html = file_path.endsWith(QStringLiteral(".html"), Qt::CaseInsensitive)
        || file_path.endsWith(QStringLiteral(".htm"), Qt::CaseInsensitive);
    import_shelf_content(store, content, prefer_html, target_folder_id, append_bookmark, imported_links, first_imported_id);

    if (imported_links == 0) {
        show_toast(tr("No importable links found"));
        return;
    }

    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);

    open(Mode::CurrentTab, Focus::Commands);
    set_active_pane(Pane::Shelf, false);
    rebuild_rows();
    if (first_imported_id.has_value())
        select_shelf_item(qstring_from_ak_string(*first_imported_id));
    show_toast(imported_links == 1 ? tr("Imported 1 item to Shelf") : tr("Imported %1 items to Shelf").arg(imported_links));
}

void BlujayOverlay::import_shelf_from_clipboard_markdown(Optional<String> target_folder_id)
{
    auto raw_text = QGuiApplication::clipboard()->text();
    if (raw_text.trimmed().isEmpty()) {
        show_toast(tr("Clipboard is empty"));
        return;
    }

    auto content = ak_string_from_qstring(raw_text);
    auto& store = Application::bookmark_store();
    if (target_folder_id.has_value()) {
        auto folder = store.find_item_by_id(*target_folder_id);
        if (!folder.has_value() || !folder->is_folder())
            target_folder_id.clear();
    }

    auto append_bookmark = [&](URL::URL const& url, Optional<String> const& title, Optional<String> const& favicon_hash, bool favicon_is_site_fallback, Optional<String> const& parent_id, bool load_cached_favicon) {
        return append_bookmark_to_shelf_store(store, url, title, favicon_hash, favicon_is_site_fallback, parent_id, {}, load_cached_favicon);
    };

    size_t imported_links = 0;
    Optional<String> first_imported_id;
    import_shelf_content(store, content, false, target_folder_id, append_bookmark, imported_links, first_imported_id);

    if (imported_links == 0) {
        show_toast(tr("No importable links found"));
        return;
    }

    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);

    set_active_pane(Pane::Shelf, false);
    rebuild_rows();
    if (first_imported_id.has_value())
        select_shelf_item(qstring_from_ak_string(*first_imported_id));
    show_toast(imported_links == 1 ? tr("Imported 1 item to Shelf") : tr("Imported %1 items to Shelf").arg(imported_links));
}

template<typename AppendBookmark>
static void import_browser_nodes_to_shelf_store(
    BookmarkStore& store,
    ReadonlySpan<WebView::ImportedBookmarkNode> nodes,
    Optional<String> const& target_folder_id,
    AppendBookmark const& append_bookmark,
    size_t& imported_links,
    Optional<String>& first_imported_id)
{
    for (auto const& node : nodes) {
        if (node.is_folder) {
            if (WebView::count_imported_bookmarks(node.children) == 0)
                continue;
            auto title = node.title.is_empty() ? "Imported"_string : node.title;
            Optional<String const&> parent_ref;
            if (target_folder_id.has_value())
                parent_ref = *target_folder_id;
            auto folder_id = store.add_folder(title, parent_ref);
            if (!first_imported_id.has_value())
                first_imported_id = folder_id;
            Optional<String> folder_opt = folder_id;
            import_browser_nodes_to_shelf_store(store, node.children, folder_opt, append_bookmark, imported_links, first_imported_id);
            continue;
        }

        if (!node.url.has_value())
            continue;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            continue;

        Optional<String> title = node.title.is_empty() ? Optional<String> {} : Optional<String> { node.title };
        auto item_id = append_bookmark(*parsed_url, title, Optional<String> {}, false, target_folder_id, true);
        if (item_id.has_value() && !first_imported_id.has_value())
            first_imported_id = item_id;
        ++imported_links;
    }
}

void BlujayOverlay::import_from_browser(Optional<String> target_folder_id)
{
    auto* hub = HubConnection::the_if_connected();
    if (!hub)
        return;

    auto profiles_json = hub->discover_importable_browsers();
    auto profiles = WebView::parse_importable_profiles_json(profiles_json);

    auto colors = m_colors;
    BlujayBrowserImportDialog dialog(AK::move(profiles), colors, &m_window);
    if (dialog.exec() != QDialog::Accepted)
        return;

    auto request = dialog.selected_request();
    if (!request.has_value())
        return;

    auto result_json = hub->import_browser_data(WebView::serialize_browser_import_request_json(*request));
    auto result = WebView::parse_browser_import_result_json(result_json);

    size_t imported_bookmarks = 0;
    Optional<String> first_imported_id;

    if (request->import_bookmarks && !result.bookmarks.is_empty()) {
        auto& store = Application::bookmark_store();
        if (target_folder_id.has_value()) {
            auto folder = store.find_item_by_id(*target_folder_id);
            if (!folder.has_value() || !folder->is_folder())
                target_folder_id.clear();
        }

        auto append_bookmark = [&](URL::URL const& url, Optional<String> const& title, Optional<String> const& favicon_hash, bool favicon_is_site_fallback, Optional<String> const& parent_id, bool load_cached_favicon) {
            return append_bookmark_to_shelf_store(store, url, title, favicon_hash, favicon_is_site_fallback, parent_id, {}, load_cached_favicon);
        };

        Optional<String> destination = target_folder_id;
        // Group root imports under "Imported from <Browser>" so top-level 1-9 Shelf shortcuts stay clean.
        if (!destination.has_value()) {
            auto folder_title = request->browser_name.is_empty()
                ? "Imported"_string
                : MUST(String::formatted("Imported from {}", request->browser_name));
            auto wrapper_id = store.add_folder(folder_title);
            first_imported_id = wrapper_id;
            destination = wrapper_id;
        }

        import_browser_nodes_to_shelf_store(store, result.bookmarks, destination, append_bookmark, imported_bookmarks, first_imported_id);
        if (target_folder_id.has_value())
            m_collapsed_shelf_folders.remove(*target_folder_id);
    }

    if (isVisible()) {
        set_active_pane(Pane::Shelf, false);
        rebuild_rows();
        if (first_imported_id.has_value())
            select_shelf_item(qstring_from_ak_string(*first_imported_id));
    }

    auto browser_q = qstring_from_ak_string(request->browser_name);
    QStringList parts;
    if (imported_bookmarks > 0)
        parts << (imported_bookmarks == 1 ? tr("1 bookmark") : tr("%1 bookmarks").arg(imported_bookmarks));
    if (result.imported_cookies_count > 0)
        parts << (result.imported_cookies_count == 1 ? tr("1 cookie") : tr("%1 cookies").arg(result.imported_cookies_count));

    if (!parts.isEmpty()) {
        auto summary = tr("Imported %1 from %2").arg(parts.join(tr(" & ")), browser_q);
        if (result.skipped_encrypted_cookies > 0)
            summary += tr(" (%1 encrypted cookies skipped)").arg(result.skipped_encrypted_cookies);
        show_toast(summary);
    } else if (result.warning.has_value()) {
        show_toast(qstring_from_ak_string(*result.warning));
    } else {
        show_toast(tr("No bookmarks or cookies found to import"));
    }
}

}
