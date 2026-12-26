/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayTabTree.h>

using Ladybird::BlujayTabTree;

TEST_CASE(newest_children_come_first_under_parent)
{
    int tabs[4] {};
    auto* parent = &tabs[0];
    auto* child_a = &tabs[1];
    auto* child_b = &tabs[2];
    auto* child_c = &tabs[3];

    BlujayTabTree tree;
    tree.attach_child(child_a, parent);
    tree.attach_child(child_b, parent);
    tree.attach_child(child_c, parent);

    Array<void*, 4> all_tabs { parent, child_a, child_b, child_c };
    Array<void*, 4> recent_tabs { parent, child_c, child_b, child_a };

    auto entries = tree.ordered_entries(all_tabs, recent_tabs);
    EXPECT_EQ(entries.size(), 4uz);
    EXPECT_EQ(entries[0].tab, parent);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[1].tab, child_c);
    EXPECT_EQ(entries[1].depth, 1uz);
    EXPECT_EQ(entries[2].tab, child_b);
    EXPECT_EQ(entries[2].depth, 1uz);
    EXPECT_EQ(entries[3].tab, child_a);
    EXPECT_EQ(entries[3].depth, 1uz);
}

TEST_CASE(trees_are_sorted_by_most_recent_use_while_internal_layout_stays_fixed)
{
    int tabs[5] {};
    auto* tree1_root = &tabs[0];
    auto* tree1_child = &tabs[1];
    auto* tree1_grandchild = &tabs[2];
    auto* tree2_root = &tabs[3];
    auto* tree2_child = &tabs[4];

    BlujayTabTree tree;
    tree.attach_child(tree1_child, tree1_root);
    tree.attach_child(tree1_grandchild, tree1_child);
    tree.attach_child(tree2_child, tree2_root);

    Array<void*, 5> all_tabs { tree1_root, tree1_child, tree1_grandchild, tree2_root, tree2_child };

    // Using tree2's child lifts all of tree2 to the top while keeping tree2_root above tree2_child.
    Array<void*, 2> recent_tree2 { tree2_child, tree1_root };
    auto entries = tree.ordered_entries(all_tabs, recent_tree2);
    EXPECT_EQ(entries.size(), 5uz);
    EXPECT_EQ(entries[0].tab, tree2_root);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[1].tab, tree2_child);
    EXPECT_EQ(entries[1].depth, 1uz);
    EXPECT_EQ(entries[2].tab, tree1_root);
    EXPECT_EQ(entries[2].depth, 0uz);
    EXPECT_EQ(entries[3].tab, tree1_child);
    EXPECT_EQ(entries[3].depth, 1uz);
    EXPECT_EQ(entries[4].tab, tree1_grandchild);
    EXPECT_EQ(entries[4].depth, 2uz);

    // Using tree1's grandchild lifts all of tree1 back to the top without scrambling its depth order.
    Array<void*, 2> recent_tree1 { tree1_grandchild, tree2_child };
    entries = tree.ordered_entries(all_tabs, recent_tree1);
    EXPECT_EQ(entries[0].tab, tree1_root);
    EXPECT_EQ(entries[1].tab, tree1_child);
    EXPECT_EQ(entries[2].tab, tree1_grandchild);
    EXPECT_EQ(entries[3].tab, tree2_root);
    EXPECT_EQ(entries[4].tab, tree2_child);
}

TEST_CASE(removing_parent_promotes_children_up_one_level_in_place)
{
    int tabs[5] {};
    auto* root = &tabs[0];
    auto* child_a = &tabs[1];
    auto* grandchild_1 = &tabs[2];
    auto* grandchild_2 = &tabs[3];
    auto* child_b = &tabs[4];

    BlujayTabTree tree;
    tree.attach_child(child_b, root);
    tree.attach_child(child_a, root);
    tree.attach_child(grandchild_2, child_a);
    tree.attach_child(grandchild_1, child_a);

    // Remove intermediate parent child_a: its children stay in place under root, before child_b.
    tree.remove(child_a);
    EXPECT_EQ(tree.parent_of(child_a), nullptr);
    EXPECT_EQ(tree.parent_of(grandchild_1), root);
    EXPECT_EQ(tree.parent_of(grandchild_2), root);

    Array<void*, 4> remaining { root, grandchild_1, grandchild_2, child_b };
    Array<void*, 1> recent { root };
    auto entries = tree.ordered_entries(remaining, recent);
    EXPECT_EQ(entries.size(), 4uz);
    EXPECT_EQ(entries[0].tab, root);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[1].tab, grandchild_1);
    EXPECT_EQ(entries[1].depth, 1uz);
    EXPECT_EQ(entries[2].tab, grandchild_2);
    EXPECT_EQ(entries[2].depth, 1uz);
    EXPECT_EQ(entries[3].tab, child_b);
    EXPECT_EQ(entries[3].depth, 1uz);

    // Removing the root promotes its children to top-level roots.
    tree.remove(root);
    EXPECT_EQ(tree.parent_of(grandchild_1), nullptr);
    EXPECT_EQ(tree.parent_of(grandchild_2), nullptr);
    EXPECT_EQ(tree.parent_of(child_b), nullptr);
}

TEST_CASE(subtree_leaves_first_and_replace_and_cycle_guard)
{
    int tabs[5] {};
    auto* root = &tabs[0];
    auto* child = &tabs[1];
    auto* grandchild = &tabs[2];
    auto* sibling = &tabs[3];
    auto* replacement = &tabs[4];

    BlujayTabTree tree;
    tree.attach_child(child, root);
    tree.attach_child(grandchild, child);
    tree.attach_sibling(sibling, child);

    // Self-parenting and cycles are rejected.
    tree.attach_child(root, root);
    tree.attach_child(root, grandchild);
    EXPECT_EQ(tree.parent_of(root), nullptr);
    EXPECT_EQ(tree.parent_of(sibling), root);

    auto branch = tree.subtree_leaves_first(root);
    EXPECT_EQ(branch.size(), 4uz);
    EXPECT_EQ(branch[0], grandchild);
    EXPECT_EQ(branch[1], child);
    EXPECT_EQ(branch[2], sibling);
    EXPECT_EQ(branch[3], root);

    // Replacing a discarded tab preserves parent and child links.
    tree.replace(child, replacement);
    EXPECT_EQ(tree.parent_of(replacement), root);
    EXPECT_EQ(tree.parent_of(grandchild), replacement);
    EXPECT_EQ(tree.parent_of(child), nullptr);
    EXPECT_EQ(tree.depth_of(grandchild), 2uz);
}

TEST_CASE(session_persistence_round_trip_preserves_order)
{
    int tabs[4] {};
    auto* root = &tabs[0];
    auto* child_1 = &tabs[1];
    auto* child_2 = &tabs[2];
    auto* grandchild = &tabs[3];

    BlujayTabTree tree;
    tree.attach_child(child_2, root);
    tree.attach_child(child_1, root);
    tree.attach_child(grandchild, child_1);

    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(root, 10);
    id_for_tab.set(child_1, 11);
    id_for_tab.set(child_2, 12);
    id_for_tab.set(grandchild, 13);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);

    auto json = BlujayTabTree::serialize_session_state(saved);
    auto loaded = BlujayTabTree::deserialize_session_state(json);

    int restored_tabs[4] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(10, &restored_tabs[0]);
    tab_for_id.set(11, &restored_tabs[1]);
    tab_for_id.set(12, &restored_tabs[2]);
    tab_for_id.set(13, &restored_tabs[3]);

    BlujayTabTree restored;
    restored.restore_from_session_state(loaded, tab_for_id);

    Array<void*, 4> all_restored { &restored_tabs[0], &restored_tabs[1], &restored_tabs[2], &restored_tabs[3] };
    Array<void*, 1> recent { &restored_tabs[0] };
    auto entries = restored.ordered_entries(all_restored, recent);
    EXPECT_EQ(entries.size(), 4uz);
    EXPECT_EQ(entries[0].tab, &restored_tabs[0]);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[1].tab, &restored_tabs[1]);
    EXPECT_EQ(entries[1].depth, 1uz);
    EXPECT_EQ(entries[2].tab, &restored_tabs[3]);
    EXPECT_EQ(entries[2].depth, 2uz);
    EXPECT_EQ(entries[3].tab, &restored_tabs[2]);
    EXPECT_EQ(entries[3].depth, 1uz);
}

TEST_CASE(collapsing_hides_descendants_and_stepping_into_task_scopes_and_expands)
{
    int tabs[5] {};
    auto* task_root = &tabs[0];
    auto* child_a = &tabs[1];
    auto* grandchild = &tabs[2];
    auto* child_b = &tabs[3];
    auto* other_root = &tabs[4];

    BlujayTabTree tree;
    tree.attach_child(child_b, task_root);
    tree.attach_child(child_a, task_root);
    tree.attach_child(grandchild, child_a);
    tree.set_collapsed(task_root, true);

    Array<void*, 5> all_tabs { task_root, child_a, grandchild, child_b, other_root };
    Array<void*, 2> recent_tabs { task_root, other_root };

    BlujayTabTree::OrderOptions collapsed_options;
    collapsed_options.respect_collapsed = true;
    auto collapsed_entries = tree.ordered_entries(all_tabs, recent_tabs, collapsed_options);
    EXPECT_EQ(collapsed_entries.size(), 2uz);
    EXPECT_EQ(collapsed_entries[0].tab, task_root);
    EXPECT_EQ(collapsed_entries[0].descendant_count, 3uz);
    EXPECT_EQ(collapsed_entries[0].is_collapsed, true);
    EXPECT_EQ(collapsed_entries[1].tab, other_root);

    // Stepping into a collapsed task zooms to only its subtree and expands the scope root.
    BlujayTabTree::OrderOptions scoped_options;
    scoped_options.scope_root = task_root;
    scoped_options.respect_collapsed = true;
    auto scoped_entries = tree.ordered_entries(all_tabs, recent_tabs, scoped_options);
    EXPECT_EQ(scoped_entries.size(), 4uz);
    EXPECT_EQ(scoped_entries[0].tab, task_root);
    EXPECT_EQ(scoped_entries[0].depth, 0uz);
    EXPECT_EQ(scoped_entries[0].is_collapsed, false);
    EXPECT_EQ(scoped_entries[1].tab, child_a);
    EXPECT_EQ(scoped_entries[1].depth, 1uz);
    EXPECT_EQ(scoped_entries[2].tab, grandchild);
    EXPECT_EQ(scoped_entries[2].depth, 2uz);
    EXPECT_EQ(scoped_entries[3].tab, child_b);
    EXPECT_EQ(scoped_entries[3].depth, 1uz);
}

TEST_CASE(make_top_level_and_session_state_round_trip)
{
    int tabs[4] {};
    auto* root = &tabs[0];
    auto* child = &tabs[1];
    auto* grandchild = &tabs[2];
    auto* replacement = &tabs[3];

    BlujayTabTree tree;
    tree.attach_child(child, root);
    tree.attach_child(grandchild, child);
    tree.set_collapsed(child, true);
    tree.set_custom_title(child, MUST(String::from_utf8("Trip research"sv)));

    // Detaching child makes it a top-level tab while keeping grandchild attached beneath it.
    tree.make_top_level(child);
    EXPECT_EQ(tree.parent_of(child), nullptr);
    EXPECT_EQ(tree.parent_of(grandchild), child);

    // Replacing a discarded tab preserves collapsed state and custom task title.
    tree.replace(child, replacement);
    EXPECT_EQ(tree.is_collapsed(replacement), true);
    EXPECT_EQ(tree.custom_title(replacement), Optional<String> { MUST(String::from_utf8("Trip research"sv)) });

    Array<void*, 3> all_live { root, replacement, grandchild };
    auto preorder = tree.subtree_preorder(replacement, all_live);
    EXPECT_EQ(preorder.size(), 2uz);
    EXPECT_EQ(preorder[0], replacement);
    EXPECT_EQ(preorder[1], grandchild);

    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(root, 1);
    id_for_tab.set(replacement, 2);
    id_for_tab.set(grandchild, 3);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);

    auto json = BlujayTabTree::serialize_session_state(saved);
    auto decoded = BlujayTabTree::deserialize_session_state(json);

    int restored_tabs[3] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(1, &restored_tabs[0]);
    tab_for_id.set(2, &restored_tabs[1]);
    tab_for_id.set(3, &restored_tabs[2]);

    BlujayTabTree restored;
    restored.restore_from_session_state(decoded, tab_for_id);
    EXPECT_EQ(restored.parent_of(&restored_tabs[2]), &restored_tabs[1]);
    EXPECT_EQ(restored.is_collapsed(&restored_tabs[1]), true);
    EXPECT_EQ(restored.custom_title(&restored_tabs[1]), Optional<String> { MUST(String::from_utf8("Trip research"sv)) });
}

TEST_CASE(convert_to_folder_flattens_one_level_and_preserves_grandchildren)
{
    int tabs[5] {};
    auto* search = &tabs[0];
    auto* article_a = &tabs[1];
    auto* deep_a1 = &tabs[2];
    auto* article_b = &tabs[3];
    auto* loose = &tabs[4];

    BlujayTabTree tree;
    tree.attach_child(article_b, search);
    tree.attach_child(article_a, search);
    tree.attach_child(deep_a1, article_a);

    auto folder_id = tree.convert_to_folder(search, MUST(String::from_utf8("Gravel bikes"sv)));
    EXPECT(folder_id != 0);
    EXPECT_EQ(tree.folder_of(search), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.folder_of(article_a), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.folder_of(deep_a1), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.folder_of(article_b), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.folder_of(loose), Optional<BlujayTabTree::DeskFolderId> {});

    // Flattened 1 level: search, article_a, article_b are now peer roots (no parent), while deep_a1 stays under article_a.
    EXPECT_EQ(tree.parent_of(search), nullptr);
    EXPECT_EQ(tree.parent_of(article_a), nullptr);
    EXPECT_EQ(tree.parent_of(article_b), nullptr);
    EXPECT_EQ(tree.parent_of(deep_a1), article_a);

    // Stepping into the folder shows only the folder's peers at depth 0 and deep_a1 at depth 1.
    Array<void*, 5> all_tabs { search, article_a, deep_a1, article_b, loose };
    Array<void*, 5> recent_tabs { search, article_a, deep_a1, article_b, loose };
    BlujayTabTree::DeskOrderOptions scoped;
    scoped.scope_folder_id = folder_id;
    auto entries = tree.ordered_desk_entries(all_tabs, recent_tabs, scoped);
    EXPECT_EQ(entries.size(), 4uz);
    EXPECT_EQ(entries[0].tab, search);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[1].tab, article_a);
    EXPECT_EQ(entries[1].depth, 0uz);
    EXPECT_EQ(entries[2].tab, deep_a1);
    EXPECT_EQ(entries[2].depth, 1uz);
    EXPECT_EQ(entries[3].tab, article_b);
    EXPECT_EQ(entries[3].depth, 0uz);

    // Closing the original launchpad tab does not destroy the folder or displace its peers.
    tree.remove(search);
    EXPECT(tree.has_folder(folder_id));
    EXPECT_EQ(tree.folder_of(article_a), Optional<BlujayTabTree::DeskFolderId> { folder_id });
}

TEST_CASE(single_tab_folder_dissolves_at_zero_and_supports_collapsed_desk_row)
{
    int tabs[3] {};
    auto* first = &tabs[0];
    auto* fresh = &tabs[1];
    auto* other = &tabs[2];

    BlujayTabTree tree;
    auto folder_id = tree.convert_to_folder(first, MUST(String::from_utf8("Project X"sv)));
    EXPECT(tree.has_folder(folder_id));

    // A fresh tab opened while inside the folder lands as a peer root inside that folder.
    tree.add_to_folder(fresh, folder_id, BlujayTabTree::InsertPosition::First);
    EXPECT_EQ(tree.folder_of(fresh), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.parent_of(fresh), nullptr);

    // Collapsing the folder shows a single Desk folder row alongside loose tabs.
    tree.set_folder_collapsed(folder_id, true);
    Array<void*, 3> all_tabs { first, fresh, other };
    Array<void*, 3> recent_tabs { fresh, other, first };
    BlujayTabTree::DeskOrderOptions unscoped;
    unscoped.respect_collapsed = true;
    auto entries = tree.ordered_desk_entries(all_tabs, recent_tabs, unscoped);
    EXPECT_EQ(entries.size(), 2uz);
    EXPECT_EQ(entries[0].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(entries[0].folder_id, folder_id);
    EXPECT_EQ(entries[0].descendant_count, 2uz);
    EXPECT_EQ(entries[0].is_collapsed, true);
    EXPECT_EQ(entries[1].kind, BlujayTabTree::DeskEntry::Kind::Tab);
    EXPECT_EQ(entries[1].tab, other);

    // Folder stays alive at 1 tab and dissolves only at 0.
    tree.remove(fresh);
    EXPECT(tree.has_folder(folder_id));
    tree.remove(first);
    EXPECT(!tree.has_folder(folder_id));
}

TEST_CASE(desk_folder_replace_dissolve_and_session_persistence)
{
    int tabs[4] {};
    auto* a = &tabs[0];
    auto* b = &tabs[1];
    auto* b_child = &tabs[2];
    auto* a_discarded = &tabs[3];

    BlujayTabTree tree;
    tree.attach_child(b_child, b);
    Array<void*, 2> peers { a, b };
    auto folder_id = tree.create_folder(MUST(String::from_utf8("Weekend trip"sv)), peers, true);
    EXPECT(folder_id != 0);

    // Replacing a discarded tab preserves folder membership.
    tree.replace(a, a_discarded);
    EXPECT_EQ(tree.folder_of(a_discarded), Optional<BlujayTabTree::DeskFolderId> { folder_id });
    EXPECT_EQ(tree.folder_of(a), Optional<BlujayTabTree::DeskFolderId> {});

    // Persist and restore Desk folders.
    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(a_discarded, 100);
    id_for_tab.set(b, 101);
    id_for_tab.set(b_child, 102);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);
    auto json = BlujayTabTree::serialize_session_state(saved);
    auto decoded = BlujayTabTree::deserialize_session_state(json);

    int restored_tabs[3] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(100, &restored_tabs[0]);
    tab_for_id.set(101, &restored_tabs[1]);
    tab_for_id.set(102, &restored_tabs[2]);

    BlujayTabTree restored;
    restored.restore_from_session_state(decoded, tab_for_id);
    auto restored_folder_id = restored.folder_of(&restored_tabs[0]);
    EXPECT(restored_folder_id.has_value());
    EXPECT_EQ(restored.folder_of(&restored_tabs[1]), restored_folder_id);
    EXPECT_EQ(restored.folder_of(&restored_tabs[2]), restored_folder_id);
    EXPECT_EQ(restored.folder_title(*restored_folder_id), Optional<String> { MUST(String::from_utf8("Weekend trip"sv)) });
    EXPECT_EQ(restored.is_folder_collapsed(*restored_folder_id), true);

    // Direct children are exposed before removal so undo can re-attach promoted children.
    auto direct = restored.direct_children(&restored_tabs[1]);
    EXPECT_EQ(direct.size(), 1u);
    EXPECT_EQ(direct[0], &restored_tabs[2]);

    // Closing all tabs in a folder removes the folder automatically.
    for (auto* tab : restored.folder_tabs_leaves_first(*restored_folder_id))
        restored.remove(tab);
    EXPECT(!restored.has_folder(*restored_folder_id));
}

TEST_CASE(private_desk_folder_mode_session_key_and_ephemeral_persistence)
{
    int tabs[4] {};
    auto* priv_a = &tabs[0];
    auto* priv_child = &tabs[1];
    auto* normal_a = &tabs[2];
    auto* normal_b = &tabs[3];

    BlujayTabTree tree;
    auto session_key = MUST(String::from_utf8("private-folder-test-1"sv));
    Array<void*, 1> priv_roots { priv_a };
    auto priv_folder = tree.create_folder(MUST(String::from_utf8("Private"sv)), priv_roots, true, BlujayTabTree::FolderMode::Private, session_key);
    EXPECT(priv_folder != 0);
    EXPECT(tree.is_folder_private(priv_folder));
    EXPECT_EQ(tree.folder_mode(priv_folder), BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(tree.folder_session_key(priv_folder), Optional<String> { session_key });

    // Forking a child from a tab inside the Private folder inherits folder membership.
    tree.attach_child(priv_child, priv_a);
    EXPECT_EQ(tree.folder_of(priv_child), Optional<BlujayTabTree::DeskFolderId> { priv_folder });

    // Create a sibling Default folder.
    Array<void*, 2> normal_roots { normal_a, normal_b };
    auto normal_folder = tree.create_folder(MUST(String::from_utf8("Work"sv)), normal_roots, false);
    EXPECT(!tree.is_folder_private(normal_folder));
    EXPECT_EQ(tree.folder_mode(normal_folder), BlujayTabTree::FolderMode::Default);
    EXPECT(!tree.folder_session_key(normal_folder).has_value());

    // Ordered Desk entries expose folder_mode for Private folder rows.
    Array<void*, 4> all_tabs { priv_a, priv_child, normal_a, normal_b };
    Array<void*, 4> recent_tabs { priv_a, normal_a, priv_child, normal_b };
    BlujayTabTree::DeskOrderOptions unscoped;
    unscoped.respect_collapsed = true;
    auto entries = tree.ordered_desk_entries(all_tabs, recent_tabs, unscoped);
    EXPECT_EQ(entries[0].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(entries[0].folder_id, priv_folder);
    EXPECT_EQ(entries[0].folder_mode, BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(entries[0].descendant_count, 2uz);

    // Session persistence skips Private folders while retaining Default folders.
    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(priv_a, 1);
    id_for_tab.set(priv_child, 2);
    id_for_tab.set(normal_a, 3);
    id_for_tab.set(normal_b, 4);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);
    EXPECT_EQ(saved.folders.size(), 1uz);
    EXPECT_EQ(saved.folders[0].title, MUST(String::from_utf8("Work"sv)));
}

TEST_CASE(isolated_folder_and_standalone_tab_session_persistence_and_empty_folders)
{
    int tabs[4] {};
    auto* iso_a = &tabs[0];
    auto* iso_b = &tabs[1];
    auto* standalone_iso = &tabs[2];
    auto* standalone_priv = &tabs[3];

    BlujayTabTree tree;
    auto container_a = MUST(String::from_utf8("isolated-work-1"sv));
    auto container_solo = MUST(String::from_utf8("isolated-solo-2"sv));
    auto priv_key = MUST(String::from_utf8("blujay-private-3"sv));

    // Empty newly created Desk folder stays alive when scoped and prunes cleanly when empty.
    auto empty_folder = tree.create_empty_folder(MUST(String::from_utf8("Work"sv)), BlujayTabTree::FolderMode::Isolated, container_a);
    EXPECT(tree.has_folder(empty_folder));
    EXPECT(tree.is_folder_isolated(empty_folder));
    EXPECT_EQ(tree.folder_session_key(empty_folder), Optional<String> { container_a });

    Array<void*, 4> all_tabs { iso_a, iso_b, standalone_iso, standalone_priv };
    Array<void*, 4> recent_tabs { iso_a, iso_b, standalone_iso, standalone_priv };
    BlujayTabTree::DeskOrderOptions scoped;
    scoped.scope_folder_id = empty_folder;
    EXPECT_EQ(tree.ordered_desk_entries(all_tabs, recent_tabs, scoped).size(), 0uz);

    tree.prune_folder_if_empty(empty_folder);
    EXPECT(!tree.has_folder(empty_folder));

    // Convert a standalone Isolated tab into a folder preserves Isolated mode & session_key.
    tree.attach_child(iso_b, iso_a);
    auto iso_folder = tree.convert_to_folder(iso_a, MUST(String::from_utf8("Work"sv)), BlujayTabTree::FolderMode::Isolated, container_a);
    EXPECT(tree.is_folder_isolated(iso_folder));
    EXPECT_EQ(tree.folder_session_key(iso_folder), Optional<String> { container_a });

    // Convert a standalone Private tab into a folder preserves Private mode & session_key.
    auto priv_folder = tree.convert_to_folder(standalone_priv, MUST(String::from_utf8("Private"sv)), BlujayTabTree::FolderMode::Private, priv_key);
    EXPECT(tree.is_folder_private(priv_folder));
    EXPECT_EQ(tree.folder_session_key(priv_folder), Optional<String> { priv_key });

    // Persist and restore Isolated folder + standalone Isolated tab session key (skipping Private folder).
    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(iso_a, 10);
    id_for_tab.set(iso_b, 11);
    id_for_tab.set(standalone_iso, 12);
    id_for_tab.set(standalone_priv, 13);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);
    saved.isolated_session_keys.set(10, container_a);
    saved.isolated_session_keys.set(11, container_a);
    saved.isolated_session_keys.set(12, container_solo);

    auto json = BlujayTabTree::serialize_session_state(saved);
    auto decoded = BlujayTabTree::deserialize_session_state(json);

    EXPECT_EQ(decoded.folders.size(), 1uz);
    EXPECT_EQ(decoded.folders[0].mode, BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(decoded.folders[0].session_key, Optional<String> { container_a });
    EXPECT_EQ(decoded.isolated_session_keys.get(12).copy(), Optional<String> { container_solo });

    int restored_tabs[3] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(10, &restored_tabs[0]);
    tab_for_id.set(11, &restored_tabs[1]);
    tab_for_id.set(12, &restored_tabs[2]);

    BlujayTabTree restored;
    restored.restore_from_session_state(decoded, tab_for_id);
    auto restored_folder = restored.folder_of(&restored_tabs[0]);
    EXPECT(restored_folder.has_value());
    EXPECT(restored.is_folder_isolated(*restored_folder));
    EXPECT_EQ(restored.folder_session_key(*restored_folder), Optional<String> { container_a });
}

TEST_CASE(nested_desk_folders_hierarchy_recency_and_session_inheritance)
{
    int tabs[6] {};
    auto* work_direct = &tabs[0];
    auto* pr_tab = &tabs[1];
    auto* docs_tab = &tabs[2];
    auto* secret_tab = &tabs[3];
    auto* separate_iso_tab = &tabs[4];
    auto* loose_tab = &tabs[5];

    BlujayTabTree tree;
    auto work_key = MUST(String::from_utf8("isolated-work"sv));
    auto separate_key = MUST(String::from_utf8("isolated-admin"sv));
    auto priv_key = MUST(String::from_utf8("blujay-private-1"sv));

    Array<void*, 1> work_roots { work_direct };
    auto work = tree.create_folder(MUST(String::from_utf8("Work"sv)), work_roots, false, BlujayTabTree::FolderMode::Isolated, work_key);

    // Organizational subfolder inside Isolated parent inherits parent's Isolated session.
    Array<void*, 1> pr_roots { pr_tab };
    auto prs = tree.create_folder(MUST(String::from_utf8("PRs"sv)), pr_roots, false, BlujayTabTree::FolderMode::Default, {}, work);
    EXPECT_EQ(tree.parent_folder_of(prs), Optional<BlujayTabTree::DeskFolderId> { work });
    EXPECT_EQ(tree.own_folder_mode(prs), BlujayTabTree::FolderMode::Default);
    EXPECT_EQ(tree.folder_mode(prs), BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(tree.folder_session_key(prs), Optional<String> { work_key });
    EXPECT(!tree.own_folder_session_key(prs).has_value());
    EXPECT(tree.is_folder_ancestor(work, prs));
    EXPECT(!tree.is_folder_ancestor(prs, work));
    EXPECT(tree.is_tab_in_folder(pr_tab, work));
    EXPECT(tree.is_tab_in_folder(pr_tab, prs));

    // Grandchild organizational folder still inherits Work's Isolated session; Private grandchild overrides it.
    Array<void*, 1> docs_roots { docs_tab };
    auto docs = tree.create_folder(MUST(String::from_utf8("Docs"sv)), docs_roots, true, BlujayTabTree::FolderMode::Default, {}, prs);
    Array<void*, 1> secret_roots { secret_tab };
    auto secret = tree.create_folder(MUST(String::from_utf8("Secret"sv)), secret_roots, false, BlujayTabTree::FolderMode::Private, priv_key, prs);
    Array<void*, 1> admin_roots { separate_iso_tab };
    auto admin = tree.create_folder(MUST(String::from_utf8("Admin"sv)), admin_roots, false, BlujayTabTree::FolderMode::Isolated, separate_key, work);

    EXPECT_EQ(tree.folder_mode(docs), BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(tree.folder_session_key(docs), Optional<String> { work_key });
    EXPECT_EQ(tree.own_folder_mode(secret), BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(tree.folder_mode(secret), BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(tree.folder_session_key(secret), Optional<String> { priv_key });
    EXPECT_EQ(tree.own_folder_mode(admin), BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(tree.folder_session_key(admin), Optional<String> { separate_key });

    // Breadcrumb ancestor chain runs top-down.
    auto chain = tree.folder_ancestors_and_self(docs);
    EXPECT_EQ(chain.size(), 3uz);
    EXPECT_EQ(chain[0], work);
    EXPECT_EQ(chain[1], prs);
    EXPECT_EQ(chain[2], docs);

    // Unscoped Desk ordering emits nested folders at depth 0, 1, 2 with total descendant tab counts.
    Array<void*, 6> all_tabs { work_direct, pr_tab, docs_tab, secret_tab, separate_iso_tab, loose_tab };
    Array<void*, 6> recent_tabs { docs_tab, loose_tab, separate_iso_tab, pr_tab, secret_tab, work_direct };
    BlujayTabTree::DeskOrderOptions unscoped;
    unscoped.respect_collapsed = true;
    auto entries = tree.ordered_desk_entries(all_tabs, recent_tabs, unscoped);
    // Work rises above loose_tab because docs_tab (deep inside Work) is most recent.
    EXPECT_EQ(entries[0].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(entries[0].folder_id, work);
    EXPECT_EQ(entries[0].depth, 0uz);
    EXPECT_EQ(entries[0].descendant_count, 5uz);
    EXPECT_EQ(entries[0].own_folder_mode, BlujayTabTree::FolderMode::Isolated);

    // Inside Work: PRs (has most recent docs_tab) comes first at depth 1, then Docs (collapsed) at depth 2.
    EXPECT_EQ(entries[1].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(entries[1].folder_id, prs);
    EXPECT_EQ(entries[1].depth, 1uz);
    EXPECT_EQ(entries[1].descendant_count, 3uz);
    EXPECT_EQ(entries[1].folder_mode, BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(entries[1].own_folder_mode, BlujayTabTree::FolderMode::Default);

    EXPECT_EQ(entries[2].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(entries[2].folder_id, docs);
    EXPECT_EQ(entries[2].depth, 2uz);
    EXPECT_EQ(entries[2].is_collapsed, true);
    EXPECT_EQ(entries[2].descendant_count, 1uz);

    // Scoped inside Work shows PRs, Admin, and work_direct at depth 0.
    BlujayTabTree::DeskOrderOptions scoped_work;
    scoped_work.scope_folder_id = work;
    scoped_work.respect_collapsed = true;
    auto scoped_entries = tree.ordered_desk_entries(all_tabs, recent_tabs, scoped_work);
    EXPECT_EQ(scoped_entries[0].kind, BlujayTabTree::DeskEntry::Kind::Folder);
    EXPECT_EQ(scoped_entries[0].folder_id, prs);
    EXPECT_EQ(scoped_entries[0].depth, 0uz);

    // Leaves-first closes nested subfolder tabs before parent's direct tabs.
    auto leaves = tree.folder_tabs_leaves_first(work);
    EXPECT_EQ(leaves.size(), 5uz);
    EXPECT_EQ(leaves.last(), work_direct);
}

TEST_CASE(nested_desk_folders_convert_move_and_persistence_round_trip)
{
    int tabs[4] {};
    auto* only_tab = &tabs[0];
    auto* child_tab = &tabs[1];
    auto* sibling_tab = &tabs[2];
    auto* priv_tab = &tabs[3];

    BlujayTabTree tree;
    auto iso_key = MUST(String::from_utf8("isolated-project"sv));
    auto priv_key = MUST(String::from_utf8("blujay-private-2"sv));

    // Parent folder has a single tab with a child; converting that tab creates a subfolder without dissolving parent!
    tree.attach_child(child_tab, only_tab);
    Array<void*, 1> parent_roots { only_tab };
    auto parent = tree.create_folder(MUST(String::from_utf8("Project"sv)), parent_roots, false, BlujayTabTree::FolderMode::Isolated, iso_key);

    auto sub = tree.convert_to_folder(only_tab, MUST(String::from_utf8("Research"sv)));
    EXPECT(sub != 0 && sub != parent);
    EXPECT(tree.has_folder(parent));
    EXPECT_EQ(tree.parent_folder_of(sub), Optional<BlujayTabTree::DeskFolderId> { parent });
    EXPECT(tree.direct_folder_root_tabs(parent).is_empty());
    EXPECT_EQ(tree.folder_of(only_tab), Optional<BlujayTabTree::DeskFolderId> { sub });
    EXPECT_EQ(tree.folder_of(child_tab), Optional<BlujayTabTree::DeskFolderId> { sub });
    EXPECT_EQ(tree.folder_mode(sub), BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(tree.folder_session_key(sub), Optional<String> { iso_key });

    // Cycle check: moving parent into its own descendant subfolder is rejected.
    tree.move_folder(parent, sub);
    EXPECT_EQ(tree.parent_folder_of(parent), Optional<BlujayTabTree::DeskFolderId> {});
    EXPECT_EQ(tree.parent_folder_of(sub), Optional<BlujayTabTree::DeskFolderId> { parent });

    // Add a Private subfolder and a Normal sibling folder; move sibling into parent.
    Array<void*, 1> priv_roots { priv_tab };
    auto priv_sub = tree.create_folder(MUST(String::from_utf8("Scratch"sv)), priv_roots, false, BlujayTabTree::FolderMode::Private, priv_key, parent);
    EXPECT(tree.is_folder_private(priv_sub));

    Array<void*, 1> sib_roots { sibling_tab };
    auto sib_folder = tree.create_folder(MUST(String::from_utf8("Notes"sv)), sib_roots, true);
    tree.move_folder(sib_folder, parent);
    EXPECT_EQ(tree.parent_folder_of(sib_folder), Optional<BlujayTabTree::DeskFolderId> { parent });

    // Persist and restore: parent (0 direct tabs, 2 non-private subfolders) round-trips; Private subfolder is omitted.
    HashMap<void*, i64> id_for_tab;
    id_for_tab.set(only_tab, 1);
    id_for_tab.set(child_tab, 2);
    id_for_tab.set(sibling_tab, 3);
    id_for_tab.set(priv_tab, 4);

    BlujayTabTree::SessionState saved;
    tree.collect_session_state([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);
    EXPECT_EQ(saved.folders.size(), 1uz);
    EXPECT_EQ(saved.folders[0].title, MUST(String::from_utf8("Project"sv)));
    EXPECT(saved.folders[0].root_tab_ids.is_empty());
    EXPECT_EQ(saved.folders[0].child_folders.size(), 2uz);

    auto json = BlujayTabTree::serialize_session_state(saved);
    auto decoded = BlujayTabTree::deserialize_session_state(json);

    int restored_tabs[3] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(1, &restored_tabs[0]);
    tab_for_id.set(2, &restored_tabs[1]);
    tab_for_id.set(3, &restored_tabs[2]);

    BlujayTabTree restored;
    restored.restore_from_session_state(decoded, tab_for_id);
    auto restored_sub = restored.folder_of(&restored_tabs[0]);
    EXPECT(restored_sub.has_value());
    EXPECT_EQ(restored.folder_title(*restored_sub), Optional<String> { MUST(String::from_utf8("Research"sv)) });
    auto restored_parent = restored.parent_folder_of(*restored_sub);
    EXPECT(restored_parent.has_value());
    EXPECT_EQ(restored.folder_title(*restored_parent), Optional<String> { MUST(String::from_utf8("Project"sv)) });
    EXPECT_EQ(restored.own_folder_mode(*restored_parent), BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(restored.folder_session_key(*restored_sub), Optional<String> { iso_key });

    auto restored_notes = restored.folder_of(&restored_tabs[2]);
    EXPECT(restored_notes.has_value());
    EXPECT_EQ(restored.parent_folder_of(*restored_notes), restored_parent);
    EXPECT_EQ(restored.is_folder_collapsed(*restored_notes), true);

    // Moving the only tab out of Research into Project dissolves Research while keeping Project alive.
    restored.remove(&restored_tabs[1]);
    restored.add_to_folder(&restored_tabs[0], *restored_parent);
    EXPECT(!restored.has_folder(*restored_sub));
    EXPECT(restored.has_folder(*restored_parent));
    EXPECT_EQ(restored.folder_of(&restored_tabs[0]), restored_parent);
}

TEST_CASE(blujay_revert_promoted_folder_untouched_and_modified)
{
    int tabs[6] {};
    auto* root = &tabs[0];
    auto* child1 = &tabs[1];
    auto* child2 = &tabs[2];
    auto* grandchild = &tabs[3];
    auto* extra = &tabs[4];
    auto* outer_parent = &tabs[5];

    // 1. Leaf tab at Desk root reverts cleanly.
    {
        BlujayTabTree tree;
        auto title = MUST(String::from_utf8("Docs"sv));
        auto folder_id = tree.convert_to_folder(root, title);
        EXPECT(tree.has_folder(folder_id));
        EXPECT(tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(!tree.has_folder(folder_id));
        EXPECT(!tree.folder_of(root).has_value());
        EXPECT_EQ(tree.parent_of(root), nullptr);
    }

    // 2. Branch with children & grandchildren restores exact tree structure.
    {
        BlujayTabTree tree;
        tree.attach_child(child1, root, BlujayTabTree::InsertPosition::Last);
        tree.attach_child(child2, root, BlujayTabTree::InsertPosition::Last);
        tree.attach_child(grandchild, child1, BlujayTabTree::InsertPosition::Last);

        auto original_children = tree.direct_children(root);
        auto title = MUST(String::from_utf8("Research"sv));
        auto folder_id = tree.convert_to_folder(root, title);
        auto tab_count = tree.folder_tabs_leaves_first(folder_id).size();
        EXPECT_EQ(tab_count, 4uz);
        EXPECT(!tree.has_children(root));
        EXPECT_EQ(tree.folder_of(child1), Optional<BlujayTabTree::DeskFolderId> { folder_id });

        EXPECT(tree.revert_promoted_folder(folder_id, root, original_children, nullptr, title, BlujayTabTree::FolderMode::Default, tab_count));
        EXPECT(!tree.has_folder(folder_id));
        EXPECT(!tree.folder_of(root).has_value());
        auto restored_children = tree.direct_children(root);
        EXPECT_EQ(restored_children.size(), 2uz);
        EXPECT_EQ(restored_children[0], child1);
        EXPECT_EQ(restored_children[1], child2);
        EXPECT_EQ(tree.parent_of(grandchild), child1);
    }

    // 3. Only tab inside an enclosing Desk folder reverts back into the enclosing folder without pruning it.
    {
        BlujayTabTree tree;
        Array<void*, 1> outer_roots { root };
        auto outer = tree.create_folder(MUST(String::from_utf8("Project"sv)), outer_roots);
        auto title = MUST(String::from_utf8("Spec"sv));
        auto sub = tree.convert_to_folder(root, title);
        EXPECT_EQ(tree.parent_folder_of(sub), Optional<BlujayTabTree::DeskFolderId> { outer });
        EXPECT(tree.direct_folder_root_tabs(outer).is_empty());

        EXPECT(tree.revert_promoted_folder(sub, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(!tree.has_folder(sub));
        EXPECT(tree.has_folder(outer));
        EXPECT_EQ(tree.folder_of(root), Optional<BlujayTabTree::DeskFolderId> { outer });
        EXPECT(tree.direct_child_folders(outer).is_empty());
    }

    // 4. Mid-level parent tab under another parent tab restores under its original parent tab.
    {
        BlujayTabTree tree;
        tree.attach_child(root, outer_parent, BlujayTabTree::InsertPosition::Last);
        tree.attach_child(child1, root, BlujayTabTree::InsertPosition::Last);
        auto original_children = tree.direct_children(root);
        auto title = MUST(String::from_utf8("Mid"sv));
        auto folder_id = tree.convert_to_folder(root, title);
        auto tab_count = tree.folder_tabs_leaves_first(folder_id).size();

        EXPECT(tree.revert_promoted_folder(folder_id, root, original_children, outer_parent, title, BlujayTabTree::FolderMode::Default, tab_count));
        EXPECT(!tree.has_folder(folder_id));
        EXPECT_EQ(tree.parent_of(root), outer_parent);
        EXPECT_EQ(tree.parent_of(child1), root);
    }

    // 5. Refuses to revert when modified: added peer tab, forked child tab, added subfolder, renamed, or mode changed.
    auto make_promoted = [&](BlujayTabTree& tree) {
        auto title = MUST(String::from_utf8("Docs"sv));
        return tree.convert_to_folder(root, title);
    };
    auto title = MUST(String::from_utf8("Docs"sv));

    // Added peer tab
    {
        BlujayTabTree tree;
        auto folder_id = make_promoted(tree);
        tree.add_to_folder(extra, folder_id);
        EXPECT(!tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(tree.has_folder(folder_id));
    }
    // Forked child tab under original root
    {
        BlujayTabTree tree;
        auto folder_id = make_promoted(tree);
        tree.attach_child(extra, root);
        EXPECT(!tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(tree.has_folder(folder_id));
    }
    // Added subfolder
    {
        BlujayTabTree tree;
        auto folder_id = make_promoted(tree);
        tree.create_empty_folder(MUST(String::from_utf8("Sub"sv)), BlujayTabTree::FolderMode::Default, {}, folder_id);
        EXPECT(!tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(tree.has_folder(folder_id));
    }
    // Renamed folder
    {
        BlujayTabTree tree;
        auto folder_id = make_promoted(tree);
        tree.rename_folder(folder_id, MUST(String::from_utf8("Renamed"sv)));
        EXPECT(!tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(tree.has_folder(folder_id));
    }
    // Changed folder mode
    {
        BlujayTabTree tree;
        auto folder_id = make_promoted(tree);
        tree.set_folder_mode(folder_id, BlujayTabTree::FolderMode::Private, MUST(String::from_utf8("priv-1"sv)));
        EXPECT(!tree.revert_promoted_folder(folder_id, root, {}, nullptr, title, BlujayTabTree::FolderMode::Default, 1));
        EXPECT(tree.has_folder(folder_id));
    }
}

TEST_CASE(sole_item_in_folder_guard_and_stacked_ephemeral_revert)
{
    int tabs[5] {};
    auto* root = &tabs[0];
    auto* child1 = &tabs[1];
    auto* child2 = &tabs[2];
    auto* grandchild = &tabs[3];
    auto* sibling = &tabs[4];

    // Loose tab at Desk root is never the sole item in a folder.
    {
        BlujayTabTree tree;
        EXPECT(!tree.is_sole_item_in_folder(root));
        auto f1 = tree.convert_to_folder(root, MUST(String::from_utf8("Leaf"sv)));
        EXPECT(tree.is_sole_item_in_folder(root));

        // Adding a sibling tab or a child subfolder means root is no longer the sole item.
        tree.add_to_folder(sibling, f1);
        EXPECT(!tree.is_sole_item_in_folder(root));
        tree.remove(sibling);
        EXPECT(tree.is_sole_item_in_folder(root));

        auto sub = tree.create_empty_folder(MUST(String::from_utf8("Sub"sv)), BlujayTabTree::FolderMode::Default, {}, f1);
        EXPECT(!tree.is_sole_item_in_folder(root));
        tree.prune_folder_if_empty(sub);
        EXPECT(tree.is_sole_item_in_folder(root));
    }

    // A nested child tab inside a folder is NOT the sole item (promoting it leaves its parent tab in the folder).
    {
        BlujayTabTree tree;
        tree.attach_child(child1, root, BlujayTabTree::InsertPosition::Last);
        tree.attach_child(grandchild, child1, BlujayTabTree::InsertPosition::Last);
        Array<void*, 1> roots { root };
        (void)tree.create_folder(MUST(String::from_utf8("Work"sv)), roots);
        EXPECT(tree.is_sole_item_in_folder(root));
        EXPECT(!tree.is_sole_item_in_folder(child1));
    }

    // Stacked ad-hoc promotion (branch -> F1, then sibling child1 -> F2) reverts both levels cleanly in reverse order.
    {
        BlujayTabTree tree;
        tree.attach_child(child1, root, BlujayTabTree::InsertPosition::Last);
        tree.attach_child(child2, root, BlujayTabTree::InsertPosition::Last);

        auto f1_title = MUST(String::from_utf8("Parent"sv));
        auto f1 = tree.convert_to_folder(root, f1_title);
        auto f1_count = tree.folder_tabs_leaves_first(f1).size();
        EXPECT(!tree.is_sole_item_in_folder(child1));

        auto f2_title = MUST(String::from_utf8("Child1"sv));
        auto f2 = tree.convert_to_folder(child1, f2_title);
        auto f2_count = tree.folder_tabs_leaves_first(f2).size();
        EXPECT_EQ(tree.parent_folder_of(f2), Optional<BlujayTabTree::DeskFolderId> { f1 });
        EXPECT(tree.is_sole_item_in_folder(child1));

        // Unwinding F2 first restores child1 into F1, allowing F1 to unwind cleanly back to root -> [child1, child2].
        EXPECT(tree.revert_promoted_folder(f2, child1, {}, nullptr, f2_title, BlujayTabTree::FolderMode::Default, f2_count));
        EXPECT(!tree.has_folder(f2));
        EXPECT_EQ(tree.folder_of(child1), Optional<BlujayTabTree::DeskFolderId> { f1 });

        Array<void*, 2> original_children { child1, child2 };
        EXPECT(tree.revert_promoted_folder(f1, root, original_children, nullptr, f1_title, BlujayTabTree::FolderMode::Default, f1_count));
        EXPECT(!tree.has_folder(f1));
        EXPECT(!tree.folder_of(root).has_value());
        EXPECT_EQ(tree.parent_of(child1), root);
        EXPECT_EQ(tree.parent_of(child2), root);
    }
}
