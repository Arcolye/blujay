/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "../../LibWebView/PageServer.h"
#include "BrowserTest.h"
#include <AK/ScopeGuard.h>
#include <LibURL/InternalURLs.h>
#include <LibURL/Parser.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>

#include <QAccessible>
#include <QApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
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
    QColor revealed_color() const
    {
        // On macOS, the Compositor holds the frame, and sends the snapshot of it later.
        EXPECT(QTest::qWaitFor([&] { return m_revealed_color.isValid(); }, 1000));
        return m_revealed_color;
    }

    virtual bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Hide && object->objectName() == "BlujayHistoryPreview" && !m_has_lifted) {
            m_has_lifted = true;
            m_window.view().take_scaled_visible_snapshot({ 64, 64 }, [self = QPointer { this }](QImage snapshot) {
                if (self && !snapshot.isNull())
                    self->m_revealed_color = snapshot.pixelColor(snapshot.width() / 2, snapshot.height() - 4);
            });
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

static void press_key(BrowserWindow& window, Qt::Key key, QString const& text)
{
    for (auto type : { QEvent::ShortcutOverride, QEvent::KeyPress, QEvent::KeyRelease }) {
        QKeyEvent event(type, key, Qt::NoModifier, text);
        QApplication::sendEvent(&window.view(), &event);
    }
}

static BrowserWindow& new_window_in_command_mode(URL::URL const& url)
{
    auto& window = Application::the().new_window({ url });
    window.resize(1200, 800);
    window.show();
    window.activateWindow();
    VERIFY(QTest::qWaitFor([&] { return window.view().url() == url && !window.view().is_loading(); }, 10000));
    window.view().setFocus();
    VERIFY(QTest::qWaitFor([&] { return QApplication::focusWidget() == &window.view(); }));
    window.blujay_overlay()->toggle_command_mode();
    return window;
}

static void close_window_in_command_mode(BrowserWindow* window)
{
    // All windows share the mode.
    if (window)
        window->blujay_overlay()->toggle_command_mode();
    delete window;
}

TEST_CASE(command_mode_pauses_while_a_text_field_of_the_page_has_focus)
{
    Test::PageServer server { [](StringView) { return Test::PageResponse { .body = R"~~~(
        <style>body > * { position: absolute; left: 0; width: 200px; height: 40px; margin: 0; box-sizing: border-box }</style>
        <input style="top: 0">
        <input type=password style="top: 50px">
        <textarea style="top: 100px"></textarea>
        <div contenteditable style="top: 150px"></div>
        <iframe style="top: 200px; border: 0" srcdoc="<body style='margin: 0'><input style='width: 200px; height: 40px'>"></iframe>
        <input readonly style="top: 250px">
        <input type=checkbox style="top: 300px">
        <button style="top: 350px">button</button>
        <script>
            let keys = "";
            const listen = target => target.addEventListener("keydown", event => { document.title = keys += event.key });
            listen(window);
            onload = () => listen(frames[0]);
        </script>)~~~"sv }; } };
    auto& window = new_window_in_command_mode(server.url("127.0.0.1"sv, "/"sv));
    ScopeGuard cleanup = [window = QPointer { &window }] { close_window_in_command_mode(window.data()); };
    auto& overlay = *window.blujay_overlay();
    auto& view = window.view();

    EXPECT(overlay.is_command_mode_active());

    size_t typed_keys = 0;
    for (int top : { 0, 50, 100, 150, 200 }) {
        click(view, { 100, top + 20 });
        EXPECT(QTest::qWaitFor([&] { return !overlay.is_command_mode_active(); }));
        press_key(window, Qt::Key_T, "t");
        ++typed_keys;
        EXPECT(QTest::qWaitFor([&] { return view.title() == Utf16String::repeated('t', typed_keys); }));
        EXPECT(!overlay.is_open());

        // It resumes once the field loses focus.
        click(view, { 600, 600 });
        EXPECT(QTest::qWaitFor([&] { return overlay.is_command_mode_active(); }));
    }

    for (int top : { 250, 300, 350 }) {
        click(view, { 100, top + 20 });
        QTest::qWait(200);
        EXPECT(overlay.is_command_mode_active());
    }

    press_key(window, Qt::Key_T, "t");
    EXPECT(overlay.is_open());
    EXPECT_EQ(view.title(), Utf16String::repeated('t', typed_keys));
}

TEST_CASE(command_mode_resumes_when_the_text_field_goes_away)
{
    Test::PageServer server { [](StringView path) {
        if (path == "/results"sv)
            return Test::PageResponse { .body = "results"sv };
        // The page changes itself, as with a search field that closes after a while.
        return Test::PageResponse { .body = R"~~~(
            <body><script>
                const isFrame = location.search.includes("frame");
                const field = document.createElement(isFrame ? "iframe" : "input");
                if (isFrame) field.srcdoc = "<input>";
                document.body.append(field);
                const focus = () => {
                    (isFrame ? field.contentDocument.querySelector("input") : field).focus();
                    document.title = "focused";
                };
                isFrame ? field.onload = focus : focus();
                onresize = () => {
                    if (location.search.includes("blur")) field.blur();
                    if (location.search.includes("remove")) field.remove();
                    if (location.search.includes("hide")) field.style.display = "none";
                    if (location.search.includes("disable")) field.disabled = true;
                    if (location.search.includes("navigate")) { field.onload = null; field.removeAttribute("srcdoc"); field.src = "/results"; }
                };
            </script>)~~~"sv };
    } };
    for (auto query : { "blur"sv, "remove"sv, "hide"sv, "disable"sv, "frame-remove"sv, "frame-navigate"sv }) {
        auto url = server.url("127.0.0.1"sv, "/"sv);
        url.set_query(query);
        auto& window = new_window_in_command_mode(url);
        ScopeGuard cleanup = [window = QPointer { &window }] { close_window_in_command_mode(window.data()); };
        auto& overlay = *window.blujay_overlay();
        EXPECT(QTest::qWaitFor([&] { return window.view().title() == "focused"_utf16 && !overlay.is_command_mode_active(); }));

        window.resize(1000, 700);
        auto resumed = QTest::qWaitFor([&] { return overlay.is_command_mode_active(); });
        if (!resumed)
            warnln("Command Mode did not resume: {}", query);
        EXPECT(resumed);
    }
}

TEST_CASE(command_mode_resumes_when_the_page_with_the_text_field_is_left)
{
    Test::PageServer server { [](StringView path) {
        return Test::PageResponse { .body = path == "/form"sv ? "<title>form</title><input autofocus>"sv : "<title>results</title><p>results</p>"sv };
    } };
    // The page on localhost is in another process.
    for (auto host : { "127.0.0.1"sv, "localhost"sv }) {
        auto form_url = server.url("127.0.0.1"sv, "/form"sv);
        auto& window = new_window_in_command_mode(form_url);
        ScopeGuard cleanup = [window = QPointer { &window }] { close_window_in_command_mode(window.data()); };
        auto& overlay = *window.blujay_overlay();
        EXPECT(QTest::qWaitFor([&] { return !overlay.is_command_mode_active(); }));

        window.current_tab()->navigate(server.url(host, "/results"sv));
        EXPECT(QTest::qWaitFor([&] { return window.view().title() == "results"_utf16; }, 10000));
        EXPECT(QTest::qWaitFor([&] { return overlay.is_command_mode_active(); }));

        window.view().traverse_the_history_by_delta(-1);
        EXPECT(QTest::qWaitFor([&] { return window.view().title() == "form"_utf16 && !overlay.is_command_mode_active(); }, 10000));
    }
}

static QAccessibleInterface* find_accessible(QAccessibleInterface* root, QAccessible::Role role, QString const& name_prefix)
{
    if (!root || !root->isValid())
        return nullptr;
    if (root->role() == role && root->text(QAccessible::Name).trimmed().startsWith(name_prefix))
        return root;
    int count = root->childCount();
    for (int i = 0; i < count; ++i) {
        if (auto* found = find_accessible(root->child(i), role, name_prefix))
            return found;
    }
    return nullptr;
}

TEST_CASE(settings_reaches_shortcuts_and_import_pages)
{
    bool previous_accessible = QAccessible::isActive();
    QAccessible::setActive(true);
    ScopeGuard restore_accessible = [&] { QAccessible::setActive(previous_accessible); };

    auto& window = Application::the().new_window({ URL::about_settings() });
    window.resize(1200, 800);
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    auto wait_for_page = [&](URL::URL const& expected_url, Utf16String const& expected_title) {
        VERIFY(QTest::qWaitFor([&] {
            return window.view().url() == expected_url && !window.view().is_loading() && window.view().title() == expected_title;
        }, 10000));
    };

    auto wait_for_control = [&](QAccessible::Role role, QString const& name) -> QAccessibleInterface* {
        QAccessibleInterface* found = nullptr;
        VERIFY(QTest::qWaitFor([&] {
            auto* root = QAccessible::queryAccessibleInterface(&window.view());
            found = find_accessible(root, role, name);
            return found != nullptr;
        }, 10000));
        return found;
    };

    wait_for_page(URL::about_settings(), "Settings"_utf16);

    auto* shortcuts_link = wait_for_control(QAccessible::Link, QStringLiteral("Keyboard shortcuts"));
    auto* import_link = wait_for_control(QAccessible::Link, QStringLiteral("Import from another browser"));
    VERIFY(shortcuts_link->actionInterface());
    VERIFY(import_link->actionInterface());

    shortcuts_link->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    wait_for_page(URL::about_shortcuts(), "Keyboard Shortcuts"_utf16);

    window.current_tab()->navigate(URL::about_settings());
    wait_for_page(URL::about_settings(), "Settings"_utf16);

    import_link = wait_for_control(QAccessible::Link, QStringLiteral("Import from another browser"));
    VERIFY(import_link->actionInterface());
    import_link->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    wait_for_page(URL::about_import(), "Import from Another Browser"_utf16);

    auto browsing_url = URL::Parser::basic_parse("about:settings#browsing"sv).release_value();
    window.current_tab()->navigate(browsing_url);
    wait_for_page(browsing_url, "Settings"_utf16);

    auto* open_shortcuts_button = wait_for_control(QAccessible::Button, QStringLiteral("Keyboard shortcuts"));
    auto* open_import_button = wait_for_control(QAccessible::Button, QStringLiteral("Import from another browser"));
    VERIFY(open_shortcuts_button->actionInterface());
    VERIFY(open_import_button->actionInterface());

    open_shortcuts_button->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    wait_for_page(URL::about_shortcuts(), "Keyboard Shortcuts"_utf16);

    window.current_tab()->navigate(browsing_url);
    wait_for_page(browsing_url, "Settings"_utf16);

    open_import_button = wait_for_control(QAccessible::Button, QStringLiteral("Import from another browser"));
    VERIFY(open_import_button->actionInterface());
    open_import_button->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    wait_for_page(URL::about_import(), "Import from Another Browser"_utf16);
}

TEST_CASE(overlay_tints_only_header_for_private_and_isolated_and_folder_bar_on_mode_cycle)
{
    auto& window = Application::the().new_window({ URL::about_blank() });
    window.resize(1200, 800);
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    auto& overlay = *window.blujay_overlay();
    overlay.open();

    auto* top_band = overlay.findChild<QWidget*>("BlujayTopBand");
    auto* bottom_band = overlay.findChild<QWidget*>("BlujayBottomBand");
    auto* inline_bar = overlay.findChild<QWidget*>("BlujayInlineEditBar");
    VERIFY(top_band);
    VERIFY(bottom_band);
    VERIFY(inline_bar);

    auto const normal_backdrop = overlay.palette().color(QPalette::Window);
    auto const normal_top_style = top_band->styleSheet();
    auto const normal_bottom_style = bottom_band->styleSheet();
    auto const normal_overlay_style = overlay.styleSheet();

    // Pressing P tints only the header band purple; backdrop and footer stay untouched.
    overlay.open(BlujayOverlay::Mode::NewTab, BlujayOverlay::Focus::Address, BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(overlay.palette().color(QPalette::Window), normal_backdrop);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);
    EXPECT_NE(top_band->styleSheet(), normal_top_style);
    auto const private_top_style = top_band->styleSheet();

    // Pressing I tints only the header band cyan/teal; backdrop and footer stay untouched.
    overlay.open(BlujayOverlay::Mode::NewTab, BlujayOverlay::Focus::Address, BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(overlay.palette().color(QPalette::Window), normal_backdrop);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);
    EXPECT_NE(top_band->styleSheet(), normal_top_style);
    EXPECT_NE(top_band->styleSheet(), private_top_style);

    // Returning to Command Mode restores the normal header.
    overlay.open();
    EXPECT_EQ(top_band->styleSheet(), normal_top_style);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);

    // Pressing G opens the folder creation bar; Tab cycles Normal -> Isolated (cyan) -> Private (purple) -> Normal,
    // tinting the folder bar while keeping the top header band, backdrop, and footer untouched.
    QKeyEvent g_press(QEvent::KeyPress, Qt::Key_G, Qt::NoModifier, "g");
    QApplication::sendEvent(&overlay, &g_press);
    EXPECT(inline_bar->isVisible());
    EXPECT_EQ(top_band->styleSheet(), normal_top_style);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);
    EXPECT_EQ(overlay.styleSheet(), normal_overlay_style);

    auto* inline_edit = overlay.findChild<QWidget*>("BlujayInlineEdit");
    VERIFY(inline_edit);
    auto send_tab = [&] {
        QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QApplication::sendEvent(inline_edit, &tab);
    };

    // Normal -> Isolated
    send_tab();
    EXPECT_EQ(overlay.palette().color(QPalette::Window), normal_backdrop);
    EXPECT_EQ(top_band->styleSheet(), normal_top_style);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);
    auto const isolated_folder_style = overlay.styleSheet();
    EXPECT_NE(isolated_folder_style, normal_overlay_style);

    // Isolated -> Private
    send_tab();
    EXPECT_EQ(overlay.palette().color(QPalette::Window), normal_backdrop);
    EXPECT_EQ(top_band->styleSheet(), normal_top_style);
    EXPECT_EQ(bottom_band->styleSheet(), normal_bottom_style);
    auto const private_folder_style = overlay.styleSheet();
    EXPECT_NE(private_folder_style, normal_overlay_style);
    EXPECT_NE(private_folder_style, isolated_folder_style);

    // Private -> Normal
    send_tab();
    EXPECT_EQ(overlay.styleSheet(), normal_overlay_style);

    // Dark mode also tints only the header band on P/I while keeping backdrop and footer normal.
    Theme::set_interface_theme(WebView::ThemePreference::Dark);
    ScopeGuard restore_theme = [&] {
        Theme::set_interface_theme(WebView::ThemePreference::System);
    };
    overlay.open();
    auto const dark_backdrop = overlay.palette().color(QPalette::Window);
    auto const dark_normal_top_style = top_band->styleSheet();
    auto const dark_normal_bottom_style = bottom_band->styleSheet();

    overlay.open(BlujayOverlay::Mode::NewTab, BlujayOverlay::Focus::Address, BlujayTabTree::FolderMode::Private);
    EXPECT_EQ(overlay.palette().color(QPalette::Window), dark_backdrop);
    EXPECT_EQ(bottom_band->styleSheet(), dark_normal_bottom_style);
    EXPECT_NE(top_band->styleSheet(), dark_normal_top_style);
    auto const dark_private_top_style = top_band->styleSheet();

    overlay.open(BlujayOverlay::Mode::NewTab, BlujayOverlay::Focus::Address, BlujayTabTree::FolderMode::Isolated);
    EXPECT_EQ(overlay.palette().color(QPalette::Window), dark_backdrop);
    EXPECT_EQ(bottom_band->styleSheet(), dark_normal_bottom_style);
    EXPECT_NE(top_band->styleSheet(), dark_normal_top_style);
    EXPECT_NE(top_band->styleSheet(), dark_private_top_style);
}

#if defined(LADYBIRD_HAS_UPDATE_CHECK)
TEST_CASE(update_check_download_buttons_link_to_blujay_website)
{
    auto& window = Application::the().new_window({ URL::about_blank() });
    window.resize(1200, 800);
    window.show();
    window.activateWindow();
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    auto click_card_button = [&](QString const& label) {
        QPushButton* button = nullptr;
        VERIFY(QTest::qWaitFor([&] {
            for (auto* candidate : window.findChildren<QPushButton*>()) {
                if (candidate->isVisible() && candidate->text() == label) {
                    button = candidate;
                    return true;
                }
            }
            return false;
        }, 5000));
        button->click();
    };

    auto expected_url = URL::Parser::basic_parse("https://blujaybrowser.com/"sv).release_value();

    HubClientStub& ui = HubConnection::the();

    // UpdateAvailable -> Download button opens https://blujaybrowser.com/
    int tabs_before = window.tab_count();
    ui.app_display_update_check_result(
        WebView::UpdateCheckResult::Kind::UpdateAvailable,
        "9.9.9"_string,
        {},
        WebView::InstallMethod::AppImage,
        WebView::UpdateCheckTrigger::UserInitiated);
    click_card_button(QStringLiteral("Download"));
    VERIFY(QTest::qWaitFor([&] { return window.tab_count() == tabs_before + 1 && window.current_tab()->view().url() == expected_url; }, 5000));
    EXPECT_EQ(window.current_tab()->view().url(), expected_url);

    // NoReleaseForSystem -> Go to downloads button opens https://blujaybrowser.com/
    tabs_before = window.tab_count();
    ui.app_display_update_check_result(
        WebView::UpdateCheckResult::Kind::NoReleaseForSystem,
        {},
        {},
        WebView::InstallMethod::AppImage,
        WebView::UpdateCheckTrigger::UserInitiated);
    click_card_button(QStringLiteral("Go to downloads"));
    VERIFY(QTest::qWaitFor([&] { return window.tab_count() == tabs_before + 1 && window.current_tab()->view().url() == expected_url; }, 5000));
    EXPECT_EQ(window.current_tab()->view().url(), expected_url);
}
#endif

TEST_CASE(screen_sharing_pill_shows_over_page_switches_to_sharing_tab_and_stops)
{
    Test::PageServer server { [](StringView) { return Test::PageResponse { .body = page_that_shares_a_screen }; } };
    auto& window = new_window_with_sharing_tab(server);
    window.show();
    ScopeGuard cleanup = [window = QPointer { &window }] { delete window.data(); };

    auto* sharing_tab = window.tab_at(0);
    auto* other_tab = window.current_tab();
    auto& overlay = *window.blujay_overlay();
    auto* pill = window.findChild<QWidget*>("BlujayScreenSharingPill");
    auto* stop_button = window.findChild<QPushButton*>("BlujaySharingPillStop");
    VERIFY(pill);
    VERIFY(stop_button);

    // Visible over the page while viewing another tab (even without ever opening the overlay).
    EXPECT(QTest::qWaitFor([&] { return pill->isVisible(); }, 5000));
    EXPECT_EQ(window.current_tab(), other_tab);

    // Hides while the overlay is open (where the Desk row shows it) and reappears when closed.
    overlay.open();
    EXPECT(QTest::qWaitFor([&] { return !pill->isVisible(); }, 5000));
    overlay.close();
    EXPECT(QTest::qWaitFor([&] { return pill->isVisible(); }, 5000));

    // Clicking the pill's label area while on another tab jumps straight to the sharing tab.
    click(*pill, QPoint(28, pill->height() / 2));
    EXPECT(QTest::qWaitFor([&] { return window.current_tab() == sharing_tab; }, 5000));
    EXPECT(pill->isVisible());

    // Clicking Stop ends screen sharing and hides the pill.
    stop_button->click();
    EXPECT(QTest::qWaitFor([&] { return sharing_tab->view().title() == "stopped"_utf16; }, 5000));
    EXPECT(QTest::qWaitFor([&] { return !pill->isVisible(); }, 15000));
}
