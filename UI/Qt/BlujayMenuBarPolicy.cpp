/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/StringView.h>
#include <UI/Qt/BlujayMenuBarPolicy.h>

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QWidget>

namespace Ladybird {

namespace {

// Normalize Qt menu/action titles for stable matching across mnemonics (&) and ellipses.
QString normalized_title(QString title)
{
    title.remove(QLatin1Char('&'));
    return title.trimmed();
}

// Top-level menus hidden in Blujay (on macOS native menu bar; on Linux/Windows the menu bar is never shown).
// Keep this an explicit deny-list so new upstream Ladybird menus appear automatically after a merge.
constexpr auto SUPPRESSED_TOP_LEVEL_MENUS = Array {
    "Bookmarks"sv, // Replaced by Shelf in the Blujay overlay; Ladybird's Bookmarks menu bypasses Isolated/Private sessions.
};

struct SuppressedMenuItem {
    StringView menu_title;
    StringView item_title;
};

// Specific menu actions / submenus hidden in Blujay.
constexpr auto SUPPRESSED_MENU_ITEMS = Array<SuppressedMenuItem, 10> { {
    { "View"sv, "Open Next Tab"sv },                           // Cycles per-window TabWidget index; Blujay uses Ctrl+Tab MRU switcher across shared Desk.
    { "View"sv, "Open Previous Tab"sv },                       // Same as above.
    { "View"sv, "Show Sidebar"sv },                            // Vertical tab sidebar is hidden in Blujay.
    { "View"sv, "Hide Sidebar"sv },                            // Vertical tab sidebar is hidden in Blujay.
    { "View"sv, "Move Focus Between Toolbar and Page"sv },     // Navigation toolbar is hidden in Blujay.
    { "View"sv, "Show Menu Bar"sv },                           // System menu bar is never shown on Linux/Windows.
    { "Debug"sv, "Show Tab Performance Monitor"sv },           // Renders inside Ladybird's hidden WindowToolbar.
    { "Help"sv, "Send Feedback"sv },                           // Points at upstream Ladybird bug/webcompat/crash feedback flows.
    { "Help"sv, "Check for Updates…"sv },                      // Disabled for Alpha until Blujay has its own update feed.
    { "Help"sv, "Check for Updates..."sv },                    // ASCII ellipsis fallback.
} };

// Global window shortcuts suppressed in Blujay so hidden Ladybird chrome cannot be triggered via keyboard.
constexpr auto SUPPRESSED_GLOBAL_ACTIONS = Array {
    "Open Next Tab"sv,
    "Open Previous Tab"sv,
    "Show Sidebar"sv,
    "Hide Sidebar"sv,
    "Move Focus Between Toolbar and Page"sv,
    "Show Bookmarks Bar"sv,
    "Show Menu Bar"sv,
};

constexpr auto SUPPRESSED_WINDOW_CONTEXT_MENU_ITEMS = Array {
    "Tab Layout"sv, // Tab strip / sidebar layouts are hidden in Blujay.
};

bool matches_any(QString const& candidate, ReadonlySpan<StringView> entries)
{
    auto utf8 = candidate.toUtf8();
    StringView view { utf8.constData(), static_cast<size_t>(utf8.size()) };
    for (auto entry : entries) {
        if (view == entry)
            return true;
    }
    return false;
}

bool is_suppressed_menu_item(QString const& menu_title, QString const& item_title)
{
    auto menu_utf8 = menu_title.toUtf8();
    auto item_utf8 = item_title.toUtf8();
    StringView menu_view { menu_utf8.constData(), static_cast<size_t>(menu_utf8.size()) };
    StringView item_view { item_utf8.constData(), static_cast<size_t>(item_utf8.size()) };
    for (auto const& suppressed : SUPPRESSED_MENU_ITEMS) {
        if (menu_view == suppressed.menu_title && item_view == suppressed.item_title)
            return true;
    }
    return false;
}

void disable_action_recursively(QAction& action)
{
    action.setShortcuts({});
    action.setEnabled(false);
    action.setVisible(false);
    if (auto* submenu = action.menu()) {
        for (auto* child : submenu->actions()) {
            if (child && !child->isSeparator())
                disable_action_recursively(*child);
        }
    }
}

void prune_orphaned_separators(QMenu& menu)
{
    auto actions = menu.actions();
    QAction* last_visible_separator = nullptr;
    bool seen_visible_item = false;

    for (auto* action : actions) {
        if (!action)
            continue;
        if (action->isSeparator()) {
            if (!seen_visible_item || last_visible_separator) {
                menu.removeAction(action);
            } else {
                last_visible_separator = action;
            }
            continue;
        }
        if (action->isVisible()) {
            seen_visible_item = true;
            last_visible_separator = nullptr;
        }
    }

    if (last_visible_separator)
        menu.removeAction(last_visible_separator);
}

}

void apply_blujay_menu_bar_policy(QMenuBar& menu_bar)
{
    for (auto* top_action : menu_bar.actions()) {
        if (!top_action)
            continue;
        auto* menu = top_action->menu();
        if (!menu)
            continue;

        auto menu_title = normalized_title(menu->title());
        if (matches_any(menu_title, SUPPRESSED_TOP_LEVEL_MENUS)) {
            disable_action_recursively(*top_action);
            menu_bar.removeAction(top_action);
            continue;
        }

        for (auto* item : menu->actions()) {
            if (!item || item->isSeparator())
                continue;
            auto item_title = normalized_title(item->text());
            if (is_suppressed_menu_item(menu_title, item_title)) {
                disable_action_recursively(*item);
                menu->removeAction(item);
            }
        }

        prune_orphaned_separators(*menu);
    }
}

void apply_blujay_global_actions_policy(QWidget& parent)
{
    for (auto* action : parent.actions()) {
        if (!action || action->isSeparator())
            continue;
        if (matches_any(normalized_title(action->text()), SUPPRESSED_GLOBAL_ACTIONS)) {
            disable_action_recursively(*action);
            parent.removeAction(action);
        }
    }
}

void apply_blujay_window_context_menu_policy(QMenu& menu)
{
    for (auto* action : menu.actions()) {
        if (!action || action->isSeparator())
            continue;
        if (matches_any(normalized_title(action->text()), SUPPRESSED_WINDOW_CONTEXT_MENU_ITEMS)) {
            disable_action_recursively(*action);
            menu.removeAction(action);
        }
    }

    prune_orphaned_separators(menu);
}

}
