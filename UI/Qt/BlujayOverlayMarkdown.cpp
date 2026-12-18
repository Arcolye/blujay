/*
 * Blujay: Markdown export and paste-import integration for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibURL/Parser.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayMarkdown.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>

#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QListWidgetItem>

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
    node.title = folder.title.value_or(MUST(String::from_utf8("Untitled folder"sv)));
    node.children.ensure_capacity(folder.children.size());
    for (auto const& child : folder.children)
        node.children.append(shelf_item_to_markdown_node(child));
    return node;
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

    auto active_scope = (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id))
        ? m_task_scope_folder_id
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
    if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        sections.append({
            .heading = ak_string_from_qstring(display_title_for_desk_folder(*m_task_scope_folder_id)),
            .items = collect_desk_markdown_nodes(m_task_scope_folder_id),
        });
        return sections;
    }

    sections.append({
        .heading = MUST(String::from_utf8("Desk"sv)),
        .items = collect_desk_markdown_nodes(),
    });

    Vector<BlujayMarkdownNode> shelf_nodes;
    auto const& root_items = Application::bookmark_store().root_items();
    shelf_nodes.ensure_capacity(root_items.size());
    for (auto const& item : root_items)
        shelf_nodes.append(shelf_item_to_markdown_node(item));
    sections.append({
        .heading = MUST(String::from_utf8("Shelf"sv)),
        .items = AK::move(shelf_nodes),
    });
    return sections;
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
    show_toast(count == 1 ? tr("Copied as Markdown") : tr("Copied %1 tabs as Markdown").arg(count));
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
    show_toast(count == 1 ? tr("Exported 1 tab as Markdown") : tr("Exported %1 tabs as Markdown").arg(count));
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

    auto default_name = QStringLiteral("blujay-tabs.md");
    if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        auto slug = display_title_for_desk_folder(*m_task_scope_folder_id).trimmed();
        slug.replace('/', '-');
        slug.replace('\\', '-');
        if (!slug.isEmpty())
            default_name = slug + QStringLiteral(".md");
    }

    close();
    auto file_path = QFileDialog::getSaveFileName(&m_window, tr("Export Tabs as Markdown"), default_name, tr("Markdown files (*.md);;All files (*)"));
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
    show_toast(count == 1 ? tr("Saved 1 tab to Markdown") : tr("Saved %1 tabs to Markdown").arg(count));
}

}
