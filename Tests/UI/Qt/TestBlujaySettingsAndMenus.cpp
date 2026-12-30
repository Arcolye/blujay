/*
 * Copyright (c) 2026-present, the Blujay developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ByteString.h>
#include <AK/Vector.h>
#include <LibCore/File.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayMenuBarPolicy.h>
#include <UI/Qt/ChromeLayout.h>

#include <QAction>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QWidget>

namespace {

Vector<QString> action_labels(QMenu const& menu)
{
    Vector<QString> labels;
    for (auto* action : menu.actions()) {
        if (action->isSeparator())
            labels.append(QStringLiteral("---"));
        else
            labels.append(action->text());
    }
    return labels;
}

Vector<QString> top_level_menu_titles(QMenuBar const& menu_bar)
{
    Vector<QString> titles;
    for (auto* action : menu_bar.actions()) {
        if (auto* menu = action->menu())
            titles.append(menu->title());
    }
    return titles;
}

void expect_no_orphaned_separators(QMenu const& menu)
{
    auto actions = menu.actions();
    if (actions.isEmpty())
        return;

    EXPECT(!actions.first()->isSeparator());
    EXPECT(!actions.last()->isSeparator());

    bool previous_was_separator = false;
    for (auto* action : actions) {
        if (action->isSeparator()) {
            EXPECT(!previous_was_separator);
            previous_was_separator = true;
        } else {
            previous_was_separator = false;
        }
    }
}

Vector<ByteString> extract_quoted_js_array_entries(StringView source, StringView const_name)
{
    Vector<ByteString> entries;
    auto declaration = ByteString::formatted("export const {} =", const_name);
    auto start = source.find(declaration);
    VERIFY(start.has_value());
    auto open_bracket = source.find('[', *start);
    VERIFY(open_bracket.has_value());
    auto close_bracket = source.find(']', *open_bracket);
    VERIFY(close_bracket.has_value());

    auto body = source.substring_view(*open_bracket + 1, *close_bracket - *open_bracket - 1);
    size_t pos = 0;
    while (pos < body.length()) {
        // Skip single-line comments so quoted strings inside comments are ignored.
        if (pos + 1 < body.length() && body[pos] == '/' && body[pos + 1] == '/') {
            auto newline = body.find('\n', pos);
            if (!newline.has_value())
                break;
            pos = *newline + 1;
            continue;
        }
        if (body[pos] == '"') {
            auto end_quote = body.find('"', pos + 1);
            VERIFY(end_quote.has_value());
            entries.append(body.substring_view(pos + 1, *end_quote - pos - 1));
            pos = *end_quote + 1;
            continue;
        }
        ++pos;
    }
    return entries;
}

}

TEST_CASE(blujay_never_offers_system_menu_bar_on_linux_or_windows)
{
    EXPECT(!Ladybird::show_menu_bar_option_available());
}

TEST_CASE(blujay_menu_bar_policy_hides_irrelevant_items_and_passes_future_items_through)
{
    QMenuBar menu_bar;

    auto* file_menu = menu_bar.addMenu("&File");
    file_menu->addAction("New &Tab");
    file_menu->addAction("&Quit");

    auto* view_menu = menu_bar.addMenu("&View");
    auto* next_tab = view_menu->addAction("Open &Next Tab");
    next_tab->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageDown));
    auto* prev_tab = view_menu->addAction("Open &Previous Tab");
    prev_tab->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageUp));
    auto* search_tabs = view_menu->addAction("&Search Tabs…");
    view_menu->addSeparator();
    auto* toggle_sidebar = view_menu->addAction("Show Sidebar");
    toggle_sidebar->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    view_menu->addSeparator();
    view_menu->addAction("Reload");
    view_menu->addSeparator();
    auto* move_focus = view_menu->addAction("Move &Focus Between Toolbar and Page");
    move_focus->setShortcut(QKeySequence(Qt::Key_F6));
    view_menu->addSeparator();
    view_menu->addAction("Future Upstream View Feature");
    view_menu->addSeparator();
    auto* show_menu_bar = view_menu->addAction("Show Menu Bar");

    auto* bookmarks_menu = menu_bar.addMenu("&Bookmarks");
    auto* manage_bookmarks = bookmarks_menu->addAction("Manage Bookmarks");
    manage_bookmarks->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    auto* toggle_bookmark = bookmarks_menu->addAction("Toggle Bookmark");
    toggle_bookmark->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));

    auto* debug_menu = menu_bar.addMenu("Debu&g");
    debug_menu->addAction("Show Line Box Borders");
    auto* perf_monitor = debug_menu->addAction("Show Tab Performance Monitor");
    debug_menu->addSeparator();
    debug_menu->addAction("Collect Garbage");

    auto* help_menu = menu_bar.addMenu("&Help");
    auto* feedback_menu = help_menu->addMenu("Send Feedback");
    feedback_menu->addAction("Report a Bug…");
    help_menu->addSeparator();
    help_menu->addAction("About Blujay");
    help_menu->addAction("Check for Updates…");

    // Simulate a brand-new top-level menu introduced by a future Ladybird release.
    auto* future_menu = menu_bar.addMenu("&FutureFeature");
    future_menu->addAction("Try Future Feature");

    Ladybird::apply_blujay_menu_bar_policy(menu_bar);

    auto titles = top_level_menu_titles(menu_bar);
    EXPECT(titles.contains_slow(QStringLiteral("&File")));
    EXPECT(titles.contains_slow(QStringLiteral("&View")));
    EXPECT(!titles.contains_slow(QStringLiteral("&Bookmarks")));
    EXPECT(titles.contains_slow(QStringLiteral("Debu&g")));
    EXPECT(titles.contains_slow(QStringLiteral("&Help")));
    EXPECT(titles.contains_slow(QStringLiteral("&FutureFeature")));

    // Suppressed actions have their shortcuts cleared and are disabled.
    EXPECT(next_tab->shortcuts().isEmpty());
    EXPECT(prev_tab->shortcuts().isEmpty());
    EXPECT(toggle_sidebar->shortcuts().isEmpty());
    EXPECT(move_focus->shortcuts().isEmpty());
    EXPECT(manage_bookmarks->shortcuts().isEmpty());
    EXPECT(toggle_bookmark->shortcuts().isEmpty());
    EXPECT(!perf_monitor->isEnabled());
    EXPECT(!show_menu_bar->isEnabled());
    EXPECT(search_tabs->isEnabled());

    // View menu retains relevant + future upstream items with clean separators.
    auto view_labels = action_labels(*view_menu);
    EXPECT(view_labels.contains_slow(QStringLiteral("&Search Tabs…")));
    EXPECT(view_labels.contains_slow(QStringLiteral("Reload")));
    EXPECT(view_labels.contains_slow(QStringLiteral("Future Upstream View Feature")));
    EXPECT(!view_labels.contains_slow(QStringLiteral("Show Sidebar")));
    EXPECT(!view_labels.contains_slow(QStringLiteral("Move &Focus Between Toolbar and Page")));
    EXPECT(!view_labels.contains_slow(QStringLiteral("Show Menu Bar")));
    expect_no_orphaned_separators(*view_menu);

    // Debug menu removes hidden-toolbar performance monitor cleanly.
    auto debug_labels = action_labels(*debug_menu);
    EXPECT(debug_labels.contains_slow(QStringLiteral("Show Line Box Borders")));
    EXPECT(debug_labels.contains_slow(QStringLiteral("Collect Garbage")));
    EXPECT(!debug_labels.contains_slow(QStringLiteral("Show Tab Performance Monitor")));
    expect_no_orphaned_separators(*debug_menu);

    // Help menu removes Send Feedback, leaving About Blujay and Check for Updates… with no leading separator.
    auto help_labels = action_labels(*help_menu);
    EXPECT_EQ(help_labels.size(), 2u);
    EXPECT(help_labels[0] == QStringLiteral("About Blujay"));
    EXPECT(help_labels[1] == QStringLiteral("Check for Updates…"));
    expect_no_orphaned_separators(*help_menu);
}

TEST_CASE(blujay_global_actions_and_window_context_menu_policies)
{
    QWidget host;
    auto* new_tab = new QAction("New &Tab", &host);
    new_tab->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    auto* toggle_bookmarks_bar = new QAction("Show Bookmarks Bar", &host);
    toggle_bookmarks_bar->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
    auto* toggle_sidebar = new QAction("Show Sidebar", &host);
    toggle_sidebar->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    auto* move_focus = new QAction("Move &Focus Between Toolbar and Page", &host);
    move_focus->setShortcut(QKeySequence(Qt::Key_F6));

    host.addAction(new_tab);
    host.addAction(toggle_bookmarks_bar);
    host.addAction(toggle_sidebar);
    host.addAction(move_focus);

    Ladybird::apply_blujay_global_actions_policy(host);

    EXPECT_EQ(host.actions().size(), 1);
    EXPECT(host.actions().first() == new_tab);
    EXPECT(!new_tab->shortcuts().isEmpty());
    EXPECT(toggle_bookmarks_bar->shortcuts().isEmpty());
    EXPECT(toggle_sidebar->shortcuts().isEmpty());
    EXPECT(move_focus->shortcuts().isEmpty());

    QMenu context_menu;
    context_menu.addAction("New &Tab");
    context_menu.addSeparator();
    context_menu.addAction("Always on T&op");
    context_menu.addSeparator();
    auto* tab_layout = context_menu.addMenu("Tab &Layout");
    tab_layout->addAction("Along the &Top");

    Ladybird::apply_blujay_window_context_menu_policy(context_menu);

    auto labels = action_labels(context_menu);
    EXPECT(labels.contains_slow(QStringLiteral("New &Tab")));
    EXPECT(labels.contains_slow(QStringLiteral("Always on T&op")));
    EXPECT(!labels.contains_slow(QStringLiteral("Tab &Layout")));
    expect_no_orphaned_separators(context_menu);
}

TEST_CASE(blujay_settings_deny_list_ids_exist_in_settings_html)
{
    auto settings_html_path = ByteString::formatted("{}/ladybird/about-pages/settings.html", TEST_RESOURCE_ROOT);
    auto blujay_js_path = ByteString::formatted("{}/ladybird/about-pages/settings/blujay.js", TEST_RESOURCE_ROOT);

    auto html_file = TRY_OR_FAIL(Core::File::open(settings_html_path, Core::File::OpenMode::Read));
    auto html_bytes = TRY_OR_FAIL(html_file->read_until_eof());
    auto html = StringView { html_bytes };

    auto js_file = TRY_OR_FAIL(Core::File::open(blujay_js_path, Core::File::OpenMode::Read));
    auto js_bytes = TRY_OR_FAIL(js_file->read_until_eof());
    auto js = StringView { js_bytes };

    auto control_ids = extract_quoted_js_array_entries(js, "BLUJAY_HIDDEN_CONTROL_IDS"sv);
    EXPECT(!control_ids.is_empty());
    for (auto const& id : control_ids) {
        auto expected_attr = ByteString::formatted("id=\"{}\"", id);
        EXPECT(html.contains(expected_attr));
    }

    auto tab_names = extract_quoted_js_array_entries(js, "BLUJAY_HIDDEN_TAB_NAMES"sv);
    EXPECT(!tab_names.is_empty());
    for (auto const& tab : tab_names) {
        auto expected_button = ByteString::formatted("id=\"tab-button-{}\"", tab);
        auto expected_panel = ByteString::formatted("id=\"tab-{}\"", tab);
        EXPECT(html.contains(expected_button));
        EXPECT(html.contains(expected_panel));
    }

    auto anchor_ids = extract_quoted_js_array_entries(js, "BLUJAY_SETTINGS_ANCHOR_IDS"sv);
    EXPECT(!anchor_ids.is_empty());
    for (auto const& id : anchor_ids) {
        auto expected_attr = ByteString::formatted("id=\"{}\"", id);
        EXPECT(html.contains(expected_attr));
    }

    EXPECT(html.contains("class=\"settings-sidebar\""sv));
    EXPECT(html.contains("class=\"tab-bar\""sv));
    EXPECT(js.contains("about:shortcuts"sv));
    EXPECT(js.contains("about:import"sv));
}
