/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

class QMenu;
class QMenuBar;
class QWidget;

namespace Ladybird {

// Fail-open Blujay menu bar filter: removes irrelevant Ladybird menus/actions, clears their shortcuts so hidden chrome
// cannot be triggered, and cleans up orphaned separators. Any new menu or action added by upstream Ladybird passes
// through by default so future merges never silently drop new features.
void apply_blujay_menu_bar_policy(QMenuBar&);

// Strips suppressed Ladybird global actions (e.g. Show Bookmarks Bar, Show Sidebar, F6 toolbar focus) from a window
// widget after Application::add_global_application_actions().
void apply_blujay_global_actions_policy(QWidget&);

// Strips irrelevant Ladybird entries (e.g. Tab Layout) from the window chrome context menu.
void apply_blujay_window_context_menu_policy(QMenu&);

}
