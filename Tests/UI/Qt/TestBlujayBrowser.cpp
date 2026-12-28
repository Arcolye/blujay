/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "../../LibWebView/PageServer.h"
#include "BrowserTest.h"
#include <AK/ScopeGuard.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QtCore/qtestsupport_core.h>

using namespace Ladybird;

// Tests of Blujay's own chrome that need pages from a real browser.
ErrorOr<int> ladybird_main(Main::Arguments arguments)
{
    Array argument_strings { arguments.strings[0], "--test-mode"sv, "about:blank"sv };
    return Test::run_browser_tests(arguments, argument_strings);
}

static void click(QWidget& widget, QPoint position)
{
    for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
        QMouseEvent event(type, position, widget.mapToGlobal(position), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&widget, &event);
    }
}

static constexpr auto page_that_shares_a_screen = R"~~~(
    <title>waiting</title>
    <script>
        internals.setNextDisplayCaptureSelection("monitor");
        internals.requestDisplayCapture().then(outcome => {
            document.title = outcome;
            setInterval(() => {
                if (internals.displayCaptureSessionCount() === 0)
                    document.title = "stopped";
            }, 20);
        });
    </script>)~~~"sv;

static QListWidgetItem* desk_item_of(BlujayOverlay& overlay, Tab* tab)
{
    for (auto* list : overlay.findChildren<QListWidget*>()) {
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->data(ROW_TAB_PTR_ROLE).toULongLong() == static_cast<qulonglong>(reinterpret_cast<quintptr>(tab)))
                return list->item(row);
        }
    }
    return nullptr;
}

static bool shows_sharing(BlujayOverlay& overlay, Tab* tab)
{
    auto* item = desk_item_of(overlay, tab);
    return item && item->data(ROW_SHARING_DISPLAY_ROLE).toBool();
}

static void click_stop_sharing(BlujayOverlay& overlay, Tab* tab)
{
    auto* item = desk_item_of(overlay, tab);
    VERIFY(item);
    auto* desk = item->listWidget();
    auto const* delegate = dynamic_cast<OverlayRowDelegate const*>(desk->itemDelegate());
    VERIFY(delegate);
    auto item_rect = desk->visualItemRect(item);
    auto button = delegate->stop_sharing_button_rect_for(item_rect, desk->indexFromItem(item));
    EXPECT(item_rect.contains(button));
    EXPECT(!button.intersects(delegate->close_button_rect_for(item_rect)));
    click(*desk->viewport(), button.center());
}

// Opens a window with a tab that shares a screen, and an empty one in front of it.
static BrowserWindow& new_window_with_sharing_tab(Test::PageServer const& server)
{
    auto& window = Application::the().new_window({ server.url("127.0.0.1"sv, "/"sv) });
    window.resize(1200, 800);
    auto* sharing_tab = window.tab_at(0);
    VERIFY(QTest::qWaitFor([&] { return sharing_tab->view().title() == "granted monitor"_utf16; }));
    VERIFY(QTest::qWaitFor([&] { return sharing_tab->view().tab_indicator_visible(WebView::TabIndicator::SharingDisplay); }));
    window.create_new_tab(Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::end());
    return window;
}

// The address field that shows this in Ladybird is hidden.
TEST_CASE(desk_shows_which_tab_shares_a_screen_and_stops_it)
{
    Test::PageServer server { [](StringView) { return Test::PageResponse { .body = page_that_shares_a_screen }; } };
    auto& window = new_window_with_sharing_tab(server);
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };
    auto* sharing_tab = window.tab_at(0);
    auto* other_tab = window.current_tab();
    auto& overlay = *window.blujay_overlay();
    overlay.open();
    VERIFY(QTest::qWaitFor([&] { return shows_sharing(overlay, sharing_tab); }));
    EXPECT(!shows_sharing(overlay, other_tab));

    click_stop_sharing(overlay, sharing_tab);
    EXPECT(QTest::qWaitFor([&] { return sharing_tab->view().title() == "stopped"_utf16; }));
    // Only the sharing ends.
    EXPECT(overlay.is_open());
    EXPECT_EQ(window.current_tab(), other_tab);
    EXPECT_EQ(window.tab_count(), 2);
    EXPECT(QTest::qWaitFor([&] { return !shows_sharing(overlay, sharing_tab); }, 15000));
}

TEST_CASE(collapsed_branch_shows_that_a_tab_in_it_shares_a_screen)
{
    Test::PageServer server { [](StringView) { return Test::PageResponse { .body = page_that_shares_a_screen }; } };
    auto& window = new_window_with_sharing_tab(server);
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };
    auto* sharing_tab = window.tab_at(0);
    auto* parent_tab = window.current_tab();
    auto& overlay = *window.blujay_overlay();
    overlay.did_open_child_tab(*sharing_tab, *parent_tab);
    overlay.open();
    VERIFY(QTest::qWaitFor([&] { return shows_sharing(overlay, sharing_tab); }));
    EXPECT(!shows_sharing(overlay, parent_tab));

    QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, " ");
    QApplication::sendEvent(&overlay, &space);
    VERIFY(QTest::qWaitFor([&] { return !desk_item_of(overlay, sharing_tab); }));
    EXPECT(shows_sharing(overlay, parent_tab));

    click_stop_sharing(overlay, parent_tab);
    EXPECT(QTest::qWaitFor([&] { return sharing_tab->view().title() == "stopped"_utf16; }));
    EXPECT(QTest::qWaitFor([&] { return !shows_sharing(overlay, parent_tab); }, 15000));
}
