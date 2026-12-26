/*
 * Blujay: parent-child relationships and ephemeral Desk folders for the overlay and session persistence.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/JsonObject.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/Vector.h>

namespace Ladybird {

class BlujayTabTree final {
public:
    using DeskFolderId = u64;

    enum class InsertPosition : u8 {
        First,
        Last,
    };

    struct Entry {
        void* tab { nullptr };
        size_t depth { 0 };
        size_t descendant_count { 0 };
        bool is_collapsed { false };
    };

    enum class FolderMode : u8 {
        Default,
        Isolated,
        Private,
    };

    struct DeskFolder {
        DeskFolderId id { 0 };
        Optional<DeskFolderId> parent_folder_id;
        String title;
        bool is_collapsed { false };
        FolderMode mode { FolderMode::Default };
        Optional<String> session_key;
        Vector<void*> root_tabs;
        Vector<DeskFolderId> child_folders;
    };

    struct DeskEntry {
        enum class Kind : u8 {
            Tab,
            Folder,
        };
        Kind kind { Kind::Tab };
        void* tab { nullptr };
        DeskFolderId folder_id { 0 };
        size_t depth { 0 };
        size_t descendant_count { 0 };
        bool is_collapsed { false };
        // Effective session mode (walking ancestor folders) and this folder's explicit own override.
        FolderMode folder_mode { FolderMode::Default };
        FolderMode own_folder_mode { FolderMode::Default };
    };

    struct OrderOptions {
        // When set, only this node and its descendants are returned (depth relative to scope_root).
        void* scope_root { nullptr };
        // When true, collapsed nodes hide their descendants (except scope_root itself, which is always expanded when stepped into).
        bool respect_collapsed { false };
    };

    struct DeskOrderOptions {
        // When set, only tabs belonging to this Desk folder are returned (starting at depth 0).
        Optional<DeskFolderId> scope_folder_id;
        // When true, collapsed folders and collapsed parent tabs hide their children.
        bool respect_collapsed { true };
    };

    struct PersistedFolder {
        String title;
        bool is_collapsed { false };
        FolderMode mode { FolderMode::Default };
        Optional<String> session_key;
        Vector<i64> root_tab_ids;
        Vector<PersistedFolder> child_folders;
    };

    struct SessionState {
        HashMap<i64, Vector<i64>> children_by_parent;
        HashTable<i64> collapsed_ids;
        HashMap<i64, String> custom_titles;
        HashMap<i64, String> isolated_session_keys;
        Vector<PersistedFolder> folders;
    };

    void attach_child(void* child, void* parent, InsertPosition = InsertPosition::First);
    void attach_sibling(void* sibling, void* reference);
    // Detaches a tab from its parent and any Desk folder while keeping its own descendants attached to it.
    void make_top_level(void* tab);
    // Removes a tab from the tree (and from its Desk folder, dissolving the folder if empty) and promotes its direct
    // children up one level in place.
    void remove(void* tab);
    void replace(void* old_tab, void* new_tab);
    void clear();

    void* parent_of(void* tab) const;
    void* root_of(void* tab) const;
    size_t depth_of(void* tab) const;
    bool has_children(void* tab) const;
    Vector<void*> direct_children(void* tab) const;
    size_t descendant_count(void* tab, ReadonlySpan<void*> all_tabs) const;
    // Returns all descendants deepest-first, followed by root itself.
    Vector<void*> subtree_leaves_first(void* root) const;
    // Returns root followed by its live descendants in display order.
    Vector<void*> subtree_preorder(void* root, ReadonlySpan<void*> all_tabs) const;

    bool is_collapsed(void* tab) const;
    void set_collapsed(void* tab, bool collapsed);
    bool toggle_collapsed(void* tab);

    Optional<String> custom_title(void* tab) const;
    void set_custom_title(void* tab, Optional<String> title);

    // Desk folders: named containers on the Desk (arbitrarily nestable).
    // Converts a tab (and its direct children, flattened 1 level) into a Desk folder. If the tab is already inside
    // a Desk folder, creates the new folder as a subfolder of that enclosing folder.
    DeskFolderId convert_to_folder(void* root, String title, FolderMode mode = FolderMode::Default, Optional<String> session_key = {});
    // Reverts a folder created by convert_to_folder back to its original tab/branch if the folder is still untouched
    // (same root_tabs, same total tab count, no subfolders, no new children under original_root, unchanged title and own mode).
    bool revert_promoted_folder(DeskFolderId folder_id, void* original_root, ReadonlySpan<void*> original_direct_children, void* original_parent_tab, StringView expected_title, FolderMode expected_own_mode, size_t expected_tab_count);
    // Creates a new Desk folder populated with the given peer root tabs (optionally nested inside parent_folder_id).
    DeskFolderId create_folder(String title, ReadonlySpan<void*> initial_tabs, bool collapsed = false, FolderMode mode = FolderMode::Default, Optional<String> session_key = {}, Optional<DeskFolderId> parent_folder_id = {});
    // Creates a newly-named Desk folder with 0 initial tabs so the user can step into it and open the first tab directly.
    DeskFolderId create_empty_folder(String title, FolderMode mode = FolderMode::Default, Optional<String> session_key = {}, Optional<DeskFolderId> parent_folder_id = {});
    void prune_folder_if_empty(DeskFolderId folder_id);
    void add_to_folder(void* tab, DeskFolderId folder_id, InsertPosition = InsertPosition::First);
    void move_folder(DeskFolderId folder_id, Optional<DeskFolderId> new_parent_folder_id, InsertPosition = InsertPosition::Last);
    bool has_folder(DeskFolderId folder_id) const;
    Optional<DeskFolderId> folder_of(void* tab) const;
    Optional<DeskFolderId> parent_folder_of(DeskFolderId folder_id) const;
    Vector<DeskFolderId> direct_child_folders(DeskFolderId folder_id) const;
    Vector<void*> direct_folder_root_tabs(DeskFolderId folder_id) const;
    // Returns [top_level_ancestor, ..., parent, folder_id] for breadcrumb display and ancestor walks.
    Vector<DeskFolderId> folder_ancestors_and_self(DeskFolderId folder_id) const;
    bool is_folder_ancestor(DeskFolderId maybe_ancestor, DeskFolderId folder_id) const;
    bool is_tab_in_folder(void* tab, DeskFolderId folder_id) const;
    // Returns true if tab is a direct root tab of a Desk folder that has no other direct tabs or subfolders.
    bool is_sole_item_in_folder(void* tab) const;
    Optional<String> folder_title(DeskFolderId folder_id) const;
    // Effective session mode / key (walks ancestors when a subfolder inherits with FolderMode::Default).
    FolderMode folder_mode(DeskFolderId folder_id) const;
    bool is_folder_isolated(DeskFolderId folder_id) const;
    bool is_folder_private(DeskFolderId folder_id) const;
    Optional<String> folder_session_key(DeskFolderId folder_id) const;
    // Explicit session mode / key set directly on this folder (Default means inherit from parent).
    FolderMode own_folder_mode(DeskFolderId folder_id) const;
    Optional<String> own_folder_session_key(DeskFolderId folder_id) const;
    void set_folder_mode(DeskFolderId folder_id, FolderMode mode, Optional<String> session_key = {});
    void rename_folder(DeskFolderId folder_id, String title);
    bool is_folder_collapsed(DeskFolderId folder_id) const;
    void set_folder_collapsed(DeskFolderId folder_id, bool collapsed);
    bool toggle_folder_collapsed(DeskFolderId folder_id);
    Vector<void*> folder_tabs_leaves_first(DeskFolderId folder_id) const;
    Vector<void*> folder_tabs_preorder(DeskFolderId folder_id, ReadonlySpan<void*> all_tabs) const;
    Vector<DeskFolderId> all_folder_ids() const;

    // Orders top-level trees by the most recent use of any tab in each tree, while keeping each tree's internal
    // parent-then-children order stable.
    Vector<Entry> ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const;
    Vector<Entry> ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs, OrderOptions const& options) const;
    Vector<DeskEntry> ordered_desk_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs, DeskOrderOptions const& options) const;

    void collect_session_state(Function<Optional<i64>(void*)> const& session_id_for_tab, SessionState& out) const;
    void restore_from_session_state(SessionState const& state, HashMap<i64, void*> const& tab_for_session_id);

    static JsonObject serialize_session_state(SessionState const&);
    static SessionState deserialize_session_state(JsonObject const&);

private:
    struct LiveTreeContext;

    LiveTreeContext build_live_tree_context(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const;
    void collect_session_children(Function<Optional<i64>(void*)> const& session_id_for_tab, HashMap<i64, Vector<i64>>& out) const;
    void restore_from_session_children(HashMap<i64, Vector<i64>> const& children_by_parent, HashMap<i64, void*> const& tab_for_session_id);
    bool is_ancestor(void* maybe_ancestor, void* node) const;
    void detach_from_parent(void* tab);
    void detach_from_folder(void* tab, Optional<DeskFolderId> protected_folder_id = {});
    DeskFolder* find_folder_mut(DeskFolderId folder_id);
    DeskFolder const* find_folder(DeskFolderId folder_id) const;
    bool is_protected_folder(DeskFolderId candidate, Optional<DeskFolderId> protected_folder_id) const;
    void remove_folder_if_empty(DeskFolderId folder_id, bool cascade_parents = true, Optional<DeskFolderId> protected_folder_id = {});

    HashMap<void*, void*> m_parent;
    HashMap<void*, Vector<void*>> m_children;
    HashTable<void*> m_collapsed;
    HashMap<void*, String> m_custom_titles;

    DeskFolderId m_next_folder_id { 1 };
    Vector<DeskFolder> m_folders;
    HashMap<void*, DeskFolderId> m_folder_of_root;
};

}
