/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/ContextMenuRequest.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BlujayBackdrop.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayOverlay.h>

#include <QColor>
#include <QImage>
#include <QKeyEvent>

using Ladybird::BlujayBackdrop;
using Ladybird::BlujayOverlay;

TEST_CASE(blur_preserves_solid_color_without_edge_darkening)
{
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(QColor(180, 120, 60));

    BlujayBackdrop::blur_image(image, 4);

    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            auto pixel = image.pixel(x, y);
            EXPECT_EQ(qRed(pixel), 180);
            EXPECT_EQ(qGreen(pixel), 120);
            EXPECT_EQ(qBlue(pixel), 60);
        }
    }
}

TEST_CASE(blur_smooths_sharp_step_monotonically)
{
    QImage image(80, 40, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            image.setPixel(x, y, x < 40 ? qRgb(0, 0, 0) : qRgb(240, 240, 240));
    }

    BlujayBackdrop::blur_image(image, 3);

    // Far left stays black, far right stays bright, and the transition across x=40 is smooth and monotonic.
    EXPECT_EQ(qRed(image.pixel(0, 20)), 0);
    EXPECT_EQ(qRed(image.pixel(79, 20)), 240);

    int left_of_edge = qRed(image.pixel(39, 20));
    int right_of_edge = qRed(image.pixel(40, 20));
    EXPECT(left_of_edge > 40 && left_of_edge < 120);
    EXPECT(right_of_edge > 120 && right_of_edge < 200);

    for (int x = 1; x < image.width(); ++x)
        EXPECT(qRed(image.pixel(x, 20)) >= qRed(image.pixel(x - 1, 20)));
}

TEST_CASE(blur_handles_tiny_images_and_large_radius)
{
    QImage one_pixel(1, 1, QImage::Format_RGB32);
    one_pixel.setPixel(0, 0, qRgb(42, 84, 126));
    BlujayBackdrop::blur_image(one_pixel, 8);
    EXPECT_EQ(one_pixel.pixel(0, 0), qRgb(42, 84, 126));

    QImage tiny(3, 2, QImage::Format_RGB32);
    tiny.fill(QColor(200, 100, 50));
    tiny.setPixel(0, 0, qRgb(20, 40, 60));
    BlujayBackdrop::blur_image(tiny, 10);
    EXPECT_EQ(tiny.size(), QSize(3, 2));
    EXPECT(qRed(tiny.pixel(0, 0)) > 20 && qRed(tiny.pixel(0, 0)) < 200);
}

TEST_CASE(context_menu_opens_overlay_only_for_page_dead_space)
{
    auto make_link_navigation = []() {
        return Web::HTML::PreparedNavigationDescriptor {
            .url = {},
            .document_resource = {},
            .history_handling = Web::Bindings::NavigationHistoryBehavior::Auto,
            .navigation_api_state = {},
            .referrer_policy = Web::ReferrerPolicy::ReferrerPolicy::EmptyString,
            .user_involvement = Web::HTML::UserNavigationInvolvement::Activation,
            .navigation_id = {},
            .initial_insertion = Web::HTML::InitialInsertion::No,
            .csp_navigation_type = Web::ContentSecurityPolicy::Directives::NavigationType::Other,
            .source_snapshot_params = {},
            .initiator_origin_snapshot = URL::Origin::create_opaque(),
            .initiator_base_url_snapshot = {},
            .source_page_id = {},
        };
    };

    WebView::ContextMenuRequest page_request;
    page_request.kind = WebView::ContextMenuKind::Page;
    EXPECT(BlujayOverlay::should_open_for_context_menu(page_request, Qt::ArrowCursor));
    EXPECT(!BlujayOverlay::should_open_for_context_menu(page_request, Qt::PointingHandCursor));
    EXPECT(!BlujayOverlay::should_open_for_context_menu(page_request, Qt::IBeamCursor));
    EXPECT(!BlujayOverlay::should_open_for_context_menu(page_request, Qt::OpenHandCursor));
    EXPECT(!BlujayOverlay::should_open_for_context_menu(page_request, Qt::CrossCursor));

    WebView::ContextMenuRequest selected_text_request;
    selected_text_request.kind = WebView::ContextMenuKind::Page;
    selected_text_request.selected_text = "hello"_string;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(selected_text_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest interactive_page_request;
    interactive_page_request.kind = WebView::ContextMenuKind::Page;
    interactive_page_request.is_interactive = true;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(interactive_page_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest editable_page_request;
    editable_page_request.kind = WebView::ContextMenuKind::Page;
    editable_page_request.is_editable = true;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(editable_page_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest image_request;
    image_request.kind = WebView::ContextMenuKind::Image;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(image_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest media_request;
    media_request.kind = WebView::ContextMenuKind::Media;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(media_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest link_request;
    link_request.kind = WebView::ContextMenuKind::Link;
    link_request.link_navigation = make_link_navigation();
    EXPECT(!BlujayOverlay::should_open_for_context_menu(link_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest linked_image_request;
    linked_image_request.kind = WebView::ContextMenuKind::Image;
    linked_image_request.link_navigation = make_link_navigation();
    EXPECT(!BlujayOverlay::should_open_for_context_menu(linked_image_request, Qt::ArrowCursor));
}

TEST_CASE(toast_position_anchors_near_click_and_clamps_to_viewport)
{
    QSize const viewport(1200, 800);
    QSize const toast(100, 32);

    // Without an anchor, falls back to top-center.
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast), QPoint(550, 24));

    // Mid-viewport click places the pill centered horizontally and just above the link.
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast, QPoint(400, 300)), QPoint(350, 254));

    // Click near the top edge flips cleanly below the cursor instead of clipping off-screen.
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast, QPoint(400, 20)), QPoint(350, 40));

    // Clicks near left and right edges stay clamped within the viewport margin.
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast, QPoint(10, 300)), QPoint(12, 254));
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast, QPoint(1195, 300)), QPoint(1088, 254));

    // Click near the bottom edge remains safely inside the bottom margin.
    EXPECT_EQ(BlujayOverlay::toast_position_for_viewport(viewport, toast, QPoint(400, 795)), QPoint(350, 749));

    // Tiny viewport does not underflow or invert clamping bounds.
    auto tiny_pos = BlujayOverlay::toast_position_for_viewport(QSize(60, 20), toast, QPoint(30, 10));
    EXPECT_EQ(tiny_pos, QPoint(0, 0));
}

TEST_CASE(number_shortcuts_target_visible_shelf_bookmarks)
{
    auto make_bookmark = [](StringView id, StringView url_string) {
        return Ladybird::BookmarkItem {
            .id = MUST(String::from_utf8(id)),
            .date_added = {},
            .last_modified = {},
            .data = Ladybird::BookmarkItem::Bookmark {
                .url = URL::Parser::basic_parse(url_string).release_value(),
                .title = MUST(String::from_utf8(id)),
                .favicon_hash = {},
            },
        };
    };

    auto make_folder = [](StringView id, Vector<Ladybird::BookmarkItem> children) {
        return Ladybird::BookmarkItem {
            .id = MUST(String::from_utf8(id)),
            .date_added = {},
            .last_modified = {},
            .data = Ladybird::BookmarkItem::Folder {
                .title = MUST(String::from_utf8(id)),
                .children = move(children),
            },
        };
    };

    Vector<Ladybird::BookmarkItem> collapsed_children;
    collapsed_children.append(make_bookmark("hidden-1"sv, "https://hidden1.example/"sv));
    collapsed_children.append(make_bookmark("hidden-2"sv, "https://hidden2.example/"sv));

    Vector<Ladybird::BookmarkItem> expanded_children;
    expanded_children.append(make_bookmark("nested-1"sv, "https://nested1.example/"sv));
    expanded_children.append(make_bookmark("nested-2"sv, "https://nested2.example/"sv));

    Vector<Ladybird::BookmarkItem> root_items;
    root_items.append(make_bookmark("top-1"sv, "https://top1.example/"sv));
    root_items.append(make_folder("folder-collapsed"sv, move(collapsed_children)));
    root_items.append(make_folder("folder-expanded"sv, move(expanded_children)));
    root_items.append(make_bookmark("top-2"sv, "https://top2.example/"sv));

    HashTable<String> collapsed_folders;
    collapsed_folders.set("folder-collapsed"_string);

    // Out-of-range numbers return nullptr.
    EXPECT_EQ(BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 0), nullptr);
    EXPECT_EQ(BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 10), nullptr);

    // Folders themselves are skipped; collapsed folder children are skipped; expanded folder children are numbered in order.
    auto const* first = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 1);
    auto const* second = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 2);
    auto const* third = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 3);
    auto const* fourth = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 4);
    auto const* fifth = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 5);

    VERIFY(first && second && third && fourth);
    EXPECT_EQ(first->id, "top-1"_string);
    EXPECT_EQ(second->id, "nested-1"_string);
    EXPECT_EQ(third->id, "nested-2"_string);
    EXPECT_EQ(fourth->id, "top-2"_string);
    EXPECT_EQ(fifth, nullptr);

    // Expanding the collapsed folder includes its bookmarks in visible order.
    collapsed_folders.clear();
    auto const* now_second = BlujayOverlay::find_numbered_shelf_bookmark(root_items, collapsed_folders, 2);
    VERIFY(now_second);
    EXPECT_EQ(now_second->id, "hidden-1"_string);
}

TEST_CASE(keymap_binds_number_keys_to_shelf_items)
{
    for (int number = 1; number <= 9; ++number) {
        QKeyEvent event(QEvent::KeyPress, static_cast<Qt::Key>(Qt::Key_0 + number), Qt::NoModifier);
        auto binding = Ladybird::blujay_binding_for(event);
        VERIFY(binding.has_value());
        EXPECT_EQ(binding->command, Ladybird::BlujayCommand::GoToShelfItem);
        EXPECT_EQ(binding->argument, number);
    }
}

TEST_CASE(power_supply_battery_classification)
{
    using Reading = Ladybird::PowerSupplyReading;

    // Desktop with no power supplies is on AC.
    EXPECT(!BlujayBackdrop::is_on_battery_power({}));

    // Desktop with only a wireless peripheral battery (scope=Device) is still on AC.
    Array<Reading, 1> peripheral_only { {
        { .type = "Battery"_string, .scope = "Device"_string, .status = "Discharging"_string, .online = true },
    } };
    EXPECT(!BlujayBackdrop::is_on_battery_power(peripheral_only));

    // Laptop plugged into AC (even if battery reports Not charging due to charge threshold).
    Array<Reading, 2> laptop_on_ac { {
        { .type = "Mains"_string, .scope = {}, .status = {}, .online = true },
        { .type = "Battery"_string, .scope = "System"_string, .status = "Not charging"_string, .online = {} },
    } };
    EXPECT(!BlujayBackdrop::is_on_battery_power(laptop_on_ac));

    // Laptop plugged into USB-C charger.
    Array<Reading, 2> laptop_on_usbc { {
        { .type = "USB"_string, .scope = "System"_string, .status = {}, .online = true },
        { .type = "Battery"_string, .scope = "System"_string, .status = "Charging"_string, .online = {} },
    } };
    EXPECT(!BlujayBackdrop::is_on_battery_power(laptop_on_usbc));

    // Laptop on battery with Mains offline and battery discharging.
    Array<Reading, 2> laptop_discharging { {
        { .type = "Mains"_string, .scope = {}, .status = {}, .online = false },
        { .type = "Battery"_string, .scope = "System"_string, .status = "Discharging"_string, .online = {} },
    } };
    EXPECT(BlujayBackdrop::is_on_battery_power(laptop_discharging));

    // Laptop on battery where Mains is offline and battery status is Unknown.
    Array<Reading, 2> laptop_unknown_status_unplugged { {
        { .type = "Mains"_string, .scope = {}, .status = {}, .online = false },
        { .type = "Battery"_string, .scope = {}, .status = "Unknown"_string, .online = {} },
    } };
    EXPECT(BlujayBackdrop::is_on_battery_power(laptop_unknown_status_unplugged));

    // Battery-only driver: Discharging -> battery, Charging/Full -> AC.
    Array<Reading, 1> battery_only_discharging { {
        { .type = "Battery"_string, .scope = {}, .status = "Discharging"_string, .online = {} },
    } };
    EXPECT(BlujayBackdrop::is_on_battery_power(battery_only_discharging));

    Array<Reading, 1> battery_only_charging { {
        { .type = "Battery"_string, .scope = {}, .status = "Charging"_string, .online = {} },
    } };
    EXPECT(!BlujayBackdrop::is_on_battery_power(battery_only_charging));
}

TEST_CASE(overlay_blur_mode_resolution_and_parsing)
{
    EXPECT(BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Live, false));
    EXPECT(BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Live, true));
    EXPECT(!BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Still, false));
    EXPECT(!BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Still, true));
    EXPECT(BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Auto, false));
    EXPECT(!BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode::Auto, true));

    // Default appearance uses Auto.
    WebView::Appearance default_appearance;
    EXPECT_EQ(default_appearance.overlay_blur_mode, WebView::OverlayBlurMode::Auto);

    JsonObject live_json;
    live_json.set("overlayBlurMode"sv, "live"sv);
    EXPECT_EQ(WebView::Settings::parse_appearance(live_json).overlay_blur_mode, WebView::OverlayBlurMode::Live);

    JsonObject still_json;
    still_json.set("overlayBlurMode"sv, "still"sv);
    EXPECT_EQ(WebView::Settings::parse_appearance(still_json).overlay_blur_mode, WebView::OverlayBlurMode::Still);

    JsonObject unknown_json;
    unknown_json.set("overlayBlurMode"sv, "invalid"sv);
    EXPECT_EQ(WebView::Settings::parse_appearance(unknown_json).overlay_blur_mode, WebView::OverlayBlurMode::Auto);
}
