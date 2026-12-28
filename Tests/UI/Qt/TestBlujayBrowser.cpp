/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "../../LibWebView/PageServer.h"
#include "BrowserTest.h"
#include <AK/ScopeGuard.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QCursor>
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

// Reports what the page shows at the moment that the preview over it goes away.
class PreviewLiftObserver final : public QObject {
public:
    explicit PreviewLiftObserver(BrowserWindow& window)
        : m_window(window)
    {
        QApplication::instance()->installEventFilter(this);
    }

    bool has_lifted() const { return m_has_lifted; }
    QColor revealed_color() const { return m_revealed_color; }

    virtual bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Hide && object->objectName() == "BlujayHistoryPreview" && !m_has_lifted) {
            m_has_lifted = true;
            auto snapshot = m_window.view().scaled_visible_snapshot({ 64, 64 });
            if (!snapshot.isNull())
                m_revealed_color = snapshot.pixelColor(snapshot.width() / 2, snapshot.height() - 4);
        }
        return false;
    }

private:
    BrowserWindow& m_window;
    bool m_has_lifted { false };
    QColor m_revealed_color;
};

static void wait_for_settled_page(BrowserWindow& window, URL::URL const& url)
{
    VERIFY(QTest::qWaitFor([&] { return window.view().url() == url && !window.view().is_loading(); }, 10000));
    // The trail takes its snapshot of a page a moment after the page loaded.
    VERIFY(QTest::qWaitFor([&] { return !window.blujay_history_trail()->cached_snapshot_for_tab(*window.current_tab()).isNull(); }, 10000));
}

static constexpr auto green_page = "<body style='background:#00ff00'>green</body>"sv;
// The Compositor goes on presenting this page by itself after another document took its place.
static constexpr auto animated_red_page = R"~~~(
    <style>@keyframes spin { to { transform: rotate(360deg) } } div { width: 50px; animation: spin 1s linear infinite }</style>
    <body style='background:#ff0000'><div>red</div></body>)~~~"sv;

static BrowserWindow& new_window_with_history(ReadonlySpan<URL::URL> urls)
{
    auto& window = Application::the().new_window({ urls[0] });
    window.resize(1200, 800);
    wait_for_settled_page(window, urls[0]);
    for (auto const& url : urls.slice(1)) {
        window.current_tab()->navigate(url);
        wait_for_settled_page(window, url);
    }
    return window;
}

static void go_back(BrowserWindow& window)
{
    window.blujay_history_trail()->begin_button_traversal(*window.current_tab(), -1, {}, {});
    EXPECT(window.blujay_history_trail()->is_preview_visible());
}

TEST_CASE(history_preview_lifts_once_the_page_shows_while_it_is_still_loading)
{
    for (auto host : { "127.0.0.1"sv, "localhost"sv }) {
        bool holds_image = false;
        Test::PageServer server { [&](StringView path) {
            if (path == "/image"sv)
                return Test::PageResponse { .content_type = "image/png"sv, .hold = holds_image };
            return Test::PageResponse { .body = path == "/a"sv ? "<body style='background:#00ff00'>green<img src=/image></body>"sv : animated_red_page };
        } };
        auto& window = new_window_with_history({ { server.url(host, "/a"sv), server.url("127.0.0.1"sv, "/b"sv) } });
        ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

        holds_image = true;
        PreviewLiftObserver observer { window };
        go_back(window);
        EXPECT(QTest::qWaitFor([&] { return observer.has_lifted(); }, 1000));
        EXPECT(window.view().is_loading());
        EXPECT_EQ(observer.revealed_color(), QColor(0, 255, 0));
        server.send_held_responses();
    }
}

TEST_CASE(history_preview_stays_until_a_slow_page_has_content)
{
    bool holds_script = false;
    Test::PageServer server { [&](StringView path) {
        if (path == "/script"sv)
            return Test::PageResponse { .content_type = "text/javascript"sv, .hold = holds_script };
        return Test::PageResponse { .body = path == "/a"sv ? "<script src=/script></script><body style='background:#00ff00'>green</body>"sv : animated_red_page };
    } };
    auto& window = new_window_with_history({ { server.url("127.0.0.1"sv, "/a"sv), server.url("127.0.0.1"sv, "/b"sv) } });
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    holds_script = true;
    PreviewLiftObserver observer { window };
    go_back(window);
    VERIFY(QTest::qWaitFor([&] { return server.holds_a_response(); }));
    // Neither the animation of the page it leaves nor the empty page is revealed.
    QTest::qWait(400);
    EXPECT(!observer.has_lifted());
    server.send_held_responses();
    EXPECT(QTest::qWaitFor([&] { return observer.has_lifted(); }, 1000));
    EXPECT_EQ(observer.revealed_color(), QColor(0, 255, 0));
}

TEST_CASE(history_preview_lifts_after_a_step_within_the_document)
{
    Test::PageServer server { [](StringView) { return Test::PageResponse { .body = R"~~~(
        <body>page</body>
        <script>
            const show = () => { document.body.style.background = location.hash ? "#ff0000" : "#00ff00" };
            addEventListener("popstate", show);
            show();
        </script>)~~~"sv }; } };
    auto url = server.url("127.0.0.1"sv, "/"sv);
    auto url_with_fragment = url;
    url_with_fragment.set_fragment("there"sv);
    auto& window = new_window_with_history({ { url, url_with_fragment } });
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    PreviewLiftObserver observer { window };
    go_back(window);
    EXPECT(QTest::qWaitFor([&] { return observer.has_lifted(); }, 1000));
    EXPECT_EQ(window.view().url(), url);
    EXPECT_EQ(observer.revealed_color(), QColor(0, 255, 0));
}

TEST_CASE(slow_presses_on_the_history_pill_load_only_the_last_page)
{
    size_t middle_page_requests = 0;
    Test::PageServer server { [&](StringView path) {
        if (path == "/b"sv)
            ++middle_page_requests;
        return Test::PageResponse { .body = green_page };
    } };
    auto url = [&](StringView path) { return server.url("127.0.0.1"sv, path); };
    auto& window = new_window_with_history({ { url("/a"sv), url("/b"sv), url("/c"sv) } });
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };
    EXPECT_EQ(middle_page_requests, 1u);

    QRect back_rect { 100, 100, 32, 32 };
    QCursor::setPos(window.mapToGlobal(back_rect.center()));
    window.blujay_history_trail()->begin_button_traversal(*window.current_tab(), -1, back_rect, back_rect.translated(40, 0));
    auto* back_button = window.findChild<QWidget*>("BlujayNavPill")->findChild<QWidget*>("BlujayNavPillButton");
    VERIFY(back_button);
    auto send = [&](QEvent::Type type) {
        auto position = back_button->rect().center();
        QMouseEvent event(type, position, back_button->mapToGlobal(position), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(back_button, &event);
    };
    QTest::qWait(80);
    send(QEvent::MouseButtonPress);
    // Longer than the pill waits for another press.
    QTest::qWait(400);
    EXPECT_EQ(window.view().url(), url("/c"sv));
    send(QEvent::MouseButtonRelease);
    EXPECT(QTest::qWaitFor([&] { return window.view().url() == url("/a"sv); }, 1000));
    EXPECT_EQ(middle_page_requests, 1u);
}
