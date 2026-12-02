/*
 * Blujay: parent-child relationships between tabs, for the overlay's tree view and session persistence.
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

    struct OrderOptions {
        // When set, only this node and its descendants are returned (depth relative to scope_root).
        void* scope_root { nullptr };
        // When true, collapsed nodes hide their descendants (except scope_root itself, which is always expanded when stepped into).
        bool respect_collapsed { false };
        // Roots that are held (or contain a held tab) sort above unheld trails.
        Function<bool(void*)> is_held;
    };

    struct SessionState {
        HashMap<i64, Vector<i64>> children_by_parent;
        HashTable<i64> collapsed_ids;
        HashMap<i64, String> custom_titles;
    };

    void attach_child(void* child, void* parent, InsertPosition = InsertPosition::First);
    void attach_sibling(void* sibling, void* reference);
    // Detaches a tab from its parent while keeping its own descendants attached to it.
    void make_top_level(void* tab);
    // Removes a tab from the tree and promotes its direct children up one level in place.
    void remove(void* tab);
    void replace(void* old_tab, void* new_tab);
    void clear();

    void* parent_of(void* tab) const;
    void* root_of(void* tab) const;
    size_t depth_of(void* tab) const;
    bool has_children(void* tab) const;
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

    // Orders top-level trees by the most recent use of any tab in each tree, while keeping each tree's internal
    // parent-then-children order stable.
    Vector<Entry> ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const;
    Vector<Entry> ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs, OrderOptions const& options) const;

    void collect_session_children(Function<Optional<i64>(void*)> const& session_id_for_tab, HashMap<i64, Vector<i64>>& out) const;
    void restore_from_session_children(HashMap<i64, Vector<i64>> const& children_by_parent, HashMap<i64, void*> const& tab_for_session_id);

    void collect_session_state(Function<Optional<i64>(void*)> const& session_id_for_tab, SessionState& out) const;
    void restore_from_session_state(SessionState const& state, HashMap<i64, void*> const& tab_for_session_id);

    static JsonObject serialize_children_map(HashMap<i64, Vector<i64>> const& children_by_parent);
    static HashMap<i64, Vector<i64>> deserialize_children_map(JsonObject const&);
    static JsonObject serialize_session_state(SessionState const&);
    static SessionState deserialize_session_state(JsonObject const&);

private:
    bool is_ancestor(void* maybe_ancestor, void* node) const;
    void detach_from_parent(void* tab);

    HashMap<void*, void*> m_parent;
    HashMap<void*, Vector<void*>> m_children;
    HashTable<void*> m_collapsed;
    HashMap<void*, String> m_custom_titles;
};

}
