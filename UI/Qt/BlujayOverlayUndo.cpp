/*
 * Blujay: close-tab/folder/branch capture and unified undo stack for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/TemporaryChange.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QListWidgetItem>

namespace Ladybird {

namespace {

constexpr size_t MAX_UNDO_STACK_SIZE = 32;

struct FoundShelfItemLocation {
    BookmarkItem item;
    Optional<String> parent_folder_id;
    size_t index { 0 };
};

Optional<FoundShelfItemLocation> find_shelf_item_location(Vector<BookmarkItem> const& items, StringView target_id, Optional<String> const& parent_folder_id = {})
{
    for (size_t i = 0; i < items.size(); ++i) {
        auto const& item = items[i];
        if (item.id == target_id)
            return FoundShelfItemLocation { item, parent_folder_id, i };
        if (item.is_folder()) {
            if (auto found = find_shelf_item_location(item.folder().children, target_id, item.id); found.has_value())
                return found;
        }
    }
    return {};
}

String restore_shelf_item_recursive(BookmarkStore& store, BookmarkItem const& item, Optional<String> const& parent_folder_id, Optional<size_t> target_index = {})
{
    Optional<String const&> parent_ref;
    if (parent_folder_id.has_value())
        parent_ref = *parent_folder_id;

    auto current_list_size = [&]() -> size_t {
        if (parent_folder_id.has_value()) {
            if (auto parent = store.find_item_by_id(*parent_folder_id); parent.has_value() && parent->is_folder())
                return parent->folder().children.size();
        }
        return store.root_items().size();
    };

    if (item.is_folder()) {
        auto const& folder = item.folder();
        auto new_folder_id = store.add_folder(folder.title, parent_ref);
        if (target_index.has_value()) {
            auto count = current_list_size();
            if (count > 0 && *target_index < count - 1)
                store.move_item(new_folder_id, parent_ref, *target_index);
        }
        for (auto const& child : folder.children)
            restore_shelf_item_recursive(store, child, new_folder_id);
        return new_folder_id;
    }

    auto const& bookmark = item.bookmark();
    store.add_bookmark(bookmark.url, bookmark.title, bookmark.favicon_hash, parent_ref);
    String new_id;
    if (parent_folder_id.has_value()) {
        if (auto parent = store.find_item_by_id(*parent_folder_id); parent.has_value() && parent->is_folder() && !parent->folder().children.is_empty())
            new_id = parent->folder().children.last().id;
    } else if (!store.root_items().is_empty()) {
        new_id = store.root_items().last().id;
    }
    if (!new_id.is_empty() && target_index.has_value()) {
        auto count = current_list_size();
        if (count > 0 && *target_index < count - 1)
            store.move_item(new_id, parent_ref, *target_index);
    }
    return new_id;
}

}

Optional<WebView::SessionHistorySnapshot> BlujayOverlay::capture_tab_history_for_undo(Tab const& tab) const
{
    if (tab.is_loaded())
        return tab.view().session_history_snapshot();
    if (auto session_tab_id = tab.session_tab_id(); session_tab_id.has_value())
        return m_window.session().load_tab_history(*session_tab_id);
    return {};
}

Optional<size_t> BlujayOverlay::capture_dissolving_ancestors_for_undo(UndoClosedTabs& undo_entry, Optional<BlujayTabTree::DeskFolderId> start_folder, size_t closing_tab_count, Vector<void*> const& live_tabs) const
{
    Vector<BlujayTabTree::DeskFolderId> dissolving;
    Optional<BlujayTabTree::DeskFolderId> cursor = start_folder;
    while (cursor.has_value() && m_tab_tree.has_folder(*cursor)) {
        if (m_tab_tree.folder_tabs_preorder(*cursor, live_tabs).size() > closing_tab_count)
            break;
        dissolving.append(*cursor);
        cursor = m_tab_tree.parent_folder_of(*cursor);
    }
    undo_entry.external_parent_folder_id = cursor;
    if (dissolving.is_empty())
        return {};

    dissolving.reverse();
    Optional<size_t> parent_snap_idx;
    for (auto anc_id : dissolving) {
        size_t idx = undo_entry.folders.size();
        undo_entry.folders.append({
            .original_id = anc_id,
            .parent_folder_snapshot_index = parent_snap_idx,
            .title = m_tab_tree.folder_title(anc_id).value_or(String {}),
            .is_collapsed = m_tab_tree.is_folder_collapsed(anc_id),
            .own_mode = m_tab_tree.own_folder_mode(anc_id),
            .own_session_key = m_tab_tree.own_folder_session_key(anc_id),
        });
        parent_snap_idx = idx;
    }
    return parent_snap_idx;
}

void BlujayOverlay::push_undo_entry(UndoEntry entry)
{
    m_undo_stack.append(AK::move(entry));
    if (m_undo_stack.size() > MAX_UNDO_STACK_SIZE)
        m_undo_stack.remove(0);
    if (isVisible())
        update_hint();
}

void BlujayOverlay::consume_session_closed_tabs(ReadonlySpan<URL::URL> restored_urls)
{
    if (restored_urls.is_empty())
        return;

    auto& session = m_window.session();
    auto recent_units = session.recently_closed_units(max(restored_urls.size() * 2, static_cast<size_t>(16)));
    HashTable<SessionWindowId> consumed_ids;
    bool consumed_any = false;
    for (auto const& url : restored_urls) {
        for (auto const& unit : recent_units) {
            if (unit.was_window || unit.tab_count != 1 || consumed_ids.contains(unit.id))
                continue;
            if (unit.active_url != url)
                continue;
            consumed_ids.set(unit.id);
            (void)session.take_closed_unit(unit.id);
            consumed_any = true;
            break;
        }
    }
    if (consumed_any)
        Application::the().update_reopen_recently_closed_actions();
}

void BlujayOverlay::close_tab(Tab* tab)
{
    if (!tab)
        return;
    tab->request_close();
}

void BlujayOverlay::close_desk_folder(BlujayTabTree::DeskFolderId folder_id)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto all_tabs = all_window_tabs();
    auto ordered_all = m_tab_tree.folder_tabs_preorder(folder_id, all_tabs);
    if (ordered_all.is_empty())
        return;

    auto parent_folder = m_tab_tree.parent_folder_of(folder_id);
    bool was_scoped_in_subtree = m_task_scope_folder_id.has_value()
        && (*m_task_scope_folder_id == folder_id || m_tab_tree.is_folder_ancestor(folder_id, *m_task_scope_folder_id));

    bool const is_private_folder = m_tab_tree.is_folder_private(folder_id);
    if (is_private_folder) {
        Vector<QPointer<Tab>> leaves_first;
        for (auto* raw_tab : m_tab_tree.folder_tabs_leaves_first(folder_id))
            leaves_first.append(static_cast<Tab*>(raw_tab));
        {
            TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
            for (auto const& target : leaves_first) {
                if (target)
                    close_tab(target);
            }
        }
        if (was_scoped_in_subtree && (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id)))
            set_task_scope_folder(parent_folder.has_value() && m_tab_tree.has_folder(*parent_folder) ? parent_folder : Optional<BlujayTabTree::DeskFolderId> {});
        show_toast(tr("Closed private folder"));
        return;
    }

    auto folder_title = m_tab_tree.folder_title(folder_id).value_or(String {});

    UndoClosedTabs undo_entry;
    undo_entry.original_folder_id = folder_id;
    undo_entry.folder_title = folder_title;
    undo_entry.folder_mode = m_tab_tree.own_folder_mode(folder_id);
    undo_entry.session_key = m_tab_tree.folder_session_key(folder_id);
    undo_entry.folder_collapsed = m_tab_tree.is_folder_collapsed(folder_id);
    undo_entry.was_scoped = was_scoped_in_subtree;
    undo_entry.closed_whole_folder = true;

    // Record any enclosing ancestors that will also dissolve because folder_id contains all of their live tabs.
    auto parent_snap_idx = capture_dissolving_ancestors_for_undo(undo_entry, parent_folder, ordered_all.size(), all_tabs);
    auto surviving_parent = undo_entry.external_parent_folder_id;

    // Walk folder_id and its non-private descendant folders top-down, capturing folder snapshots and tab entries.
    struct PendingTab {
        void* raw_tab { nullptr };
        Optional<size_t> folder_snap_idx;
    };
    Vector<PendingTab> ordered_non_private;

    auto collect_subtree = [&](auto& self, BlujayTabTree::DeskFolderId current_id, Optional<size_t> parent_idx) -> void {
        if (m_tab_tree.is_folder_private(current_id))
            return;
        size_t my_idx = undo_entry.folders.size();
        undo_entry.folders.append({
            .original_id = current_id,
            .parent_folder_snapshot_index = parent_idx,
            .title = m_tab_tree.folder_title(current_id).value_or(String {}),
            .is_collapsed = m_tab_tree.is_folder_collapsed(current_id),
            .own_mode = m_tab_tree.own_folder_mode(current_id),
            .own_session_key = m_tab_tree.own_folder_session_key(current_id),
        });
        for (auto* root_tab : m_tab_tree.direct_folder_root_tabs(current_id)) {
            auto branch = m_tab_tree.subtree_preorder(root_tab, all_tabs);
            for (size_t i = 0; i < branch.size(); ++i) {
                auto* tab = static_cast<Tab*>(branch[i]);
                if (!tab || tab->is_private() == WebView::IsPrivate::Yes)
                    continue;
                ordered_non_private.append({
                    .raw_tab = branch[i],
                    .folder_snap_idx = (i == 0) ? Optional<size_t> { my_idx } : Optional<size_t> {},
                });
            }
        }
        for (auto child_id : m_tab_tree.direct_child_folders(current_id))
            self(self, child_id, my_idx);
    };
    collect_subtree(collect_subtree, folder_id, parent_snap_idx);

    HashMap<void*, size_t> index_of_tab;
    for (size_t i = 0; i < ordered_non_private.size(); ++i)
        index_of_tab.set(ordered_non_private[i].raw_tab, i);

    auto recency = tabs_by_recency();
    for (size_t i = 0; i < recency.size(); ++i) {
        if (index_of_tab.contains(recency[i])) {
            undo_entry.recency_index = i;
            break;
        }
    }

    Vector<QPointer<Tab>> ordered_pointers;
    ordered_pointers.ensure_capacity(ordered_non_private.size());
    for (auto const& entry : ordered_non_private) {
        auto* tab = static_cast<Tab*>(entry.raw_tab);
        ordered_pointers.append(tab);

        Optional<size_t> parent_snapshot_index;
        if (auto* parent = m_tab_tree.parent_of(entry.raw_tab))
            parent_snapshot_index = index_of_tab.get(parent).copy();

        undo_entry.tabs.append({
            .url = tab->url(),
            .history = capture_tab_history_for_undo(*tab),
            .custom_title = m_tab_tree.custom_title(entry.raw_tab),
            .is_collapsed = m_tab_tree.is_collapsed(entry.raw_tab),
            .was_active = (tab == m_window.current_tab()),
            .parent_snapshot_index = parent_snapshot_index,
            .folder_snapshot_index = entry.folder_snap_idx,
            .session_key = tab->session_key(),
        });
    }

    Vector<QPointer<Tab>> leaves_first;
    for (auto* raw_tab : m_tab_tree.folder_tabs_leaves_first(folder_id))
        leaves_first.append(static_cast<Tab*>(raw_tab));

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        for (auto const& target : leaves_first) {
            if (target)
                close_tab(target);
        }
    }

    if (was_scoped_in_subtree && (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id)))
        set_task_scope_folder(surviving_parent.has_value() && m_tab_tree.has_folder(*surviving_parent) ? surviving_parent : Optional<BlujayTabTree::DeskFolderId> {});

    if (ordered_pointers.is_empty()) {
        show_toast(tr("Closed folder"));
        return;
    }

    // If any tab stayed open (e.g. a beforeunload confirmation), keep only the tabs that actually closed.
    bool closed_any = false;
    bool all_closed = true;
    for (auto const& ptr : ordered_pointers) {
        if (ptr && is_live_desk_tab(ptr))
            all_closed = false;
        else
            closed_any = true;
    }
    if (!closed_any)
        return;

    if (!all_closed) {
        UndoClosedTabs filtered;
        filtered.existing_folder_id = folder_id;
        filtered.closed_whole_folder = false;
        HashMap<size_t, size_t> remapped_indices;
        for (size_t i = 0; i < ordered_pointers.size(); ++i) {
            if (ordered_pointers[i] && is_live_desk_tab(ordered_pointers[i]))
                continue;
            auto snapshot = AK::move(undo_entry.tabs[i]);
            snapshot.folder_snapshot_index.clear();
            if (snapshot.parent_snapshot_index.has_value()) {
                if (auto remapped = remapped_indices.get(*snapshot.parent_snapshot_index); remapped.has_value())
                    snapshot.parent_snapshot_index = *remapped;
                else
                    snapshot.parent_snapshot_index.clear();
            }
            remapped_indices.set(i, filtered.tabs.size());
            filtered.tabs.append(AK::move(snapshot));
        }
        if (!filtered.tabs.is_empty())
            push_undo_entry(AK::move(filtered));
        return;
    }

    push_undo_entry(AK::move(undo_entry));
    show_toast(tr("Closed folder — press U to undo"));
}

void BlujayOverlay::close_selected_tab()
{
    if (m_active_pane == Pane::Shelf) {
        if (auto shelf_id = selected_shelf_id(); !shelf_id.isEmpty()) {
            auto row = m_shelf_rows->currentRow();
            auto id = ak_string_from_qstring(shelf_id);
            auto& store = Application::bookmark_store();
            if (auto located = find_shelf_item_location(store.root_items(), id); located.has_value()) {
                auto session = m_shelf_folder_sessions.get(id).value_or(ShelfFolderSession {});
                push_undo_entry(UndoRemovedShelfItem {
                    .item = AK::move(located->item),
                    .parent_folder_id = AK::move(located->parent_folder_id),
                    .index = located->index,
                    .session = AK::move(session),
                });
            }
            if (m_shelf_folder_sessions.remove(id))
                persist_shelf_state();
            store.remove_item(id);
            rebuild_rows();
            select_row(m_shelf_rows, qMin(row, m_shelf_rows->count() - 1));
            if (!m_shelf_rows->currentItem())
                move_selection(-1);
            show_toast(tr("Removed from Shelf — press U to undo"));
        }
        return;
    }
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        close_desk_folder(*folder_id);
        return;
    }
    close_tab(selected_tab());
}

void BlujayOverlay::close_selected_branch()
{
    if (m_active_pane != Pane::Desk) {
        close_selected_tab();
        return;
    }
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        close_desk_folder(*folder_id);
        return;
    }
    if (!nested_tabs_enabled()) {
        close_selected_tab();
        return;
    }
    auto* root = selected_tab();
    if (!root)
        return;
    if (!m_tab_tree.has_children(root)) {
        close_tab(root);
        return;
    }

    auto all_tabs = all_window_tabs();
    auto ordered = m_tab_tree.subtree_preorder(root, all_tabs);
    if (ordered.is_empty())
        return;

    if (root->is_private() == WebView::IsPrivate::Yes) {
        Vector<QPointer<Tab>> targets;
        for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
            targets.append(static_cast<Tab*>(raw_tab));
        {
            TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
            for (auto const& target : targets) {
                if (target)
                    close_tab(target);
            }
        }
        show_toast(tr("Closed private tabs"));
        return;
    }

    UndoClosedTabs undo_entry;
    undo_entry.external_parent_tab = parent_tab_of(root);
    undo_entry.existing_folder_id = m_tab_tree.folder_of(root);
    undo_entry.session_key = root->session_key();
    if (undo_entry.existing_folder_id.has_value()) {
        if (capture_dissolving_ancestors_for_undo(undo_entry, undo_entry.existing_folder_id, ordered.size(), all_tabs).has_value()) {
            undo_entry.original_folder_id = undo_entry.existing_folder_id;
            undo_entry.folder_title = m_tab_tree.folder_title(*undo_entry.existing_folder_id);
            undo_entry.folder_mode = m_tab_tree.own_folder_mode(*undo_entry.existing_folder_id);
            undo_entry.folder_collapsed = m_tab_tree.is_folder_collapsed(*undo_entry.existing_folder_id);
            undo_entry.was_scoped = (m_task_scope_folder_id == undo_entry.existing_folder_id);
        }
    }

    HashMap<void*, size_t> index_of_tab;
    for (size_t i = 0; i < ordered.size(); ++i)
        index_of_tab.set(ordered[i], i);

    auto recency = tabs_by_recency();
    for (size_t i = 0; i < recency.size(); ++i) {
        if (index_of_tab.contains(recency[i])) {
            undo_entry.recency_index = i;
            break;
        }
    }

    Vector<QPointer<Tab>> ordered_pointers;
    ordered_pointers.ensure_capacity(ordered.size());
    for (auto* raw_tab : ordered) {
        auto* tab = static_cast<Tab*>(raw_tab);
        ordered_pointers.append(tab);

        Optional<size_t> parent_snapshot_index;
        if (auto* parent = m_tab_tree.parent_of(raw_tab))
            parent_snapshot_index = index_of_tab.get(parent).copy();

        undo_entry.tabs.append({
            .url = tab->url(),
            .history = capture_tab_history_for_undo(*tab),
            .custom_title = m_tab_tree.custom_title(raw_tab),
            .is_collapsed = m_tab_tree.is_collapsed(raw_tab),
            .was_active = (tab == m_window.current_tab()),
            .parent_snapshot_index = parent_snapshot_index,
            .folder_snapshot_index = (!parent_snapshot_index.has_value() && !undo_entry.folders.is_empty())
                ? Optional<size_t> { undo_entry.folders.size() - 1 }
                : Optional<size_t> {},
            .session_key = tab->session_key(),
        });
    }

    Vector<QPointer<Tab>> targets;
    for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
        targets.append(static_cast<Tab*>(raw_tab));

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        for (auto const& target : targets) {
            if (target)
                close_tab(target);
        }
    }

    size_t closed_count = 0;
    for (auto const& ptr : ordered_pointers) {
        if (!ptr || !is_live_desk_tab(ptr))
            ++closed_count;
    }
    if (closed_count == 0)
        return;

    if (closed_count == ordered_pointers.size()) {
        push_undo_entry(AK::move(undo_entry));
        show_toast(tr("Closed %1 tabs — press U to undo").arg(static_cast<int>(closed_count)));
    }
}

void BlujayOverlay::undo()
{
    while (!m_undo_stack.is_empty()) {
        auto entry = m_undo_stack.take_last();
        bool handled = entry.visit(
            [&](UndoClosedTabs& closed) -> bool {
                if (closed.tabs.is_empty())
                    return false;

                TemporaryChange restoring(m_is_restoring_undo, true);
                Vector<Tab*> restored_tabs;
                Vector<URL::URL> restored_urls;
                restored_tabs.ensure_capacity(closed.tabs.size());
                restored_urls.ensure_capacity(closed.tabs.size());
                Tab* tab_to_activate = nullptr;

                for (auto& snapshot : closed.tabs) {
                    auto const& tab_session_key = snapshot.session_key.has_value() ? snapshot.session_key : closed.session_key;
                    auto& tab = m_window.create_new_tab(Web::HTML::ActivateTab::No, BrowserWindow::TabLocation::end(), {}, WebView::IsPrivate::No, tab_session_key);
                    if (!snapshot.history.has_value() || tab.view().restore_session_history_from_snapshot(snapshot.history.release_value()).is_error())
                        tab.navigate(snapshot.url);
                    restored_tabs.append(&tab);
                    restored_urls.append(snapshot.url);
                    if (snapshot.was_active && !tab_to_activate)
                        tab_to_activate = &tab;
                }

                consume_session_closed_tabs(restored_urls.span());

                Vector<void*> folder_roots;
                for (size_t i = 0; i < restored_tabs.size(); ++i) {
                    auto* tab = restored_tabs[i];
                    auto const& snapshot = closed.tabs[i];
                    if (snapshot.parent_snapshot_index.has_value() && *snapshot.parent_snapshot_index < restored_tabs.size()) {
                        auto* parent = restored_tabs[*snapshot.parent_snapshot_index];
                        m_tab_tree.attach_child(tab, parent, BlujayTabTree::InsertPosition::Last);
                        if (auto* trail = m_window.blujay_history_trail())
                            trail->did_open_child_tab(*tab, *parent);
                    } else {
                        folder_roots.append(tab);
                    }
                    if (snapshot.custom_title.has_value())
                        m_tab_tree.set_custom_title(tab, snapshot.custom_title);
                    if (snapshot.is_collapsed)
                        m_tab_tree.set_collapsed(tab, true);
                }

                Optional<BlujayTabTree::DeskFolderId> restored_folder_id;
                HashMap<BlujayTabTree::DeskFolderId, BlujayTabTree::DeskFolderId> remapped_folder_ids;

                auto restore_folder_hierarchy = [&]() {
                    Vector<BlujayTabTree::DeskFolderId> created_ids;
                    created_ids.ensure_capacity(closed.folders.size());
                    Optional<BlujayTabTree::DeskFolderId> external_parent;
                    if (closed.external_parent_folder_id.has_value() && m_tab_tree.has_folder(*closed.external_parent_folder_id))
                        external_parent = *closed.external_parent_folder_id;

                    for (size_t i = 0; i < closed.folders.size(); ++i) {
                        auto const& f = closed.folders[i];
                        Optional<BlujayTabTree::DeskFolderId> parent_id = external_parent;
                        if (f.parent_folder_snapshot_index.has_value() && *f.parent_folder_snapshot_index < created_ids.size())
                            parent_id = created_ids[*f.parent_folder_snapshot_index];
                        auto new_id = m_tab_tree.create_empty_folder(f.title, f.own_mode, f.own_session_key, parent_id);
                        m_tab_tree.set_folder_collapsed(new_id, f.is_collapsed);
                        created_ids.append(new_id);
                        if (f.original_id != 0)
                            remapped_folder_ids.set(f.original_id, new_id);
                        if (closed.original_folder_id.has_value() && f.original_id == *closed.original_folder_id)
                            restored_folder_id = new_id;
                    }
                    for (size_t i = 0; i < restored_tabs.size(); ++i) {
                        auto const& snapshot = closed.tabs[i];
                        if (!snapshot.parent_snapshot_index.has_value() && snapshot.folder_snapshot_index.has_value() && *snapshot.folder_snapshot_index < created_ids.size())
                            m_tab_tree.add_to_folder(restored_tabs[i], created_ids[*snapshot.folder_snapshot_index], BlujayTabTree::InsertPosition::Last);
                    }
                    // Prune any empty folders bottom-up (e.g., a subfolder that only held Private tabs).
                    for (size_t i = created_ids.size(); i > 0; --i)
                        m_tab_tree.prune_folder_if_empty(created_ids[i - 1]);
                    if (restored_folder_id.has_value() && !m_tab_tree.has_folder(*restored_folder_id))
                        restored_folder_id.clear();
                    if (!restored_folder_id.has_value() && !created_ids.is_empty() && m_tab_tree.has_folder(created_ids.last()))
                        restored_folder_id = created_ids.last();
                };

                if (closed.closed_whole_folder && !closed.folders.is_empty()) {
                    restore_folder_hierarchy();
                } else if (closed.closed_whole_folder && closed.folder_title.has_value()) {
                    restored_folder_id = m_tab_tree.create_folder(*closed.folder_title, folder_roots.span(), closed.folder_collapsed, closed.folder_mode, closed.session_key);
                } else if (!restored_tabs.is_empty()) {
                    auto* root_tab = restored_tabs[0];
                    if (closed.external_parent_tab && is_live_desk_tab(closed.external_parent_tab)) {
                        m_tab_tree.attach_child(root_tab, closed.external_parent_tab, BlujayTabTree::InsertPosition::First);
                        if (auto* trail = m_window.blujay_history_trail(); trail && closed.external_parent_tab->browser_window() == &m_window)
                            trail->did_open_child_tab(*root_tab, *closed.external_parent_tab);
                    } else if (closed.existing_folder_id.has_value() && m_tab_tree.has_folder(*closed.existing_folder_id)) {
                        m_tab_tree.add_to_folder(root_tab, *closed.existing_folder_id, BlujayTabTree::InsertPosition::First);
                    } else if (!closed.folders.is_empty()) {
                        restore_folder_hierarchy();
                    } else if (closed.folder_title.has_value()) {
                        restored_folder_id = m_tab_tree.create_folder(*closed.folder_title, folder_roots.span(), closed.folder_collapsed, closed.folder_mode, closed.session_key);
                    }
                    for (auto const& child : closed.adopted_children) {
                        if (child && child != root_tab && is_live_desk_tab(child))
                            m_tab_tree.attach_child(child, root_tab, BlujayTabTree::InsertPosition::Last);
                    }
                }

                if (restored_folder_id.has_value()) {
                    if (closed.was_scoped)
                        set_task_scope_folder(*restored_folder_id);
                    if (closed.original_folder_id.has_value() && !remapped_folder_ids.contains(*closed.original_folder_id))
                        remapped_folder_ids.set(*closed.original_folder_id, *restored_folder_id);
                    if (!remapped_folder_ids.is_empty()) {
                        for (auto& older : m_undo_stack) {
                            older.visit(
                                [&](UndoClosedTabs& older_closed) {
                                    if (older_closed.existing_folder_id.has_value()) {
                                        if (auto mapped = remapped_folder_ids.get(*older_closed.existing_folder_id); mapped.has_value())
                                            older_closed.existing_folder_id = *mapped;
                                    }
                                    if (older_closed.external_parent_folder_id.has_value()) {
                                        if (auto mapped = remapped_folder_ids.get(*older_closed.external_parent_folder_id); mapped.has_value())
                                            older_closed.external_parent_folder_id = *mapped;
                                    }
                                },
                                [&](UndoRenamedDeskFolder& older_rename) {
                                    if (auto mapped = remapped_folder_ids.get(older_rename.folder_id); mapped.has_value())
                                        older_rename.folder_id = *mapped;
                                },
                                [](auto&) {});
                        }
                    }
                }

                if (tab_to_activate) {
                    if (int index = m_window.tab_index(tab_to_activate); index >= 0)
                        m_window.activate_tab(index);
                }

                // Restore the tabs/folder to their prior recency position on the Desk rather than dropping them at the bottom.
                {
                    HashTable<Tab*> restored_set;
                    for (auto* tab : restored_tabs)
                        restored_set.set(tab);

                    Vector<QPointer<Tab>> synced_recency;
                    for (auto* existing : tabs_by_recency()) {
                        if (existing && !restored_set.contains(existing))
                            synced_recency.append(existing);
                    }
                    size_t insert_at = closed.recency_index.has_value()
                        ? min(*closed.recency_index, synced_recency.size())
                        : 0;
                    for (size_t i = 0; i < restored_tabs.size(); ++i)
                        synced_recency.insert(insert_at + i, QPointer<Tab> { restored_tabs[i] });
                    m_recent_tabs = AK::move(synced_recency);
                }

                schedule_persist_tab_tree();
                set_active_pane(Pane::Desk, false);
                rebuild_rows();
                update_pane_headers();

                if (restored_folder_id.has_value() && (!m_task_scope_folder_id.has_value() || m_tab_tree.parent_folder_of(*restored_folder_id) == m_task_scope_folder_id)) {
                    select_desk_folder(*restored_folder_id);
                } else if (!restored_tabs.is_empty()) {
                    select_desk_tab(restored_tabs[0]);
                }
                notify_desk_changed();

                if (closed.closed_whole_folder && closed.folder_title.has_value()) {
                    auto title = qstring_from_ak_string(*closed.folder_title);
                    show_toast(tr("Restored folder “%1”").arg(title.isEmpty() ? tr("Untitled folder") : title));
                } else if (restored_tabs.size() > 1) {
                    show_toast(tr("Restored %1 tabs").arg(static_cast<int>(restored_tabs.size())));
                } else {
                    show_toast(tr("Restored tab"));
                }
                return true;
            },
            [&](UndoRemovedShelfItem& removed) -> bool {
                auto& store = Application::bookmark_store();
                Optional<String> parent_id;
                if (removed.parent_folder_id.has_value()) {
                    if (auto parent = store.find_item_by_id(*removed.parent_folder_id); parent.has_value() && parent->is_folder())
                        parent_id = *removed.parent_folder_id;
                }
                auto restored_id = restore_shelf_item_recursive(store, removed.item, parent_id, removed.index);
                if (removed.session.mode != BlujayTabTree::FolderMode::Default && !restored_id.is_empty()) {
                    m_shelf_folder_sessions.set(restored_id, removed.session);
                    persist_shelf_state();
                }
                if (parent_id.has_value())
                    m_collapsed_shelf_folders.remove(*parent_id);
                set_active_pane(Pane::Shelf, false);
                rebuild_rows();
                if (!restored_id.is_empty())
                    select_shelf_item(qstring_from_ak_string(restored_id));
                QString label;
                if (removed.item.is_folder())
                    label = removed.item.folder().title.has_value() ? qstring_from_ak_string(*removed.item.folder().title) : tr("Folder");
                else
                    label = removed.item.bookmark().title.has_value() ? qstring_from_ak_string(*removed.item.bookmark().title) : qstring_from_ak_string(removed.item.bookmark().url.serialize());
                show_toast(tr("Restored “%1” to Shelf").arg(label));
                return true;
            },
            [&](UndoRenamedDeskTab& renamed) -> bool {
                if (!renamed.tab || !is_live_desk_tab(renamed.tab))
                    return false;
                m_tab_tree.set_custom_title(renamed.tab, renamed.previous_title);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                notify_desk_changed();
                show_toast(tr("Undid tab rename"));
                return true;
            },
            [&](UndoRenamedDeskFolder& renamed) -> bool {
                if (!m_tab_tree.has_folder(renamed.folder_id))
                    return false;
                m_tab_tree.rename_folder(renamed.folder_id, renamed.previous_title);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                update_pane_headers();
                show_toast(tr("Undid folder rename"));
                return true;
            },
            [&](UndoRenamedShelfItem& renamed) -> bool {
                auto& store = Application::bookmark_store();
                auto item = store.find_item_by_id(renamed.id);
                if (!item.has_value())
                    return false;
                if (renamed.is_folder && item->is_folder())
                    store.edit_folder(renamed.id, renamed.previous_title);
                else if (!renamed.is_folder && item->is_bookmark())
                    store.edit_bookmark(renamed.id, renamed.url, renamed.previous_title);
                else
                    return false;
                rebuild_rows_keeping_current_item();
                show_toast(tr("Undid Shelf rename"));
                return true;
            });

        if (handled) {
            update_hint();
            return;
        }
    }

    if (m_window.session().has_closed_units()) {
        Application::the().reopen_recently_closed_tab(&m_window);
        rebuild_rows();
        update_hint();
        show_toast(tr("Reopened closed tab"));
        return;
    }

    update_hint();
    show_toast(tr("Nothing to undo"));
}

}
