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
static constexpr StringView COLLAPSED_KEY = "collapsed"sv;
static constexpr StringView TITLES_KEY = "titles"sv;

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

void BlujayTabTree::make_top_level(void* tab)
{
    if (!tab)
        return;
    detach_from_parent(tab);
}

void BlujayTabTree::remove(void* tab)
{
    if (!tab)
        return;

    m_collapsed.remove(tab);
    m_custom_titles.remove(tab);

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

    if (m_collapsed.remove(old_tab))
        m_collapsed.set(new_tab);
    if (auto title = m_custom_titles.take(old_tab); title.has_value())
        m_custom_titles.set(new_tab, AK::move(*title));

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
    m_collapsed.clear();
    m_custom_titles.clear();
}

void* BlujayTabTree::parent_of(void* tab) const
{
    if (!tab)
        return nullptr;
    return m_parent.get(tab).value_or(nullptr);
}

void* BlujayTabTree::root_of(void* tab) const
{
    if (!tab)
        return nullptr;
    auto* current = tab;
    while (auto* parent = parent_of(current))
        current = parent;
    return current;
}

size_t BlujayTabTree::depth_of(void* tab) const
{
    size_t depth = 0;
    for (auto* current = parent_of(tab); current; current = parent_of(current))
        ++depth;
    return depth;
}

bool BlujayTabTree::has_children(void* tab) const
{
    if (!tab)
        return false;
    auto children = m_children.get(tab);
    return children.has_value() && !children->is_empty();
}

size_t BlujayTabTree::descendant_count(void* tab, ReadonlySpan<void*> all_tabs) const
{
    if (!tab)
        return 0;

    HashTable<void*> live_tabs;
    for (auto* candidate : all_tabs) {
        if (candidate)
            live_tabs.set(candidate);
    }

    HashTable<void*> visited;
    size_t count = 0;
    auto visit = [&](auto& self, void* node) -> void {
        if (!node || visited.contains(node))
            return;
        visited.set(node);
        if (auto children = m_children.get(node); children.has_value()) {
            for (auto* child : *children) {
                if (!child || !live_tabs.contains(child) || visited.contains(child))
                    continue;
                ++count;
                self(self, child);
            }
        }
    };
    visit(visit, tab);
    return count;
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

Vector<void*> BlujayTabTree::subtree_preorder(void* root, ReadonlySpan<void*> all_tabs) const
{
    Vector<void*> result;
    if (!root)
        return result;

    HashTable<void*> live_tabs;
    for (auto* candidate : all_tabs) {
        if (candidate)
            live_tabs.set(candidate);
    }
    if (!live_tabs.contains(root))
        return result;

    HashTable<void*> visited;
    auto visit = [&](auto& self, void* node) -> void {
        if (!node || !live_tabs.contains(node) || visited.contains(node))
            return;
        visited.set(node);
        result.append(node);
        if (auto children = m_children.get(node); children.has_value()) {
            for (auto* child : *children)
                self(self, child);
        }
    };
    visit(visit, root);
    return result;
}

bool BlujayTabTree::is_collapsed(void* tab) const
{
    return tab && m_collapsed.contains(tab);
}

void BlujayTabTree::set_collapsed(void* tab, bool collapsed)
{
    if (!tab)
        return;
    if (collapsed)
        m_collapsed.set(tab);
    else
        m_collapsed.remove(tab);
}

bool BlujayTabTree::toggle_collapsed(void* tab)
{
    if (!tab)
        return false;
    if (m_collapsed.remove(tab))
        return false;
    m_collapsed.set(tab);
    return true;
}

Optional<String> BlujayTabTree::custom_title(void* tab) const
{
    if (!tab)
        return {};
    return m_custom_titles.get(tab).copy();
}

void BlujayTabTree::set_custom_title(void* tab, Optional<String> title)
{
    if (!tab)
        return;
    if (title.has_value() && !title->is_empty())
        m_custom_titles.set(tab, AK::move(*title));
    else
        m_custom_titles.remove(tab);
}

Vector<BlujayTabTree::Entry> BlujayTabTree::ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs) const
{
    return ordered_entries(all_tabs, recent_tabs, OrderOptions {});
}

Vector<BlujayTabTree::Entry> BlujayTabTree::ordered_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs, OrderOptions const& options) const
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

    auto count_live_descendants = [&](void* root_node) -> size_t {
        HashTable<void*> seen;
        size_t count = 0;
        auto walk = [&](auto& self, void* node) -> void {
            if (!node || seen.contains(node))
                return;
            seen.set(node);
            if (auto children = m_children.get(node); children.has_value()) {
                for (auto* child : *children) {
                    if (!child || live_parent_of(child) != node || seen.contains(child))
                        continue;
                    ++count;
                    self(self, child);
                }
            }
        };
        walk(walk, root_node);
        return count;
    };

    Vector<Entry> entries;
    entries.ensure_capacity(all_tabs.size());
    HashTable<void*> emitted;

    auto emit_tree = [&](auto& self, void* node, size_t depth) -> void {
        if (!node || !live_tabs.contains(node) || emitted.contains(node))
            return;
        emitted.set(node);
        auto descendants = count_live_descendants(node);
        bool collapsed = options.respect_collapsed && descendants > 0 && is_collapsed(node) && node != options.scope_root;
        entries.append({
            .tab = node,
            .depth = depth,
            .descendant_count = descendants,
            .is_collapsed = collapsed,
        });
        if (collapsed)
            return;
        if (auto children = m_children.get(node); children.has_value()) {
            for (auto* child : *children) {
                if (live_parent_of(child) == node)
                    self(self, child, depth + 1);
            }
        }
    };

    // Scoped task mode: show only the stepped-into task root and its descendants.
    if (options.scope_root && live_tabs.contains(options.scope_root)) {
        emit_tree(emit_tree, options.scope_root, 0);
        return entries;
    }

    struct RootInfo {
        void* tab { nullptr };
        bool is_held { false };
        size_t best_rank { NumericLimits<size_t>::max() };
        size_t original_index { 0 };
    };

    Vector<RootInfo> roots;
    for (size_t i = 0; i < all_tabs.size(); ++i) {
        auto* tab = all_tabs[i];
        if (!tab || live_parent_of(tab) != nullptr)
            continue;

        bool held = false;
        size_t best_rank = NumericLimits<size_t>::max();
        HashTable<void*> seen;
        auto scan_root = [&](auto& self, void* node) -> void {
            if (!node || !live_tabs.contains(node) || seen.contains(node))
                return;
            seen.set(node);
            if (options.is_held && options.is_held(node))
                held = true;
            if (auto rank = recency_rank.get(node); rank.has_value())
                best_rank = min(best_rank, *rank);
            if (auto children = m_children.get(node); children.has_value()) {
                for (auto* child : *children)
                    self(self, child);
            }
        };
        scan_root(scan_root, tab);
        roots.append({ .tab = tab, .is_held = held, .best_rank = best_rank, .original_index = i });
    }

    quick_sort(roots, [](RootInfo const& a, RootInfo const& b) {
        if (a.is_held != b.is_held)
            return a.is_held;
        if (a.best_rank != b.best_rank)
            return a.best_rank < b.best_rank;
        return a.original_index < b.original_index;
    });

    for (auto const& root : roots)
        emit_tree(emit_tree, root.tab, 0);

    // Defensive fallback: ensure every live tab appears if not hidden under a collapsed ancestor.
    if (!options.respect_collapsed) {
        for (auto* tab : all_tabs) {
            if (tab && !emitted.contains(tab))
                entries.append({ .tab = tab, .depth = 0 });
        }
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

void BlujayTabTree::collect_session_state(Function<Optional<i64>(void*)> const& session_id_for_tab, SessionState& out) const
{
    collect_session_children(session_id_for_tab, out.children_by_parent);
    for (auto* collapsed : m_collapsed) {
        if (auto id = session_id_for_tab(collapsed); id.has_value())
            out.collapsed_ids.set(*id);
    }
    for (auto const& [tab, title] : m_custom_titles) {
        if (title.is_empty())
            continue;
        if (auto id = session_id_for_tab(tab); id.has_value())
            out.custom_titles.set(*id, title);
    }
}

void BlujayTabTree::restore_from_session_state(SessionState const& state, HashMap<i64, void*> const& tab_for_session_id)
{
    restore_from_session_children(state.children_by_parent, tab_for_session_id);
    for (auto id : state.collapsed_ids) {
        if (auto tab = tab_for_session_id.get(id); tab.has_value() && *tab)
            m_collapsed.set(*tab);
    }
    for (auto const& [id, title] : state.custom_titles) {
        if (title.is_empty())
            continue;
        if (auto tab = tab_for_session_id.get(id); tab.has_value() && *tab)
            m_custom_titles.set(*tab, title);
    }
}

JsonObject BlujayTabTree::serialize_children_map(HashMap<i64, Vector<i64>> const& children_by_parent)
{
    SessionState state;
    state.children_by_parent = children_by_parent;
    return serialize_session_state(state);
}

HashMap<i64, Vector<i64>> BlujayTabTree::deserialize_children_map(JsonObject const& root)
{
    return deserialize_session_state(root).children_by_parent;
}

JsonObject BlujayTabTree::serialize_session_state(SessionState const& state)
{
    JsonObject children_object;
    for (auto const& [parent_id, child_ids] : state.children_by_parent) {
        if (child_ids.is_empty())
            continue;
        JsonArray array;
        for (auto child_id : child_ids)
            array.must_append(child_id);
        children_object.set(String::number(parent_id), AK::move(array));
    }

    JsonArray collapsed_array;
    for (auto id : state.collapsed_ids)
        collapsed_array.must_append(id);

    JsonObject titles_object;
    for (auto const& [id, title] : state.custom_titles) {
        if (!title.is_empty())
            titles_object.set(String::number(id), title);
    }

    JsonObject root;
    root.set(VERSION_KEY, 1);
    root.set(CHILDREN_KEY, AK::move(children_object));
    if (!collapsed_array.is_empty())
        root.set(COLLAPSED_KEY, AK::move(collapsed_array));
    if (!titles_object.is_empty())
        root.set(TITLES_KEY, AK::move(titles_object));
    return root;
}

BlujayTabTree::SessionState BlujayTabTree::deserialize_session_state(JsonObject const& root)
{
    SessionState result;
    if (root.get_integer<i64>(VERSION_KEY) != 1)
        return result;

    if (auto children_object = root.get_object(CHILDREN_KEY); children_object.has_value()) {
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
                result.children_by_parent.set(*parent_id, AK::move(child_ids));
        });
    }

    if (auto collapsed_array = root.get_array(COLLAPSED_KEY); collapsed_array.has_value()) {
        collapsed_array->for_each([&](JsonValue const& element) {
            if (auto id = element.get_integer<i64>(); id.has_value())
                result.collapsed_ids.set(*id);
        });
    }

    if (auto titles_object = root.get_object(TITLES_KEY); titles_object.has_value()) {
        titles_object->for_each_member([&](String const& key, JsonValue const& value) {
            auto id = key.to_number<i64>();
            if (!id.has_value() || !value.is_string())
                return;
            auto title = value.as_string();
            if (!title.is_empty())
                result.custom_titles.set(*id, AK::move(title));
        });
    }

    return result;
}

}
