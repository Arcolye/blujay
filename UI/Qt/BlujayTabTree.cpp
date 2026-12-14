/*
 * Blujay: parent-child relationships and ephemeral Desk folders for the overlay and session persistence.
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
static constexpr StringView FOLDERS_KEY = "folders"sv;
static constexpr StringView TAB_SESSIONS_KEY = "tab_sessions"sv;
static constexpr StringView FOLDER_TITLE_KEY = "title"sv;
static constexpr StringView FOLDER_COLLAPSED_KEY = "collapsed"sv;
static constexpr StringView FOLDER_MODE_KEY = "mode"sv;
static constexpr StringView FOLDER_SESSION_KEY = "session_key"sv;
static constexpr StringView FOLDER_TABS_KEY = "tabs"sv;

bool BlujayTabTree::is_ancestor(void* maybe_ancestor, void* node) const
{
    for (auto* current = parent_of(node); current; current = parent_of(current)) {
        if (current == maybe_ancestor)
            return true;
    }
    return false;
}

BlujayTabTree::DeskFolder* BlujayTabTree::find_folder_mut(DeskFolderId folder_id)
{
    for (auto& folder : m_folders) {
        if (folder.id == folder_id)
            return &folder;
    }
    return nullptr;
}

BlujayTabTree::DeskFolder const* BlujayTabTree::find_folder(DeskFolderId folder_id) const
{
    for (auto const& folder : m_folders) {
        if (folder.id == folder_id)
            return &folder;
    }
    return nullptr;
}

void BlujayTabTree::remove_folder_if_empty(DeskFolderId folder_id)
{
    for (size_t i = 0; i < m_folders.size(); ++i) {
        if (m_folders[i].id == folder_id) {
            if (m_folders[i].root_tabs.is_empty())
                m_folders.remove(i);
            return;
        }
    }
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

void BlujayTabTree::detach_from_folder(void* tab)
{
    auto existing_folder = m_folder_of_root.take(tab);
    if (!existing_folder.has_value())
        return;
    if (auto* folder = find_folder_mut(*existing_folder)) {
        folder->root_tabs.remove_all_matching([&](void* candidate) { return candidate == tab; });
        remove_folder_if_empty(*existing_folder);
    }
}

void BlujayTabTree::attach_child(void* child, void* parent, InsertPosition position)
{
    if (!child || !parent || child == parent)
        return;
    if (is_ancestor(child, parent))
        return;

    detach_from_parent(child);
    detach_from_folder(child);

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

    if (auto* parent = parent_of(reference)) {
        if (sibling == parent || is_ancestor(sibling, parent))
            return;

        detach_from_parent(sibling);
        detach_from_folder(sibling);

        m_parent.set(sibling, parent);
        auto& siblings = m_children.ensure(parent);
        if (auto index = siblings.find_first_index(reference); index.has_value())
            siblings.insert(*index + 1, sibling);
        else
            siblings.append(sibling);
        return;
    }

    // If reference is a peer root inside a Desk folder, place sibling right after it inside the same folder.
    if (auto folder_id = m_folder_of_root.get(reference); folder_id.has_value()) {
        detach_from_parent(sibling);
        detach_from_folder(sibling);
        if (auto* folder = find_folder_mut(*folder_id)) {
            m_folder_of_root.set(sibling, *folder_id);
            if (auto index = folder->root_tabs.find_first_index(reference); index.has_value())
                folder->root_tabs.insert(*index + 1, sibling);
            else
                folder->root_tabs.append(sibling);
        }
    }
}

void BlujayTabTree::make_top_level(void* tab)
{
    if (!tab)
        return;
    detach_from_parent(tab);
    detach_from_folder(tab);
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

    if (auto folder_id = m_folder_of_root.take(tab); folder_id.has_value()) {
        if (auto* folder = find_folder_mut(*folder_id)) {
            if (auto index = folder->root_tabs.find_first_index(tab); index.has_value()) {
                folder->root_tabs.remove(*index);
                size_t insert_at = *index;
                for (auto* child : promoted_children) {
                    m_parent.remove(child);
                    m_folder_of_root.set(child, *folder_id);
                    folder->root_tabs.insert(insert_at++, child);
                }
            } else {
                for (auto* child : promoted_children) {
                    m_parent.remove(child);
                    m_folder_of_root.set(child, *folder_id);
                    folder->root_tabs.append(child);
                }
            }
            remove_folder_if_empty(*folder_id);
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

    if (auto folder_id = m_folder_of_root.take(old_tab); folder_id.has_value()) {
        m_folder_of_root.set(new_tab, *folder_id);
        if (auto* folder = find_folder_mut(*folder_id)) {
            for (auto*& root_tab : folder->root_tabs) {
                if (root_tab == old_tab)
                    root_tab = new_tab;
            }
        }
    }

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
    m_folders.clear();
    m_folder_of_root.clear();
    m_next_folder_id = 1;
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

Vector<void*> BlujayTabTree::direct_children(void* tab) const
{
    if (!tab)
        return {};
    auto children = m_children.get(tab);
    if (!children.has_value())
        return {};
    return *children;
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

BlujayTabTree::DeskFolderId BlujayTabTree::convert_to_folder(void* root, String title, FolderMode mode, Optional<String> session_key)
{
    if (!root)
        return 0;

    if (auto existing = folder_of(root); existing.has_value())
        return *existing;

    // Detach root from any ancestor if stepping into a mid-tree branch.
    detach_from_parent(root);
    detach_from_folder(root);
    m_collapsed.remove(root);

    // Flatten 1 level: root and its direct children become peer top-level tabs inside the new folder,
    // while each direct child retains its own nested descendants.
    auto direct_children = m_children.take(root).value_or({});
    Vector<void*> peers;
    peers.ensure_capacity(1 + direct_children.size());
    peers.append(root);
    for (auto* child : direct_children) {
        if (!child)
            continue;
        m_parent.remove(child);
        detach_from_folder(child);
        peers.append(child);
    }

    auto folder_id = m_next_folder_id++;
    DeskFolder folder {
        .id = folder_id,
        .title = AK::move(title),
        .is_collapsed = false,
        .mode = mode,
        .session_key = AK::move(session_key),
        .root_tabs = AK::move(peers),
    };
    for (auto* peer : folder.root_tabs)
        m_folder_of_root.set(peer, folder_id);
    m_folders.append(AK::move(folder));
    return folder_id;
}

BlujayTabTree::DeskFolderId BlujayTabTree::create_empty_folder(String title, FolderMode mode, Optional<String> session_key)
{
    auto folder_id = m_next_folder_id++;
    DeskFolder folder {
        .id = folder_id,
        .title = AK::move(title),
        .is_collapsed = false,
        .mode = mode,
        .session_key = AK::move(session_key),
        .root_tabs = {},
    };
    m_folders.append(AK::move(folder));
    return folder_id;
}

void BlujayTabTree::prune_folder_if_empty(DeskFolderId folder_id)
{
    remove_folder_if_empty(folder_id);
}

BlujayTabTree::DeskFolderId BlujayTabTree::create_folder(String title, ReadonlySpan<void*> initial_tabs, bool collapsed, FolderMode mode, Optional<String> session_key)
{
    Vector<void*> peers;
    peers.ensure_capacity(initial_tabs.size());
    for (auto* tab : initial_tabs) {
        if (!tab || peers.contains_slow(tab))
            continue;
        detach_from_parent(tab);
        detach_from_folder(tab);
        peers.append(tab);
    }
    if (peers.is_empty())
        return 0;

    auto folder_id = m_next_folder_id++;
    DeskFolder folder {
        .id = folder_id,
        .title = AK::move(title),
        .is_collapsed = collapsed,
        .mode = mode,
        .session_key = AK::move(session_key),
        .root_tabs = AK::move(peers),
    };
    for (auto* peer : folder.root_tabs)
        m_folder_of_root.set(peer, folder_id);
    m_folders.append(AK::move(folder));
    return folder_id;
}

void BlujayTabTree::add_to_folder(void* tab, DeskFolderId folder_id, InsertPosition position)
{
    if (!tab || !find_folder(folder_id))
        return;

    detach_from_parent(tab);
    detach_from_folder(tab);

    // Re-lookup after detach_from_folder in case detaching dissolved a different folder and shifted m_folders.
    auto* folder = find_folder_mut(folder_id);
    if (!folder)
        return;

    m_folder_of_root.set(tab, folder_id);
    if (position == InsertPosition::First)
        folder->root_tabs.prepend(tab);
    else
        folder->root_tabs.append(tab);
}

bool BlujayTabTree::has_folder(DeskFolderId folder_id) const
{
    return find_folder(folder_id) != nullptr;
}

Optional<BlujayTabTree::DeskFolderId> BlujayTabTree::folder_of(void* tab) const
{
    if (!tab)
        return {};
    auto* root = root_of(tab);
    return m_folder_of_root.get(root).copy();
}

Optional<String> BlujayTabTree::folder_title(DeskFolderId folder_id) const
{
    if (auto const* folder = find_folder(folder_id))
        return folder->title;
    return {};
}

BlujayTabTree::FolderMode BlujayTabTree::folder_mode(DeskFolderId folder_id) const
{
    if (auto const* folder = find_folder(folder_id))
        return folder->mode;
    return FolderMode::Default;
}

bool BlujayTabTree::is_folder_isolated(DeskFolderId folder_id) const
{
    return folder_mode(folder_id) == FolderMode::Isolated;
}

bool BlujayTabTree::is_folder_private(DeskFolderId folder_id) const
{
    return folder_mode(folder_id) == FolderMode::Private;
}

Optional<String> BlujayTabTree::folder_session_key(DeskFolderId folder_id) const
{
    if (auto const* folder = find_folder(folder_id))
        return folder->session_key;
    return {};
}

void BlujayTabTree::set_folder_mode(DeskFolderId folder_id, FolderMode mode, Optional<String> session_key)
{
    if (auto* folder = find_folder_mut(folder_id)) {
        folder->mode = mode;
        folder->session_key = AK::move(session_key);
    }
}

void BlujayTabTree::rename_folder(DeskFolderId folder_id, String title)
{
    if (auto* folder = find_folder_mut(folder_id))
        folder->title = AK::move(title);
}

bool BlujayTabTree::is_folder_collapsed(DeskFolderId folder_id) const
{
    if (auto const* folder = find_folder(folder_id))
        return folder->is_collapsed;
    return false;
}

void BlujayTabTree::set_folder_collapsed(DeskFolderId folder_id, bool collapsed)
{
    if (auto* folder = find_folder_mut(folder_id))
        folder->is_collapsed = collapsed;
}

bool BlujayTabTree::toggle_folder_collapsed(DeskFolderId folder_id)
{
    if (auto* folder = find_folder_mut(folder_id)) {
        folder->is_collapsed = !folder->is_collapsed;
        return folder->is_collapsed;
    }
    return false;
}

Vector<void*> BlujayTabTree::folder_tabs_leaves_first(DeskFolderId folder_id) const
{
    Vector<void*> result;
    auto const* folder = find_folder(folder_id);
    if (!folder)
        return result;

    HashTable<void*> visited;
    for (auto* root_tab : folder->root_tabs) {
        for (auto* tab : subtree_leaves_first(root_tab)) {
            if (!visited.contains(tab)) {
                visited.set(tab);
                result.append(tab);
            }
        }
    }
    return result;
}

Vector<void*> BlujayTabTree::folder_tabs_preorder(DeskFolderId folder_id, ReadonlySpan<void*> all_tabs) const
{
    Vector<void*> result;
    auto const* folder = find_folder(folder_id);
    if (!folder)
        return result;

    HashTable<void*> visited;
    for (auto* root_tab : folder->root_tabs) {
        for (auto* tab : subtree_preorder(root_tab, all_tabs)) {
            if (!visited.contains(tab)) {
                visited.set(tab);
                result.append(tab);
            }
        }
    }
    return result;
}

Vector<BlujayTabTree::DeskFolderId> BlujayTabTree::all_folder_ids() const
{
    Vector<DeskFolderId> ids;
    ids.ensure_capacity(m_folders.size());
    for (auto const& folder : m_folders)
        ids.append(folder.id);
    return ids;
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

    if (options.scope_root && live_tabs.contains(options.scope_root)) {
        emit_tree(emit_tree, options.scope_root, 0);
        return entries;
    }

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
        auto scan_root = [&](auto& self, void* node) -> void {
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
        scan_root(scan_root, tab);
        roots.append({ .tab = tab, .best_rank = best_rank, .original_index = i });
    }

    quick_sort(roots, [](RootInfo const& a, RootInfo const& b) {
        if (a.best_rank != b.best_rank)
            return a.best_rank < b.best_rank;
        return a.original_index < b.original_index;
    });

    for (auto const& root : roots)
        emit_tree(emit_tree, root.tab, 0);

    if (!options.respect_collapsed) {
        for (auto* tab : all_tabs) {
            if (tab && !emitted.contains(tab))
                entries.append({ .tab = tab, .depth = 0 });
        }
    }

    return entries;
}

Vector<BlujayTabTree::DeskEntry> BlujayTabTree::ordered_desk_entries(ReadonlySpan<void*> all_tabs, ReadonlySpan<void*> recent_tabs, DeskOrderOptions const& options) const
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

    struct SubtreeMetrics {
        size_t best_rank { NumericLimits<size_t>::max() };
        size_t live_count { 0 };
    };

    auto scan_subtree = [&](void* root_node) -> SubtreeMetrics {
        SubtreeMetrics metrics;
        HashTable<void*> seen;
        auto walk = [&](auto& self, void* node) -> void {
            if (!node || !live_tabs.contains(node) || seen.contains(node))
                return;
            seen.set(node);
            ++metrics.live_count;
            if (auto rank = recency_rank.get(node); rank.has_value())
                metrics.best_rank = min(metrics.best_rank, *rank);
            if (auto children = m_children.get(node); children.has_value()) {
                for (auto* child : *children) {
                    if (live_parent_of(child) == node)
                        self(self, child);
                }
            }
        };
        walk(walk, root_node);
        return metrics;
    };

    Vector<DeskEntry> entries;
    entries.ensure_capacity(all_tabs.size() + m_folders.size());
    HashTable<void*> emitted;

    auto emit_tab_tree = [&](auto& self, void* node, size_t depth) -> void {
        if (!node || !live_tabs.contains(node) || emitted.contains(node))
            return;
        emitted.set(node);
        auto descendants = count_live_descendants(node);
        bool collapsed = options.respect_collapsed && descendants > 0 && is_collapsed(node);
        entries.append({
            .kind = DeskEntry::Kind::Tab,
            .tab = node,
            .folder_id = 0,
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

    // Scoped Desk Folder mode: emit only the peer trees inside the stepped-into Desk folder at depth 0+.
    if (options.scope_folder_id.has_value()) {
        if (auto const* folder = find_folder(*options.scope_folder_id)) {
            struct PeerInfo {
                void* tab { nullptr };
                size_t best_rank { NumericLimits<size_t>::max() };
                size_t original_index { 0 };
            };
            Vector<PeerInfo> peers;
            for (size_t i = 0; i < folder->root_tabs.size(); ++i) {
                auto* peer = folder->root_tabs[i];
                if (!peer || !live_tabs.contains(peer))
                    continue;
                auto m = scan_subtree(peer);
                peers.append({ .tab = peer, .best_rank = m.best_rank, .original_index = i });
            }
            quick_sort(peers, [](PeerInfo const& a, PeerInfo const& b) {
                if (a.best_rank != b.best_rank)
                    return a.best_rank < b.best_rank;
                return a.original_index < b.original_index;
            });
            for (auto const& peer : peers)
                emit_tab_tree(emit_tab_tree, peer.tab, 0);
            return entries;
        }
    }

    // Unscoped Desk mode: interleave Desk folders and loose root tabs by best recency rank.
    struct TopItem {
        DeskEntry::Kind kind { DeskEntry::Kind::Tab };
        void* tab { nullptr };
        DeskFolderId folder_id { 0 };
        size_t best_rank { NumericLimits<size_t>::max() };
        size_t live_count { 0 };
        size_t original_index { 0 };
    };

    Vector<TopItem> top_items;
    HashTable<void*> folder_owned_roots;
    size_t next_order = 0;

    for (auto const& folder : m_folders) {
        size_t folder_best_rank = NumericLimits<size_t>::max();
        size_t folder_live_count = 0;
        for (auto* peer : folder.root_tabs) {
            if (!peer || !live_tabs.contains(peer))
                continue;
            folder_owned_roots.set(peer);
            auto m = scan_subtree(peer);
            folder_best_rank = min(folder_best_rank, m.best_rank);
            folder_live_count += m.live_count;
        }
        if (folder_live_count > 0) {
            top_items.append({
                .kind = DeskEntry::Kind::Folder,
                .tab = nullptr,
                .folder_id = folder.id,
                .best_rank = folder_best_rank,
                .live_count = folder_live_count,
                .original_index = next_order++,
            });
        }
    }

    for (auto* tab : all_tabs) {
        if (!tab || live_parent_of(tab) != nullptr || folder_owned_roots.contains(tab))
            continue;
        auto m = scan_subtree(tab);
        top_items.append({
            .kind = DeskEntry::Kind::Tab,
            .tab = tab,
            .folder_id = 0,
            .best_rank = m.best_rank,
            .live_count = m.live_count,
            .original_index = next_order++,
        });
    }

    quick_sort(top_items, [](TopItem const& a, TopItem const& b) {
        if (a.best_rank != b.best_rank)
            return a.best_rank < b.best_rank;
        return a.original_index < b.original_index;
    });

    for (auto const& item : top_items) {
        if (item.kind == DeskEntry::Kind::Tab) {
            emit_tab_tree(emit_tab_tree, item.tab, 0);
            continue;
        }

        auto const* folder = find_folder(item.folder_id);
        if (!folder)
            continue;
        bool collapsed = options.respect_collapsed && folder->is_collapsed;
        entries.append({
            .kind = DeskEntry::Kind::Folder,
            .tab = nullptr,
            .folder_id = folder->id,
            .depth = 0,
            .descendant_count = item.live_count,
            .is_collapsed = collapsed,
            .folder_mode = folder->mode,
        });
        if (!collapsed) {
            for (auto* peer : folder->root_tabs) {
                if (peer && live_tabs.contains(peer))
                    emit_tab_tree(emit_tab_tree, peer, 1);
            }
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
    for (auto const& folder : m_folders) {
        if (folder.mode == FolderMode::Private)
            continue;
        Vector<i64> ids;
        for (auto* root_tab : folder.root_tabs) {
            if (auto id = session_id_for_tab(root_tab); id.has_value())
                ids.append(*id);
        }
        if (!ids.is_empty()) {
            out.folders.append({
                .title = folder.title,
                .is_collapsed = folder.is_collapsed,
                .mode = folder.mode,
                .session_key = folder.session_key,
                .root_tab_ids = AK::move(ids),
            });
        }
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
    for (auto const& persisted : state.folders) {
        if (persisted.mode == FolderMode::Private)
            continue;
        Vector<void*> restored_roots;
        for (auto id : persisted.root_tab_ids) {
            if (auto tab = tab_for_session_id.get(id); tab.has_value() && *tab)
                restored_roots.append(*tab);
        }
        if (!restored_roots.is_empty())
            create_folder(persisted.title, restored_roots, persisted.is_collapsed, persisted.mode, persisted.session_key);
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

    JsonArray folders_array;
    for (auto const& folder : state.folders) {
        if (folder.root_tab_ids.is_empty())
            continue;
        JsonArray tab_ids;
        for (auto id : folder.root_tab_ids)
            tab_ids.must_append(id);
        JsonObject folder_object;
        folder_object.set(FOLDER_TITLE_KEY, folder.title);
        folder_object.set(FOLDER_COLLAPSED_KEY, folder.is_collapsed);
        if (folder.mode == FolderMode::Isolated) {
            folder_object.set(FOLDER_MODE_KEY, MUST(String::from_utf8("isolated"sv)));
            if (folder.session_key.has_value() && !folder.session_key->is_empty())
                folder_object.set(FOLDER_SESSION_KEY, *folder.session_key);
        }
        folder_object.set(FOLDER_TABS_KEY, AK::move(tab_ids));
        folders_array.must_append(AK::move(folder_object));
    }

    JsonObject tab_sessions_object;
    for (auto const& [id, session_key] : state.isolated_session_keys) {
        if (!session_key.is_empty())
            tab_sessions_object.set(String::number(id), session_key);
    }

    JsonObject root;
    root.set(VERSION_KEY, 1);
    root.set(CHILDREN_KEY, AK::move(children_object));
    if (!collapsed_array.is_empty())
        root.set(COLLAPSED_KEY, AK::move(collapsed_array));
    if (!titles_object.is_empty())
        root.set(TITLES_KEY, AK::move(titles_object));
    if (!folders_array.is_empty())
        root.set(FOLDERS_KEY, AK::move(folders_array));
    if (!tab_sessions_object.is_empty())
        root.set(TAB_SESSIONS_KEY, AK::move(tab_sessions_object));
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

    if (auto folders_array = root.get_array(FOLDERS_KEY); folders_array.has_value()) {
        folders_array->for_each([&](JsonValue const& element) {
            if (!element.is_object())
                return;
            auto const& obj = element.as_object();
            auto title = obj.get_string(FOLDER_TITLE_KEY).value_or(String {});
            bool collapsed = obj.get_bool(FOLDER_COLLAPSED_KEY).value_or(false);
            auto mode_str = obj.get_string(FOLDER_MODE_KEY);
            auto mode = (mode_str.has_value() && *mode_str == "isolated"sv) ? FolderMode::Isolated : FolderMode::Default;
            Optional<String> session_key;
            if (mode == FolderMode::Isolated) {
                if (auto key = obj.get_string(FOLDER_SESSION_KEY); key.has_value() && !key->is_empty())
                    session_key = *key;
            }
            Vector<i64> tab_ids;
            if (auto tabs = obj.get_array(FOLDER_TABS_KEY); tabs.has_value()) {
                tabs->for_each([&](JsonValue const& id_val) {
                    if (auto id = id_val.get_integer<i64>(); id.has_value())
                        tab_ids.append(*id);
                });
            }
            if (!tab_ids.is_empty()) {
                result.folders.append({
                    .title = AK::move(title),
                    .is_collapsed = collapsed,
                    .mode = mode,
                    .session_key = AK::move(session_key),
                    .root_tab_ids = AK::move(tab_ids),
                });
            }
        });
    }

    if (auto tab_sessions_object = root.get_object(TAB_SESSIONS_KEY); tab_sessions_object.has_value()) {
        tab_sessions_object->for_each_member([&](String const& key, JsonValue const& value) {
            auto id = key.to_number<i64>();
            if (!id.has_value() || !value.is_string())
                return;
            auto session_key = value.as_string();
            if (!session_key.is_empty())
                result.isolated_session_keys.set(*id, AK::move(session_key));
        });
    }

    return result;
}

}
