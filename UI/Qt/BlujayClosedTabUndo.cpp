/*
 * Blujay: pure closed-tab reconciliation and per-tab privacy filtering for U / Shift+T undo.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/HashMap.h>
#include <UI/Qt/BlujayClosedTabUndo.h>

namespace Ladybird {

Optional<size_t> match_closed_session_unit(
    ReadonlySpan<RecentlyClosedSessionUnit> units,
    HashTable<SessionWindowId> const& consumed_ids,
    BlujayClosedTabRef const& target)
{
    auto is_eligible = [&](RecentlyClosedSessionUnit const& unit) {
        return !unit.was_window && unit.tab_count == 1 && !consumed_ids.contains(unit.id);
    };

    if (target.session_tab_id.has_value()) {
        for (size_t i = 0; i < units.size(); ++i) {
            if (!is_eligible(units[i]))
                continue;
            if (units[i].active_tab_id == target.session_tab_id)
                return i;
        }
    }

    for (size_t i = 0; i < units.size(); ++i) {
        if (!is_eligible(units[i]))
            continue;
        // Never match two distinct known tab IDs by URL alone (e.g. two Isolated accounts on the same URL).
        if (target.session_tab_id.has_value() && units[i].active_tab_id.has_value())
            continue;
        if (units[i].active_url == target.url)
            return i;
    }

    return {};
}

Optional<size_t> match_closed_tab_ref_newest_first(
    ReadonlySpan<Optional<BlujayClosedTabRef>> candidates,
    BlujayClosedTabRef const& target)
{
    if (target.session_tab_id.has_value()) {
        for (size_t i = candidates.size(); i > 0; --i) {
            auto const& candidate = candidates[i - 1];
            if (candidate.has_value() && candidate->session_tab_id == target.session_tab_id)
                return i - 1;
        }
    }

    for (size_t i = candidates.size(); i > 0; --i) {
        auto const& candidate = candidates[i - 1];
        if (!candidate.has_value())
            continue;
        if (target.session_tab_id.has_value() && candidate->session_tab_id.has_value())
            continue;
        if (candidate->url == target.url)
            return i - 1;
    }

    return {};
}

Vector<BlujayFilteredBranchTab> filter_non_private_branch_tabs(ReadonlySpan<BlujayBranchTabCandidate> preorder_tabs)
{
    HashMap<void*, void*> parent_of;
    for (auto const& candidate : preorder_tabs) {
        if (candidate.tab)
            parent_of.set(candidate.tab, candidate.parent);
    }

    Vector<BlujayFilteredBranchTab> filtered;
    HashMap<void*, size_t> surviving_index;
    filtered.ensure_capacity(preorder_tabs.size());

    for (auto const& candidate : preorder_tabs) {
        if (!candidate.tab || candidate.is_private)
            continue;

        Optional<size_t> parent_index;
        void* cursor = candidate.parent;
        size_t guard = preorder_tabs.size();
        while (cursor && guard-- > 0) {
            if (auto found = surviving_index.get(cursor); found.has_value()) {
                parent_index = *found;
                break;
            }
            cursor = parent_of.get(cursor).value_or(nullptr);
        }

        surviving_index.set(candidate.tab, filtered.size());
        filtered.append({
            .tab = candidate.tab,
            .parent_index = parent_index,
        });
    }

    return filtered;
}

}
