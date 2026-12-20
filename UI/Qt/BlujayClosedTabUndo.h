/*
 * Blujay: pure closed-tab reconciliation and per-tab privacy filtering for U / Shift+T undo.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashTable.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/Vector.h>
#include <LibURL/URL.h>
#include <UI/Qt/SessionStore.h>

namespace Ladybird {

struct BlujayClosedTabRef {
    URL::URL url;
    Optional<SessionTabId> session_tab_id;
};

struct BlujayBranchTabCandidate {
    void* tab { nullptr };
    void* parent { nullptr };
    bool is_private { false };
};

struct BlujayFilteredBranchTab {
    void* tab { nullptr };
    Optional<size_t> parent_index;
};

// Finds the best unconsumed single-tab closed SessionStore unit matching `target`.
// Matches by SessionTabId first so tabs sharing a URL across different Isolated containers never collide,
// and falls back to URL only when a tab identifier is unavailable.
Optional<size_t> match_closed_session_unit(
    ReadonlySpan<RecentlyClosedSessionUnit> units,
    HashTable<SessionWindowId> const& consumed_ids,
    BlujayClosedTabRef const& target);

// Scans `candidates` newest-first (back to front) to find the entry corresponding to `target`.
// Empty Optionals in `candidates` represent non-matching slots (e.g. non-tab or multi-tab undo entries).
Optional<size_t> match_closed_tab_ref_newest_first(
    ReadonlySpan<Optional<BlujayClosedTabRef>> candidates,
    BlujayClosedTabRef const& target);

// Filters a pre-order branch of tabs so Private tabs are never captured into non-Private undo entries,
// remapping surviving tabs' parent indices to their nearest surviving non-Private ancestor.
Vector<BlujayFilteredBranchTab> filter_non_private_branch_tabs(ReadonlySpan<BlujayBranchTabCandidate> preorder_tabs);

}
