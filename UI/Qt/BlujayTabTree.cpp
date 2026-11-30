/*
 * Blujay: parent-child relationships between tabs, for the overlay's tree view and session persistence.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/HashTable.h>
#include <AK/JsonArray.h>
#include <AK/NumericLimits.h>
#include <AK/QuickSort.h>
#include <AK/String.h>
#include <UI/Qt/BlujayTabTree.h>

namespace Ladybird {

static constexpr StringView VERSION_KEY = "version"sv;
static constexpr StringView CHILDREN_KEY = "children"sv;

bool BlujayTabTree::is_ancestor(void* maybe_ancestor, void* node) const
{
    for (auto* current = parent_of(node); current; current = parent_of(current)) {
        if (current == maybe_ancestor)
            return true;
    }
    return false;
}

void BlujayTabTree::detach_from_parent(void* tab)
{
    auto existing_parent = m_parent.take(tab);
    if (!existing_parent.has_value())
        return;
    if (auto children = m_children.get(*existing_parent); children.has_value()) {
        children->remove_all_matching([&](void* candidate) { return candidate == tab; });
        if (children->is_empty())
            m_children.remove(*existing_parent);
    }
}

void BlujayTabTree::attach_child(void* child, void* parent, InsertPosition position)
{
    if (!child || !parent || child == parent)
        return;
    if (is_ancestor(child, parent))
        return;

    detach_from_parent(child);

    m_parent.set(child, parent);
    auto& siblings = m_children.ensure(parent);
    if (position == InsertPosition::First)
        siblings.prepend(child);
    else
        siblings.append(child);
}

void BlujayTabTree::attach_sibling(void* sibling, void* reference)
{
    if (!sibling || !reference || sibling == reference)
        return;
    auto* parent = parent_of(reference);
    if (!parent || sibling == parent || is_ancestor(sibling, parent))
        return;

    detach_from_parent(sibling);

    m_parent.set(sibling, parent);
    auto& siblings = m_children.ensure(parent);
    if (auto index = siblings.find_first_index(reference); index.has_value())
        siblings.insert(*index + 1, sibling);
    else
        siblings.append(sibling);
}

void BlujayTabTree::remove(void* tab)
{
    if (!tab)
        return;

    auto* parent = parent_of(tab);
    auto promoted_children = m_children.take(tab).value_or({});

    if (parent) {
        m_parent.remove(tab);
        if (auto siblings = m_children.get(parent); siblings.has_value()) {
            if (auto index = siblings->find_first_index(tab); index.has_value()) {
                siblings->remove(*index);
                size_t insert_at = *index;
                for (auto* child : promoted_children) {
                    m_parent.set(child, parent);
                    siblings->insert(insert_at++, child);
                }
            } else {
                for (auto* child : promoted_children) {
                    m_parent.set(child, parent);
                    siblings->append(child);
                }
            }
            if (siblings->is_empty())
                m_children.remove(parent);
        }
        return;
    }

    for (auto* child : promoted_children)
        m_parent.remove(child);
}

void BlujayTabTree::replace(void* old_tab, void* new_tab)
{
    if (!old_tab || !new_tab || old_tab == new_tab)
        return;

    if (auto parent = m_parent.take(old_tab); parent.has_value()) {
        m_parent.set(new_tab, *parent);
        if (auto siblings = m_children.get(*parent); siblings.has_value()) {
            for (auto*& sibling : *siblings) {
                if (sibling == old_tab)
                    sibling = new_tab;
            }
        }
    }

    if (auto children = m_children.take(old_tab); children.has_value()) {
        for (auto* child : *children)
            m_parent.set(child, new_tab);
        m_children.set(new_tab, AK::move(*children));
    }
}

void BlujayTabTree::clear()
{
    m_parent.clear();
    m_children.clear();
}

void* BlujayTabTree::parent_of(void* tab) const
{
    if (!tab)
        return nullptr;
    return m_parent.get(tab).value_or(nullptr);
}

size_t BlujayTabTree::depth_of(void* tab) const
{
    size_t depth = 0;
    for (auto* current = parent_of(tab); current; current = parent_of(current))
        ++depth;
    return depth;
}

Vector<void*> BlujayTabTree::subtree_leaves_first(void* root) const
{
    Vector<void*> result;
    if (!root)
        return result;

    HashTable<void*> visited;
    auto visit = [&](auto& self, void* node) -> void {
        if (!node || visited.contains(node))
            return;
        visited.set(node);
        if (auto children = m_children.get(node); children.has_value()) {
            for (auto* child : *children)
                self(self, child);
        }
        result.append(node);
    };
    visit(visit, root);
    return result;
}

Vector<BlujayTabTree::Entry> BlujayTabTree::ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const
{
    HashTable<void*> live_tabs;
    for (auto* tab : all_tabs) {
        if (tab)
            live_tabs.set(tab);
    }

    HashMap<void*, size_t> recency_rank;
    for (size_t i = 0; i < recent_tabs.size(); ++i) {
        if (auto* tab = recent_tabs[i]; tab && !recency_rank.contains(tab))
            recency_rank.set(tab, i);
    }

    auto live_parent_of = [&](void* tab) -> void* {
        auto* parent = parent_of(tab);
        return (parent && live_tabs.contains(parent)) ? parent : nullptr;
    };

    struct RootInfo {
        void* tab { nullptr };
        size_t best_rank { NumericLimits<size_t>::max() };
        size_t original_index { 0 };
    };

    Vector<RootInfo> roots;
    for (size_t i = 0; i < all_tabs.size(); ++i) {
        auto* tab = all_tabs[i];
        if (!tab || live_parent_of(tab) != nullptr)
            continue;

        size_t best_rank = NumericLimits<size_t>::max();
        HashTable<void*> seen;
        auto scan_rank = [&](auto& self, void* node) -> void {
            if (!node || !live_tabs.contains(node) || seen.contains(node))
                return;
            seen.set(node);
            if (auto rank = recency_rank.get(node); rank.has_value())
                best_rank = min(best_rank, *rank);
            if (auto children = m_children.get(node); children.has_value()) {
                for (auto* child : *children)
                    self(self, child);
            }
        };
        scan_rank(scan_rank, tab);
        roots.append({ .tab = tab, .best_rank = best_rank, .original_index = i });
    }

    quick_sort(roots, [](RootInfo const& a, RootInfo const& b) {
        if (a.best_rank != b.best_rank)
            return a.best_rank < b.best_rank;
        return a.original_index < b.original_index;
    });

    Vector<Entry> entries;
    entries.ensure_capacity(all_tabs.size());
    HashTable<void*> emitted;

    auto emit_tree = [&](auto& self, void* node, size_t depth) -> void {
        if (!node || !live_tabs.contains(node) || emitted.contains(node))
            return;
        emitted.set(node);
        entries.append({ .tab = node, .depth = depth });
        if (auto children = m_children.get(node); children.has_value()) {
            for (auto* child : *children) {
                if (live_parent_of(child) == node)
                    self(self, child, depth + 1);
            }
        }
    };

    for (auto const& root : roots)
        emit_tree(emit_tree, root.tab, 0);

    // Defensive fallback: ensure every live tab appears even if an unexpected state prevented reaching it from a root.
    for (auto* tab : all_tabs) {
        if (tab && !emitted.contains(tab))
            entries.append({ .tab = tab, .depth = 0 });
    }

    return entries;
}

void BlujayTabTree::collect_session_children(Function<Optional<i64>(void*)> const& session_id_for_tab, HashMap<i64, Vector<i64>>& out) const
{
    for (auto const& [parent, children] : m_children) {
        auto parent_id = session_id_for_tab(parent);
        if (!parent_id.has_value())
            continue;
        Vector<i64> child_ids;
        for (auto* child : children) {
            if (auto child_id = session_id_for_tab(child); child_id.has_value() && *child_id != *parent_id)
                child_ids.append(*child_id);
        }
        if (!child_ids.is_empty())
            out.set(*parent_id, AK::move(child_ids));
    }
}

void BlujayTabTree::restore_from_session_children(HashMap<i64, Vector<i64>> const& children_by_parent, HashMap<i64, void*> const& tab_for_session_id)
{
    for (auto const& [parent_id, child_ids] : children_by_parent) {
        auto parent = tab_for_session_id.get(parent_id);
        if (!parent.has_value() || !*parent)
            continue;
        for (auto child_id : child_ids) {
            auto child = tab_for_session_id.get(child_id);
            if (!child.has_value() || !*child)
                continue;
            attach_child(*child, *parent, InsertPosition::Last);
        }
    }
}

JsonObject BlujayTabTree::serialize_children_map(HashMap<i64, Vector<i64>> const& children_by_parent)
{
    JsonObject children_object;
    for (auto const& [parent_id, child_ids] : children_by_parent) {
        if (child_ids.is_empty())
            continue;
        JsonArray array;
        for (auto child_id : child_ids)
            array.must_append(child_id);
        children_object.set(String::number(parent_id), AK::move(array));
    }

    JsonObject root;
    root.set(VERSION_KEY, 1);
    root.set(CHILDREN_KEY, AK::move(children_object));
    return root;
}

HashMap<i64, Vector<i64>> BlujayTabTree::deserialize_children_map(JsonObject const& root)
{
    HashMap<i64, Vector<i64>> result;
    if (root.get_integer<i64>(VERSION_KEY) != 1)
        return result;

    auto children_object = root.get_object(CHILDREN_KEY);
    if (!children_object.has_value())
        return result;

    children_object->for_each_member([&](String const& key, JsonValue const& value) {
        auto parent_id = key.to_number<i64>();
        if (!parent_id.has_value() || !value.is_array())
            return;
        Vector<i64> child_ids;
        value.as_array().for_each([&](JsonValue const& element) {
            if (auto child_id = element.get_integer<i64>(); child_id.has_value())
                child_ids.append(*child_id);
        });
        if (!child_ids.is_empty())
            result.set(*parent_id, AK::move(child_ids));
    });
    return result;
}

}
