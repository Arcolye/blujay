/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibDatabase/Database.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <UI/Qt/BlujayClosedTabUndo.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/SessionStore.h>

using Ladybird::BlujayBranchTabCandidate;
using Ladybird::BlujayClosedTabRef;
using Ladybird::BlujayOverlay;
using Ladybird::SessionStore;
using Ladybird::SessionTabId;
using Ladybird::SessionWindowId;
using Ladybird::filter_non_private_branch_tabs;
using Ladybird::match_closed_session_unit;
using Ladybird::match_closed_tab_ref_newest_first;

static URL::URL parse_url(StringView url)
{
    return URL::Parser::basic_parse(url).release_value();
}

static NonnullRefPtr<Database::Database> create_memory_session_db()
{
    auto database = MUST(Database::Database::create_memory_backed({ .foreign_keys = Database::Database::ForeignKeys::Yes }));
    MUST(SessionStore::migrate_schema(*database));
    return database;
}

TEST_CASE(blujay_closed_tab_reconciles_same_url_isolated_containers_across_u_and_shift_t)
{
    // Two Isolated accounts open to the exact same URL, closed in order (work first, then personal).
    auto shared_url = parse_url("https://mail.example.com/inbox"sv);
    auto database = create_memory_session_db();
    auto store = MUST(SessionStore::create(*database));
    auto window_id = MUST(store->window_opened());

    auto work_tab_id = MUST(store->tab_opened({ .window_id = window_id, .initial_url = shared_url, .insertion_index = {}, .is_active = SessionStore::IsActive::Yes }));
    auto personal_tab_id = MUST(store->tab_opened({ .window_id = window_id, .initial_url = shared_url, .insertion_index = {}, .is_active = SessionStore::IsActive::No }));
    EXPECT_NE(work_tab_id, personal_tab_id);

    BlujayOverlay::record_closed_tab_session(work_tab_id, "iso-work"_string);
    MUST(store->tab_closed({ .tab_id = work_tab_id, .closed_at = UnixDateTime::now(), .keep_for_reopening = SessionStore::KeepForReopening::Yes }));

    BlujayOverlay::record_closed_tab_session(personal_tab_id, "iso-personal"_string);
    MUST(store->tab_closed({ .tab_id = personal_tab_id, .closed_at = UnixDateTime::now(), .keep_for_reopening = SessionStore::KeepForReopening::Yes }));

    Vector<Optional<BlujayClosedTabRef>> undo_stack;
    undo_stack.append(BlujayClosedTabRef { .url = shared_url, .session_tab_id = work_tab_id });
    undo_stack.append(BlujayClosedTabRef { .url = shared_url, .session_tab_id = personal_tab_id });

    // 1) Simulate `U` restoring the most recently closed tab (personal) and consuming its exact SessionStore unit.
    auto u_entry = undo_stack.take_last().release_value();
    EXPECT_EQ(u_entry.session_tab_id, personal_tab_id);
    EXPECT_EQ(BlujayOverlay::session_key_for_closed_tab(*u_entry.session_tab_id, false), "iso-personal"_string);

    auto recent_units = store->recently_closed_units(16);
    EXPECT_EQ(recent_units.size(), 2uz);
    HashTable<SessionWindowId> consumed;
    auto matched_unit_index = match_closed_session_unit(recent_units.span(), consumed, u_entry);
    EXPECT(matched_unit_index.has_value());
    EXPECT_EQ(recent_units[*matched_unit_index].active_tab_id, personal_tab_id);
    (void)MUST(store->take_closed_unit(recent_units[*matched_unit_index].id));
    BlujayOverlay::forget_closed_tab_session(*u_entry.session_tab_id);

    // 2) Simulate `Shift+T` taking the remaining closed unit (work): it must restore iso-work BEFORE page load
    //    and reconcile the remaining undo entry by SessionTabId.
    auto shift_t_unit = MUST(store->take_most_recently_closed());
    EXPECT(shift_t_unit.has_value());
    EXPECT_EQ(shift_t_unit->tabs.size(), 1uz);
    auto reopened_tab_id = shift_t_unit->tabs[0].source_tab_id;
    EXPECT_EQ(reopened_tab_id, work_tab_id);
    EXPECT_EQ(BlujayOverlay::session_key_for_closed_tab(*reopened_tab_id, false), "iso-work"_string);

    auto undo_match = match_closed_tab_ref_newest_first(undo_stack.span(), { .url = shift_t_unit->tabs[0].active_url, .session_tab_id = reopened_tab_id });
    EXPECT(undo_match.has_value());
    EXPECT_EQ(*undo_match, 0uz);
    undo_stack.remove(*undo_match);
    BlujayOverlay::forget_closed_tab_session(*reopened_tab_id);

    // 3) Both stacks are now empty — neither account can be reopened a second time.
    EXPECT(undo_stack.is_empty());
    EXPECT(!store->has_closed_units());
    EXPECT(!BlujayOverlay::session_key_for_closed_tab(work_tab_id, false).has_value());
    EXPECT(!BlujayOverlay::session_key_for_closed_tab(personal_tab_id, false).has_value());
}

TEST_CASE(blujay_closed_tab_reconciles_shift_t_first_then_u_with_transient_session_store)
{
    auto shared_url = parse_url("https://calendar.example.com/"sv);
    auto store = SessionStore::create();
    auto window_id = MUST(store->window_opened());

    auto first_id = MUST(store->tab_opened({ .window_id = window_id, .initial_url = shared_url, .insertion_index = {}, .is_active = SessionStore::IsActive::Yes }));
    auto second_id = MUST(store->tab_opened({ .window_id = window_id, .initial_url = shared_url, .insertion_index = {}, .is_active = SessionStore::IsActive::No }));

    BlujayOverlay::record_closed_tab_session(first_id, "iso-alpha"_string);
    MUST(store->tab_closed({ .tab_id = first_id, .closed_at = UnixDateTime::now(), .keep_for_reopening = SessionStore::KeepForReopening::Yes }));

    BlujayOverlay::record_closed_tab_session(second_id, "iso-beta"_string);
    MUST(store->tab_closed({ .tab_id = second_id, .closed_at = UnixDateTime::now(), .keep_for_reopening = SessionStore::KeepForReopening::Yes }));

    Vector<Optional<BlujayClosedTabRef>> undo_stack;
    undo_stack.append(BlujayClosedTabRef { .url = shared_url, .session_tab_id = first_id });
    undo_stack.append(BlujayClosedTabRef { .url = shared_url, .session_tab_id = second_id });

    // `Shift+T` first reopens second_id (iso-beta) and removes only its matching undo record.
    auto reopened = MUST(store->take_most_recently_closed());
    EXPECT(reopened.has_value());
    EXPECT_EQ(reopened->tabs[0].source_tab_id, second_id);
    EXPECT_EQ(BlujayOverlay::session_key_for_closed_tab(second_id, false), "iso-beta"_string);

    auto undo_match = match_closed_tab_ref_newest_first(undo_stack.span(), { .url = shared_url, .session_tab_id = second_id });
    EXPECT(undo_match.has_value());
    EXPECT_EQ(*undo_match, 1uz);
    undo_stack.remove(*undo_match);
    BlujayOverlay::forget_closed_tab_session(second_id);

    // Distinct tab IDs sharing a URL must NOT collide: looking up second_id now returns nothing even though first_id shares the URL.
    auto stale_match = match_closed_tab_ref_newest_first(undo_stack.span(), { .url = shared_url, .session_tab_id = second_id });
    EXPECT(!stale_match.has_value());

    // `U` next restores first_id (iso-alpha) and consumes its SessionStore unit.
    auto u_entry = undo_stack.take_last().release_value();
    EXPECT_EQ(u_entry.session_tab_id, first_id);
    EXPECT_EQ(BlujayOverlay::session_key_for_closed_tab(first_id, false), "iso-alpha"_string);

    auto recent_units = store->recently_closed_units(16);
    HashTable<SessionWindowId> consumed;
    auto unit_match = match_closed_session_unit(recent_units.span(), consumed, u_entry);
    EXPECT(unit_match.has_value());
    EXPECT_EQ(recent_units[*unit_match].active_tab_id, first_id);
    (void)MUST(store->take_closed_unit(recent_units[*unit_match].id));
    BlujayOverlay::forget_closed_tab_session(first_id);

    EXPECT(undo_stack.is_empty());
    EXPECT(!store->has_closed_units());
}

TEST_CASE(blujay_branch_undo_filter_excludes_private_children_and_remaps_surviving_parents)
{
    int root_storage = 0;
    int private_child_storage = 0;
    int private_grandchild_storage = 0;
    int normal_sibling_storage = 0;
    int normal_under_private_storage = 0;

    void* root = &root_storage;
    void* private_child = &private_child_storage;
    void* private_grandchild = &private_grandchild_storage;
    void* normal_sibling = &normal_sibling_storage;
    void* normal_under_private = &normal_under_private_storage;

    Vector<BlujayBranchTabCandidate> preorder;
    preorder.append({ .tab = root, .parent = nullptr, .is_private = false });
    preorder.append({ .tab = private_child, .parent = root, .is_private = true });
    preorder.append({ .tab = private_grandchild, .parent = private_child, .is_private = true });
    preorder.append({ .tab = normal_under_private, .parent = private_child, .is_private = false });
    preorder.append({ .tab = normal_sibling, .parent = root, .is_private = false });

    auto filtered = filter_non_private_branch_tabs(preorder.span());
    EXPECT_EQ(filtered.size(), 3uz);

    EXPECT_EQ(filtered[0].tab, root);
    EXPECT(!filtered[0].parent_index.has_value());

    // Any surviving non-private descendant re-attaches to its nearest surviving non-private ancestor (root, index 0).
    EXPECT_EQ(filtered[1].tab, normal_under_private);
    EXPECT_EQ(filtered[1].parent_index, 0uz);

    EXPECT_EQ(filtered[2].tab, normal_sibling);
    EXPECT_EQ(filtered[2].parent_index, 0uz);
}
