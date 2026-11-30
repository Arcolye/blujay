/*
 * Blujay: parent-child relationships between tabs, for the overlay's tree view and session persistence.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/JsonObject.h>
#include <AK/Optional.h>
#include <AK/Span.h>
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
    };

    void attach_child(void* child, void* parent, InsertPosition = InsertPosition::First);
    void attach_sibling(void* sibling, void* reference);
    // Removes a tab from the tree and promotes its direct children up one level in place.
    void remove(void* tab);
    void replace(void* old_tab, void* new_tab);
    void clear();

    void* parent_of(void* tab) const;
    size_t depth_of(void* tab) const;
    // Returns all descendants deepest-first, followed by root itself.
    Vector<void*> subtree_leaves_first(void* root) const;

    // Orders top-level trees by the most recent use of any tab in each tree, while keeping each tree's internal
    // parent-then-children order stable.
    Vector<Entry> ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const;

    void collect_session_children(Function<Optional<i64>(void*)> const& session_id_for_tab, HashMap<i64, Vector<i64>>& out) const;
    void restore_from_session_children(HashMap<i64, Vector<i64>> const& children_by_parent, HashMap<i64, void*> const& tab_for_session_id);

    static JsonObject serialize_children_map(HashMap<i64, Vector<i64>> const& children_by_parent);
    static HashMap<i64, Vector<i64>> deserialize_children_map(JsonObject const&);

private:
    bool is_ancestor(void* maybe_ancestor, void* node) const;
    void detach_from_parent(void* tab);

    HashMap<void*, void*> m_parent;
    HashMap<void*, Vector<void*>> m_children;
};

}
