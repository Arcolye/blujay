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

    HashMap<i64, Vector<i64>> saved;
    tree.collect_session_children([&](void* tab) { return id_for_tab.get(tab).copy(); }, saved);

    auto json = BlujayTabTree::serialize_children_map(saved);
    auto loaded = BlujayTabTree::deserialize_children_map(json);

    int restored_tabs[4] {};
    HashMap<i64, void*> tab_for_id;
    tab_for_id.set(10, &restored_tabs[0]);
    tab_for_id.set(11, &restored_tabs[1]);
    tab_for_id.set(12, &restored_tabs[2]);
    tab_for_id.set(13, &restored_tabs[3]);

    BlujayTabTree restored;
    restored.restore_from_session_children(loaded, tab_for_id);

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
