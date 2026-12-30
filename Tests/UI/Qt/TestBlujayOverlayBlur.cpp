/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/ContextMenuRequest.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BlujayBackdrop.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BlujayOverlayWidgets.h>

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QImage>
#include <QKeyEvent>
#include <QListWidgetItem>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QTemporaryDir>

using Ladybird::BlujayBackdrop;
using Ladybird::BlujayOverlay;

// Qt 6.12 added a constructor of QDragEnterEvent that takes a QPointF, and deprecated the one that takes a QPoint.
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragEnterPosition = QPointF;
#else
using DragEnterPosition = QPoint;
#endif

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
    auto link_url = URL::Parser::basic_parse("https://example.com/"sv).release_value();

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
    link_request.link_url = link_url;
    EXPECT(!BlujayOverlay::should_open_for_context_menu(link_request, Qt::ArrowCursor));

    WebView::ContextMenuRequest linked_image_request;
    linked_image_request.kind = WebView::ContextMenuKind::Image;
    linked_image_request.link_url = link_url;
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

    Vector<Ladybird::BookmarkItem> deep_children;
    deep_children.append(make_bookmark("deep-1"sv, "https://deep1.example/"sv));
    deep_children.append(make_bookmark("deep-2"sv, "https://deep2.example/"sv));

    Vector<Ladybird::BookmarkItem> collapsed_children;
    collapsed_children.append(make_bookmark("hidden-1"sv, "https://hidden1.example/"sv));
    collapsed_children.append(make_folder("subfolder-collapsed"sv, move(deep_children)));

    Vector<Ladybird::BookmarkItem> expanded_children;
    expanded_children.append(make_bookmark("nested-1"sv, "https://nested1.example/"sv));
    expanded_children.append(make_bookmark("nested-2"sv, "https://nested2.example/"sv));

    Vector<Ladybird::BookmarkItem> root_items;
    root_items.append(make_bookmark("top-1"sv, "https://top1.example/"sv));
    root_items.append(make_folder("folder-collapsed"sv, move(collapsed_children)));
    root_items.append(make_folder("folder-expanded"sv, move(expanded_children)));
    root_items.append(make_folder("folder-empty"sv, {}));
    root_items.append(make_bookmark("top-2"sv, "https://top2.example/"sv));

    // Out-of-range numbers return nullptr.
    EXPECT_EQ(BlujayOverlay::find_numbered_shelf_item(root_items, {}, 0), nullptr);
    EXPECT_EQ(BlujayOverlay::find_numbered_shelf_item(root_items, {}, 10), nullptr);

    // Top-level 1-9 cover direct root siblings (both bookmarks and folders), unaffected by expanded folders.
    auto const* first = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 1);
    auto const* second = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 2);
    auto const* third = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 3);
    auto const* fourth = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 4);
    auto const* fifth = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 5);
    auto const* sixth = BlujayOverlay::find_numbered_shelf_item(root_items, {}, 6);

    VERIFY(first && second && third && fourth && fifth);
    EXPECT_EQ(first->id, "top-1"_string);
    EXPECT_EQ(second->id, "folder-collapsed"_string);
    EXPECT_EQ(third->id, "folder-expanded"_string);
    EXPECT_EQ(fourth->id, "folder-empty"_string);
    EXPECT_EQ(fifth->id, "top-2"_string);
    EXPECT_EQ(sixth, nullptr);

    // Scoped numbering lists direct children of the active folder (bookmarks and subfolders).
    auto const* child_1 = BlujayOverlay::find_numbered_shelf_item(root_items, "folder-collapsed"_string, 1);
    auto const* child_2 = BlujayOverlay::find_numbered_shelf_item(root_items, "folder-collapsed"_string, 2);
    auto const* child_3 = BlujayOverlay::find_numbered_shelf_item(root_items, "folder-collapsed"_string, 3);
    VERIFY(child_1 && child_2);
    EXPECT_EQ(child_1->id, "hidden-1"_string);
    EXPECT_EQ(child_2->id, "subfolder-collapsed"_string);
    EXPECT_EQ(child_3, nullptr);

    // Recursive drill-down in open overlay temporarily expands collapsed folders and restores them on bookmark pick.
    HashTable<String> collapsed_folders;
    collapsed_folders.set("folder-collapsed"_string);
    collapsed_folders.set("subfolder-collapsed"_string);
    BlujayOverlay::ShelfNumberScope scope;

    auto step1 = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 2, false, true);
    EXPECT_EQ(step1.kind, BlujayOverlay::ShelfNumberActivation::Kind::DrilledIntoFolder);
    EXPECT_EQ(scope.active_folder_id, "folder-collapsed"_string);
    EXPECT(!scope.held_ctrl);
    EXPECT(!collapsed_folders.contains("folder-collapsed"_string));
    EXPECT(collapsed_folders.contains("subfolder-collapsed"_string));

    auto step2 = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 2, false, true);
    EXPECT_EQ(step2.kind, BlujayOverlay::ShelfNumberActivation::Kind::DrilledIntoFolder);
    EXPECT_EQ(scope.active_folder_id, "subfolder-collapsed"_string);
    EXPECT(!collapsed_folders.contains("subfolder-collapsed"_string));

    // Out-of-range digit inside a folder is a no-op that preserves the active folder scope.
    auto noop_digit = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 9, false, true);
    EXPECT_EQ(noop_digit.kind, BlujayOverlay::ShelfNumberActivation::Kind::NoOp);
    EXPECT_EQ(scope.active_folder_id, "subfolder-collapsed"_string);

    auto step3 = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 2, false, true);
    EXPECT_EQ(step3.kind, BlujayOverlay::ShelfNumberActivation::Kind::OpenBookmark);
    VERIFY(step3.target);
    EXPECT_EQ(step3.target->id, "deep-2"_string);
    EXPECT(!scope.is_active());
    EXPECT(collapsed_folders.contains("folder-collapsed"_string));
    EXPECT(collapsed_folders.contains("subfolder-collapsed"_string));

    // Pressing an empty folder is a no-op and does not enter a dead scope.
    auto empty_step = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 4, false, true);
    EXPECT_EQ(empty_step.kind, BlujayOverlay::ShelfNumberActivation::Kind::NoOp);
    EXPECT(!scope.is_active());

    // Already-expanded folders stay expanded after reset; only collapsed folders re-collapse.
    auto expanded_step = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 3, false, true);
    EXPECT_EQ(expanded_step.kind, BlujayOverlay::ShelfNumberActivation::Kind::DrilledIntoFolder);
    EXPECT(!collapsed_folders.contains("folder-expanded"_string));
    EXPECT(BlujayOverlay::reset_shelf_number_scope_state(scope, collapsed_folders));
    EXPECT(!scope.is_active());
    EXPECT(!collapsed_folders.contains("folder-expanded"_string));
    EXPECT(collapsed_folders.contains("folder-collapsed"_string));

    // Closed-overlay held-Ctrl chording drills in without modifying collapsed_folders, and resets cleanly on Ctrl release.
    auto ctrl_step1 = BlujayOverlay::step_shelf_number_scope(scope, root_items, collapsed_folders, 2, true, false);
    EXPECT_EQ(ctrl_step1.kind, BlujayOverlay::ShelfNumberActivation::Kind::DrilledIntoFolder);
    EXPECT(scope.held_ctrl);
    EXPECT(collapsed_folders.contains("folder-collapsed"_string));
    EXPECT(BlujayOverlay::reset_shelf_number_scope_state(scope, collapsed_folders));
    EXPECT(!scope.is_active());
    EXPECT(!scope.held_ctrl);
    EXPECT(collapsed_folders.contains("folder-collapsed"_string));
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

TEST_CASE(overlay_blur_mode_resolution)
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
}

TEST_CASE(folder_mode_inheritance_and_choices_enforce_private_monotonicity)
{
    using Mode = Ladybird::BlujayTabTree::FolderMode;

    // Normal parent allows all three modes.
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Default, Mode::Default), Mode::Default);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Default, Mode::Isolated), Mode::Isolated);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Default, Mode::Private), Mode::Private);
    auto normal_choices = BlujayOverlay::allowed_folder_mode_choices(Mode::Default);
    EXPECT_EQ(normal_choices.size(), 3u);
    EXPECT_EQ(normal_choices[0].mode, Mode::Default);
    EXPECT_EQ(normal_choices[1].mode, Mode::Isolated);
    EXPECT_EQ(normal_choices[2].mode, Mode::Private);

    // Isolated parent allows Inherit (Default), separate Isolated, and Private.
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Isolated, Mode::Default), Mode::Default);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Isolated, Mode::Isolated), Mode::Isolated);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Isolated, Mode::Private), Mode::Private);
    auto isolated_choices = BlujayOverlay::allowed_folder_mode_choices(Mode::Isolated);
    EXPECT_EQ(isolated_choices.size(), 3u);

    // Private parent clamps Isolated back to Inherit (Default) and omits Isolated from choices.
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Private, Mode::Default), Mode::Default);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Private, Mode::Isolated), Mode::Default);
    EXPECT_EQ(BlujayOverlay::clamp_child_folder_mode(Mode::Private, Mode::Private), Mode::Private);
    auto private_choices = BlujayOverlay::allowed_folder_mode_choices(Mode::Private);
    EXPECT_EQ(private_choices.size(), 2u);
    EXPECT_EQ(private_choices[0].mode, Mode::Default);
    EXPECT_EQ(private_choices[1].mode, Mode::Private);
}

TEST_CASE(dropped_tab_session_rules_are_monotonic)
{
    using Mode = Ladybird::BlujayTabTree::FolderMode;
    auto const iso_key = Optional<String> { "isolated-work"_string };
    auto const priv_key = Optional<String> { "blujay-private-1"_string };

    // Normal -> Isolated reopens in destination container without erasing history.
    auto normal_to_iso = BlujayOverlay::resolve_dropped_tab_session(Mode::Default, Mode::Isolated, iso_key);
    EXPECT(normal_to_iso.should_reopen);
    EXPECT_EQ(normal_to_iso.is_private, WebView::IsPrivate::No);
    EXPECT_EQ(normal_to_iso.session_key, iso_key);
    EXPECT(!normal_to_iso.erase_history);

    // Normal -> Private and Isolated -> Private both tighten to Private and erase history.
    for (auto source_mode : Array { Mode::Default, Mode::Isolated }) {
        auto to_priv = BlujayOverlay::resolve_dropped_tab_session(source_mode, Mode::Private, priv_key);
        EXPECT(to_priv.should_reopen);
        EXPECT_EQ(to_priv.is_private, WebView::IsPrivate::Yes);
        EXPECT_EQ(to_priv.session_key, priv_key);
        EXPECT(to_priv.erase_history);
    }

    // Already Isolated or Private moving to Normal/Isolated, or Private -> Private, stays in its live session.
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Default, Mode::Default, {}).should_reopen);
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Isolated, Mode::Default, {}).should_reopen);
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Isolated, Mode::Isolated, iso_key).should_reopen);
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Private, Mode::Default, {}).should_reopen);
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Private, Mode::Isolated, iso_key).should_reopen);
    EXPECT(!BlujayOverlay::resolve_dropped_tab_session(Mode::Private, Mode::Private, priv_key).should_reopen);
}

TEST_CASE(keymap_unifies_global_actions_and_editing_commands)
{
    using Ladybird::BlujayCommand;
    using Ladybird::BlujayGlobalAction;

    // '/' and 'T' both resolve to the single NewTabAddress command.
    {
        QKeyEvent slash(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier);
        QKeyEvent t_key(QEvent::KeyPress, Qt::Key_T, Qt::NoModifier);
        auto slash_binding = Ladybird::blujay_binding_for(slash);
        auto t_binding = Ladybird::blujay_binding_for(t_key);
        VERIFY(slash_binding.has_value() && t_binding.has_value());
        EXPECT_EQ(slash_binding->command, BlujayCommand::NewTabAddress);
        EXPECT_EQ(t_binding->command, BlujayCommand::NewTabAddress);
    }

    // Global actions cover toggle, Ctrl+L, Ctrl+T, Ctrl+P, Ctrl+I, Ctrl+/, Ctrl+Shift+C, Ctrl+Shift+N.
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_F18, Qt::NoModifier)) == BlujayGlobalAction::Toggle);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_L, Qt::ControlModifier)) == BlujayGlobalAction::OpenCurrent);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_T, Qt::ControlModifier)) == BlujayGlobalAction::OpenNew);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier)) == BlujayGlobalAction::OpenNewPrivate);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_I, Qt::ControlModifier)) == BlujayGlobalAction::OpenNewIsolated);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Slash, Qt::ControlModifier)) == BlujayGlobalAction::OpenNew);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier)) == BlujayGlobalAction::CopyUrl);
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier)) == BlujayGlobalAction::NewPrivateFolder);
    EXPECT(!Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier)).has_value());
    EXPECT(!Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier)).has_value());
    EXPECT(!Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier)).has_value());

    // about:shortcuts lists Ctrl+P and Ctrl+I (⌘+P / ⌘+I on macOS) among the keys that work on the page.
    {
        auto shortcuts_json = Ladybird::blujay_shortcuts_as_json();
        auto const& shortcuts = shortcuts_json.as_object();

        auto count_listed = [&](StringView section, StringView last_key, size_t key_count) {
            size_t count = 0;
            for (auto const& group : shortcuts.get_array(section)->values()) {
                for (auto const& shortcut : group.as_object().get_array("shortcuts"sv)->values()) {
                    for (auto const& combination : shortcut.as_object().get_array("keys"sv)->values()) {
                        auto const& keys = combination.as_array().values();
                        if (keys.size() == key_count && keys.last().as_string() == last_key)
                            ++count;
                    }
                }
            }
            return count;
        };
        EXPECT_EQ(count_listed("page"sv, "P"sv, 2), 1u);
        EXPECT_EQ(count_listed("page"sv, "I"sv, 2), 1u);

        // Keys that share a row are still listed, as other ways to press it.
        EXPECT_EQ(count_listed("overlay"sv, "T"sv, 1), 1u);
        EXPECT_EQ(count_listed("overlay"sv, "/"sv, 1), 1u);
        EXPECT_EQ(count_listed("overlay"sv, "0"sv, 1), 1u);

        // Every listed binding is in exactly one group, next to the group of address bar keys.
        size_t listed_bindings = 0;
        for (auto const& binding : Ladybird::blujay_command_bindings()) {
            if (!binding.keys.is_empty())
                ++listed_bindings;
        }
        size_t grouped_bindings = 0;
        for (auto const& group : shortcuts.get_array("overlay"sv)->values()) {
            auto const& group_shortcuts = group.as_object().get_array("shortcuts"sv)->values();
            EXPECT(!group_shortcuts.is_empty());
            if (group.as_object().get_string("id"sv) != "address"sv)
                grouped_bindings += group_shortcuts.size();
        }
        EXPECT_EQ(grouped_bindings, listed_bindings);

        EXPECT_EQ(shortcuts.get_array("starters"sv)->size(), 3u);
    }

    // Editing commands cover navigation, Esc, Enter, Tab, Ctrl+W, Ctrl+R, F5, and ignore plain typing.
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier)) == BlujayCommand::Close);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier)) == BlujayCommand::SelectNext);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier)) == BlujayCommand::SelectPrevious);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier)) == BlujayCommand::SwitchPane);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier)) == BlujayCommand::Activate);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier)) == BlujayCommand::CloseTab);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier)) == BlujayCommand::Reload);
    EXPECT(Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier)) == BlujayCommand::Reload);
    EXPECT(!Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier)).has_value());
    EXPECT(!Ladybird::blujay_editing_command_for(QKeyEvent(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier)).has_value());
}

TEST_CASE(location_edit_routes_move_up_and_down_to_overlay_selection)
{
    using Type = Web::TextEditingCommand::Type;

    Ladybird::BlujayLocationEdit edit;
    edit.setText("hello world");
    edit.setCursorPosition(5);

    Vector<int> deltas;
    bool has_rows = true;
    edit.on_move_selection = [&](int delta) {
        if (!has_rows)
            return false;
        deltas.append(delta);
        return true;
    };

    edit.apply_text_editing_command({ Type::MoveDown });
    edit.apply_text_editing_command({ Type::MoveUp });
    EXPECT_EQ(deltas.size(), 2u);
    EXPECT_EQ(deltas[0], 1);
    EXPECT_EQ(deltas[1], -1);
    EXPECT_EQ(edit.cursorPosition(), 5);

    // Extending selection keeps normal line-edit behavior instead of moving overlay rows.
    edit.apply_text_editing_command({ Type::MoveDown, true });
    EXPECT_EQ(deltas.size(), 2u);
    EXPECT(edit.selectedText() == " world");

    // Without selectable rows, MoveUp/MoveDown fall back to line-edit caret movement.
    has_rows = false;
    edit.setCursorPosition(5);
    edit.apply_text_editing_command({ Type::MoveUp });
    EXPECT_EQ(edit.cursorPosition(), 0);
    edit.apply_text_editing_command({ Type::MoveDown });
    EXPECT_EQ(edit.cursorPosition(), 11);

#ifdef AK_OS_MACOS
    has_rows = true;
    deltas.clear();
    QKeyEvent ctrl_n { QEvent::KeyPress, Qt::Key_N, Qt::MetaModifier };
    QCoreApplication::sendEvent(&edit, &ctrl_n);
    QKeyEvent ctrl_p { QEvent::KeyPress, Qt::Key_P, Qt::MetaModifier };
    QCoreApplication::sendEvent(&edit, &ctrl_p);
    EXPECT_EQ(deltas.size(), 2u);
    EXPECT_EQ(deltas[0], 1);
    EXPECT_EQ(deltas[1], -1);

    edit.setText("hello world!");
    edit.setCursorPosition(11);
    QKeyEvent cmd_backspace { QEvent::KeyPress, Qt::Key_Backspace, Qt::ControlModifier };
    QCoreApplication::sendEvent(&edit, &cmd_backspace);
    EXPECT(edit.text() == "!");
    EXPECT_EQ(edit.cursorPosition(), 0);
    edit.undo();
    EXPECT(edit.text() == "hello world!");

    edit.setCursorPosition(5);
    QKeyEvent cmd_delete { QEvent::KeyPress, Qt::Key_Delete, Qt::ControlModifier };
    QCoreApplication::sendEvent(&edit, &cmd_delete);
    EXPECT(edit.text() == "hello world!");
#endif
}

TEST_CASE(new_tab_tip_points_at_new_tab_button_and_triggers_on_click)
{
    using Ladybird::BlujayNewTabTip;

    QRect anchor(1024, 14, 36, 36);
    QSize container(1100, 760);
    QSize card_size(270, 44);

    auto placement = BlujayNewTabTip::compute_placement(anchor, container, card_size);
    QRect global_card = placement.card_rect.translated(placement.widget_rect.topLeft());
    QPointF global_tip = placement.arrow_tip + placement.widget_rect.topLeft();
    QRectF global_arrow = placement.arrow.boundingRect().translated(placement.widget_rect.topLeft());

    // The card sits below and to the left of the button, and the arrow ends just under the button without touching it.
    EXPECT(global_card.top() >= anchor.bottom() + 80);
    EXPECT(global_card.right() < anchor.left());
    EXPECT(global_tip.x() >= anchor.left() && global_tip.x() <= anchor.right());
    EXPECT(global_tip.y() <= anchor.bottom() + 12.0);
    EXPECT(global_arrow.top() > anchor.bottom());
    EXPECT(global_arrow.right() <= container.width());
    EXPECT(!global_arrow.intersects(global_card));

    // Narrow container keeps the card and the arrow inside bounds.
    QRect narrow_anchor(276, 14, 36, 36);
    auto narrow = BlujayNewTabTip::compute_placement(narrow_anchor, QSize(340, 420), card_size);
    QRect narrow_card = narrow.card_rect.translated(narrow.widget_rect.topLeft());
    QRectF narrow_arrow = narrow.arrow.boundingRect().translated(narrow.widget_rect.topLeft());
    EXPECT(narrow_card.left() >= 16);
    EXPECT(narrow_card.right() <= 340);
    EXPECT(narrow_arrow.right() <= 340);
    EXPECT(narrow_arrow.top() > narrow_anchor.bottom());
    EXPECT(!narrow_arrow.intersects(narrow_card));

    QWidget host;
    host.resize(1100, 760);
    BlujayNewTabTip tip(&host);
    bool clicked = false;
    tip.on_clicked = [&] { clicked = true; };
    tip.position_below(anchor, host.size());
    tip.show();

    auto live_placement = BlujayNewTabTip::compute_placement(anchor, host.size(), tip.card_size_hint());
    // The transparent area around the card and the arrow lets clicks through, above all to the button itself.
    EXPECT(!tip.mask().contains(anchor.center() - live_placement.widget_rect.topLeft()));
    EXPECT(!tip.mask().contains(QPoint(anchor.center().x(), anchor.bottom()) - live_placement.widget_rect.topLeft()));
    EXPECT(tip.mask().contains(live_placement.card_rect));

    // Clicking outside the card does not trigger on_clicked.
    QMouseEvent outside_press(QEvent::MouseButtonPress, QPointF(4, 4), QPointF(4, 4), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&tip, &outside_press);
    EXPECT(!clicked);

    // Clicking inside the hint card triggers on_clicked.
    QPointF inside = live_placement.card_rect.center();
    QMouseEvent inside_press(QEvent::MouseButtonPress, inside, inside, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&tip, &inside_press);
    EXPECT(clicked);
}

TEST_CASE(compact_shelf_width_scales_with_depth_and_header_toggle_clicks)
{
    using Ladybird::LEFT_NUMBER_GUTTER_PX;
    using Ladybird::MAX_VISUAL_TREE_DEPTH;
    using Ladybird::OverlayRowDelegate;
    using Ladybird::PaneHeaderWidget;
    using Ladybird::TREE_INDENT_PX;

    int depth0 = OverlayRowDelegate::compact_shelf_width_for_depth(0);
    int depth1 = OverlayRowDelegate::compact_shelf_width_for_depth(1);
    int depth2 = OverlayRowDelegate::compact_shelf_width_for_depth(2);
    int max_depth = OverlayRowDelegate::compact_shelf_width_for_depth(MAX_VISUAL_TREE_DEPTH);
    int over_max = OverlayRowDelegate::compact_shelf_width_for_depth(MAX_VISUAL_TREE_DEPTH + 4);

    EXPECT(depth0 > LEFT_NUMBER_GUTTER_PX + 24);
    EXPECT_EQ(depth1 - depth0, TREE_INDENT_PX);
    EXPECT_EQ(depth2 - depth1, TREE_INDENT_PX);
    EXPECT_EQ(over_max, max_depth);
    EXPECT_EQ(OverlayRowDelegate::compact_shelf_width_for_depth(-2), depth0);

    // Clicking the Shelf header collapse button triggers on_collapse_clicked in both expanded and compact states.
    PaneHeaderWidget header(QStringLiteral("Shelf"), LEFT_NUMBER_GUTTER_PX);
    header.resize(260, 28);
    header.set_action(QStringLiteral("Folder"), QStringLiteral("New folder"));
    header.set_collapse_toggle(true, false);

    int toggle_clicks = 0;
    header.on_collapse_clicked = [&] { ++toggle_clicks; };

    // Expanded state: collapse button sits at the right edge of the header.
    QPointF expanded_btn(header.width() - 14.0, header.height() / 2.0);
    QMouseEvent expanded_press(QEvent::MouseButtonPress, expanded_btn, expanded_btn, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&header, &expanded_press);
    EXPECT_EQ(toggle_clicks, 1);

    // Compact state: collapse/expand button sits centered over the compact icon column.
    header.resize(depth0, 28);
    header.set_collapse_toggle(true, true);
    QPointF compact_btn(LEFT_NUMBER_GUTTER_PX + 20.0, header.height() / 2.0);
    QMouseEvent compact_press(QEvent::MouseButtonPress, compact_btn, compact_btn, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&header, &compact_press);
    EXPECT_EQ(toggle_clicks, 2);
}

TEST_CASE(keymap_supports_rebinding_conflict_checks_reset_and_persistence)
{
    using Ladybird::BlujayCommand;
    using Ladybird::BlujayKeyStroke;

    QTemporaryDir temp_dir;
    VERIFY(temp_dir.isValid());
    auto keymap_path = ByteString(temp_dir.filePath("BlujayKeymap.json").toUtf8().constData());

    // Start from a clean persisted file and restore clean state on exit.
    Ladybird::load_blujay_keymap(keymap_path);
    EXPECT(!Ladybird::has_custom_blujay_bindings());

    // Rebindable IDs round-trip; fixed structural commands have no rebindable ID.
    EXPECT(Ladybird::blujay_command_id(BlujayCommand::CloseTab) == "close_tab"sv);
    EXPECT(Ladybird::blujay_command_from_id("close_tab"sv) == BlujayCommand::CloseTab);
    EXPECT(!Ladybird::blujay_command_id(BlujayCommand::Close).has_value());
    EXPECT(!Ladybird::blujay_command_id(BlujayCommand::Activate).has_value());

    // DOM event parsing handles letters, Shift, Alt+code fallback, special keys, and rejects Ctrl/Meta.
    auto dom_q = Ladybird::blujay_key_stroke_from_dom_event("q"sv, "KeyQ"sv, false, false, false, false);
    VERIFY(dom_q.stroke.has_value());
    EXPECT(*dom_q.stroke == (BlujayKeyStroke { Qt::Key_Q, Qt::NoModifier }));

    auto dom_shift_z = Ladybird::blujay_key_stroke_from_dom_event("Z"sv, "KeyZ"sv, true, false, false, false);
    VERIFY(dom_shift_z.stroke.has_value());
    EXPECT(*dom_shift_z.stroke == (BlujayKeyStroke { Qt::Key_Z, Qt::ShiftModifier }));

    auto dom_alt_k = Ladybird::blujay_key_stroke_from_dom_event("˚"sv, "KeyK"sv, false, true, false, false);
    VERIFY(dom_alt_k.stroke.has_value());
    EXPECT(*dom_alt_k.stroke == (BlujayKeyStroke { Qt::Key_K, Qt::AltModifier }));

    auto dom_ctrl_q = Ladybird::blujay_key_stroke_from_dom_event("q"sv, "KeyQ"sv, false, false, true, false);
    EXPECT(!dom_ctrl_q.stroke.has_value());
    EXPECT(!dom_ctrl_q.error.is_empty());

    // Bare modifier keys are ignored silently.
    auto dom_bare_shift = Ladybird::blujay_key_stroke_from_dom_event("Shift"sv, "ShiftLeft"sv, true, false, false, false);
    EXPECT(!dom_bare_shift.stroke.has_value());
    EXPECT(dom_bare_shift.error.is_empty());

    // Reserved keys cannot be bound.
    EXPECT(!Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_Escape, Qt::NoModifier }).ok);
    EXPECT(!Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_Return, Qt::NoModifier }).ok);
    EXPECT(!Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_Tab, Qt::NoModifier }).ok);
    EXPECT(!Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_1, Qt::NoModifier }).ok);
    EXPECT(!Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_Plus, Qt::NoModifier }).ok);

    // Rebind CloseTab from W to Q, and Undo from U to Shift+Z.
    auto rebind_close = Ladybird::set_blujay_command_binding("close_tab"sv, *dom_q.stroke);
    EXPECT(rebind_close.ok);
    auto rebind_undo = Ladybird::set_blujay_command_binding("undo"sv, *dom_shift_z.stroke);
    EXPECT(rebind_undo.ok);
    EXPECT(Ladybird::has_custom_blujay_bindings());

    // Active table now responds to Q and Shift+Z, and no longer responds to W or U.
    EXPECT(!Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier)).has_value());
    auto q_binding = Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Q, Qt::NoModifier));
    VERIFY(q_binding.has_value());
    EXPECT_EQ(q_binding->command, BlujayCommand::CloseTab);

    EXPECT(!Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_U, Qt::NoModifier)).has_value());
    EXPECT(!Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Z, Qt::NoModifier)).has_value());
    auto shift_z_binding = Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Z, Qt::ShiftModifier));
    VERIFY(shift_z_binding.has_value());
    EXPECT_EQ(shift_z_binding->command, BlujayCommand::Undo);

    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::CloseTab), "Q"_string);
    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::Undo), "Shift+Z"_string);

    // Conflicts against active bindings are rejected; freed keys (like W) can be assigned elsewhere.
    auto conflict = Ladybird::set_blujay_command_binding("undo"sv, { Qt::Key_Q, Qt::NoModifier });
    EXPECT(!conflict.ok);
    EXPECT(conflict.error.bytes_as_string_view().contains("Close"sv));

    // about:shortcuts JSON reflects custom bindings, defaultKeys, and live starter hero tiles.
    auto json = Ladybird::blujay_shortcuts_as_json();
    auto const& root = json.as_object();
    EXPECT(root.get_bool("hasCustomBindings"sv).value_or(false));
    auto const& starters = root.get_array("starters"sv)->values();
    EXPECT_EQ(starters.size(), 3u);
    auto const& close_starter = starters[1].as_object();
    EXPECT_EQ(close_starter.get_array("keys"sv)->values()[0].as_array().values()[0].as_string(), "Q"_string);
    EXPECT_EQ(close_starter.get_string("detail"sv).value_or({}), "Shift+Z brings it back."_string);

    // Persistence round-trip restores custom bindings from disk.
    Ladybird::load_blujay_keymap(keymap_path);
    EXPECT(Ladybird::has_custom_blujay_bindings());
    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::CloseTab), "Q"_string);
    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::Undo), "Shift+Z"_string);

    // Rebinding back to a command's own default primary key clears its override cleanly.
    auto restore_close_by_rebind = Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_W, Qt::NoModifier });
    EXPECT(restore_close_by_rebind.ok);
    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::CloseTab), "W"_string);

    // Resetting all restores everything (including multi-key defaults like NewTabAddress T and /).
    EXPECT(Ladybird::set_blujay_command_binding("new_tab"sv, { Qt::Key_O, Qt::NoModifier }).ok);
    EXPECT(!Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier)).has_value());
    Ladybird::reset_all_blujay_command_bindings();
    EXPECT(!Ladybird::has_custom_blujay_bindings());
    EXPECT_EQ(Ladybird::blujay_key_label_for(BlujayCommand::NewTabAddress), "T"_string);
    auto slash_restored = Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier));
    VERIFY(slash_restored.has_value());
    EXPECT_EQ(slash_restored->command, BlujayCommand::NewTabAddress);

    // Detach persistence path so subsequent tests don't touch temp_dir.
    Ladybird::load_blujay_keymap({});
}

TEST_CASE(command_mode_key_resolution_handles_exceptions_navigation_and_rebinds)
{
    using Ladybird::BlujayCommand;
    using Ladybird::BlujayCommandModeAction;
    using Ladybird::BlujayGlobalAction;

    // Ctrl+K / Cmd+K globally toggles Command Mode, and K toggles it in the overlay command table.
    EXPECT(Ladybird::blujay_global_action_for(QKeyEvent(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier)) == BlujayGlobalAction::ToggleCommandMode);
    auto k_binding = Ladybird::blujay_binding_for(QKeyEvent(QEvent::KeyPress, Qt::Key_K, Qt::NoModifier));
    VERIFY(k_binding.has_value());
    EXPECT_EQ(k_binding->command, BlujayCommand::ToggleCommandMode);

    // Up, Down, PageUp, PageDown, Space, Enter, Tab, Esc pass through to the page.
    for (int key : { Qt::Key_Up, Qt::Key_Down, Qt::Key_PageUp, Qt::Key_PageDown, Qt::Key_Space, Qt::Key_Return, Qt::Key_Tab, Qt::Key_Escape, Qt::Key_Backspace }) {
        auto res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, key, Qt::NoModifier));
        EXPECT_EQ(res.action, BlujayCommandModeAction::PassThrough);
    }

    // Left and Right act as page history back / forward rather than folder navigation.
    EXPECT_EQ(Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier)).action, BlujayCommandModeAction::HistoryBack);
    EXPECT_EQ(Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier)).action, BlujayCommandModeAction::HistoryForward);

    // Standard single-key overlay commands execute directly in Command Mode (including Shelf 1-9 and K to exit).
    {
        auto w_res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier));
        EXPECT_EQ(w_res.action, BlujayCommandModeAction::ExecuteBinding);
        VERIFY(w_res.binding.has_value());
        EXPECT_EQ(w_res.binding->command, BlujayCommand::CloseTab);

        auto t_res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_T, Qt::NoModifier));
        EXPECT_EQ(t_res.action, BlujayCommandModeAction::ExecuteBinding);
        VERIFY(t_res.binding.has_value());
        EXPECT_EQ(t_res.binding->command, BlujayCommand::NewTabAddress);

        auto shelf1_res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_1, Qt::NoModifier));
        EXPECT_EQ(shelf1_res.action, BlujayCommandModeAction::ExecuteBinding);
        VERIFY(shelf1_res.binding.has_value());
        EXPECT_EQ(shelf1_res.binding->command, BlujayCommand::GoToShelfItem);
        EXPECT_EQ(shelf1_res.binding->argument, 1);

        auto k_res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_K, Qt::NoModifier));
        EXPECT_EQ(k_res.action, BlujayCommandModeAction::ExecuteBinding);
        VERIFY(k_res.binding.has_value());
        EXPECT_EQ(k_res.binding->command, BlujayCommand::ToggleCommandMode);
    }

    // Explicit Ctrl combos (e.g. Ctrl+C copy page text) and unbound keys pass through.
    EXPECT_EQ(Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier)).action, BlujayCommandModeAction::PassThrough);
    EXPECT_EQ(Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier)).action, BlujayCommandModeAction::PassThrough);

    // Rebinding a command in BlujayKeymap automatically updates Command Mode resolution.
    Ladybird::load_blujay_keymap({});
    EXPECT(Ladybird::set_blujay_command_binding("close_tab"sv, { Qt::Key_Q, Qt::NoModifier }).ok);
    EXPECT_EQ(Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier)).action, BlujayCommandModeAction::PassThrough);
    auto q_res = Ladybird::blujay_command_mode_resolution_for(QKeyEvent(QEvent::KeyPress, Qt::Key_Q, Qt::NoModifier));
    EXPECT_EQ(q_res.action, BlujayCommandModeAction::ExecuteBinding);
    VERIFY(q_res.binding.has_value());
    EXPECT_EQ(q_res.binding->command, BlujayCommand::CloseTab);
    Ladybird::reset_all_blujay_command_bindings();
}

TEST_CASE(favicons_that_blend_into_the_background_need_contrast)
{
    QColor const dark_background(0, 16, 32);
    QColor const light_background(250, 248, 240);

    QImage black_logo(32, 32, QImage::Format_ARGB32);
    black_logo.fill(Qt::transparent);
    for (int y = 8; y < 24; ++y) {
        for (int x = 8; x < 24; ++x)
            black_logo.setPixelColor(x, y, QColor(12, 12, 12));
    }
    EXPECT(Ladybird::blujay_icon_needs_contrast(black_logo, dark_background));
    EXPECT(!Ladybird::blujay_icon_needs_contrast(black_logo, light_background));

    // A white mark on a black square is recognizable on a dark theme as it is.
    QImage white_on_black(32, 32, QImage::Format_ARGB32);
    white_on_black.fill(Qt::black);
    for (int y = 8; y < 24; ++y) {
        for (int x = 12; x < 20; ++x)
            white_on_black.setPixelColor(x, y, Qt::white);
    }
    EXPECT(!Ladybird::blujay_icon_needs_contrast(white_on_black, dark_background));

    QImage white_logo(32, 32, QImage::Format_ARGB32);
    white_logo.fill(Qt::white);
    EXPECT(Ladybird::blujay_icon_needs_contrast(white_logo, light_background));

    EXPECT(!Ladybird::blujay_icon_needs_contrast(QImage {}, dark_background));
}

TEST_CASE(desk_ages_follow_calendar_days)
{
    using DeskAge = BlujayOverlay::DeskAge;
    QDate const today(2026, 12, 26);
    auto age_at = [&](QDate date, QTime time) {
        return BlujayOverlay::desk_age_for(UnixDateTime::from_seconds_since_epoch(QDateTime(date, time).toSecsSinceEpoch()), today);
    };

    EXPECT_EQ(age_at(today, QTime(0, 1)), DeskAge::Today);
    // Late last night is yesterday, even if it was only minutes ago.
    EXPECT_EQ(age_at(today.addDays(-1), QTime(23, 59)), DeskAge::Yesterday);
    EXPECT_EQ(age_at(today.addDays(-2), QTime(12, 0)), DeskAge::PastWeek);
    EXPECT_EQ(age_at(today.addDays(-6), QTime(12, 0)), DeskAge::PastWeek);
    EXPECT_EQ(age_at(today.addDays(-7), QTime(12, 0)), DeskAge::PastMonth);
    EXPECT_EQ(age_at(today.addDays(-30), QTime(12, 0)), DeskAge::Earlier);
    // A clock that was set back must not push tabs into the past.
    EXPECT_EQ(age_at(today.addDays(1), QTime(12, 0)), DeskAge::Today);
    EXPECT_EQ(BlujayOverlay::desk_age_for({}, today), DeskAge::Earlier);
}

TEST_CASE(dropping_on_a_divider_goes_next_to_the_row_above_it)
{
    using Kind = Ladybird::BlujayOverlayRowKind;
    Ladybird::BlujayOverlayList list(Ladybird::BlujayOverlayPane::Desk);
    list.setItemDelegate(new Ladybird::OverlayRowDelegate(Ladybird::DESK_LEFT_GUTTER_PX, &list));
    list.set_drag_drop_enabled(true);
    list.resize(400, 400);

    auto add_tab = [&](QString const& title) {
        auto* item = new QListWidgetItem(title, &list);
        item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(Kind::OpenTab));
        return item;
    };
    auto* above = add_tab("Above");
    auto* divider = new QListWidgetItem("Yesterday", &list);
    divider->setFlags(Qt::NoItemFlags);
    divider->setData(Ladybird::ROW_IS_HEADER_ROLE, true);
    add_tab("Below");
    list.show();
    QCoreApplication::processEvents();

    QListWidgetItem* dropped_on = nullptr;
    Optional<Ladybird::BlujayOverlayDropPlacement> placement;
    list.on_desk_drop = [&](quintptr, QListWidgetItem* target, Ladybird::BlujayOverlayDropPlacement zone) {
        dropped_on = target;
        placement = zone;
    };

    QMimeData mime;
    mime.setData("application/x-blujay-desk-tab", "1");
    // Qt only delivers a drop to a widget that accepted the drag when it entered.
    auto position = list.visualItemRect(divider).center();
    QDragEnterEvent enter(DragEnterPosition { position }, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(list.viewport(), &enter);
    QDropEvent drop(position, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(list.viewport(), &drop);

    EXPECT_EQ(dropped_on, above);
    EXPECT(placement == Ladybird::BlujayOverlayDropPlacement::Below);
}

TEST_CASE(dropping_just_below_an_expanded_folder_or_parent_targets_above_its_first_child)
{
    using Kind = Ladybird::BlujayOverlayRowKind;
    using Placement = Ladybird::BlujayOverlayDropPlacement;

    struct DropResult {
        QListWidgetItem* target { nullptr };
        Optional<Placement> zone {};
    };

    auto send_desk_drop = [](Ladybird::BlujayOverlayList& list, QPoint pos) {
        DropResult result;
        list.on_desk_drop = [&](quintptr, QListWidgetItem* target, Placement zone) {
            result.target = target;
            result.zone = zone;
        };

        QMimeData mime;
        mime.setData("application/x-blujay-desk-tab", "1");
        QDragEnterEvent enter(DragEnterPosition { pos }, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list.viewport(), &enter);
        QDropEvent drop(pos, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(list.viewport(), &drop);
        return result;
    };

    // Desk: expanded folder, expanded parent tab, and collapsed folder.
    {
        Ladybird::BlujayOverlayList list(Ladybird::BlujayOverlayPane::Desk);
        list.setItemDelegate(new Ladybird::OverlayRowDelegate(Ladybird::DESK_LEFT_GUTTER_PX, &list));
        list.set_drag_drop_enabled(true);
        list.resize(400, 500);

        auto add_row = [&](QString const& title, Kind kind, int depth, bool collapsed = false) {
            auto* item = new QListWidgetItem(title, &list);
            item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(kind));
            item->setData(Ladybird::ROW_DEPTH_ROLE, depth);
            item->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, collapsed);
            return item;
        };

        auto* expanded_folder = add_row("Work", Kind::DeskFolder, 0, false);
        auto* first_child = add_row("Docs", Kind::OpenTab, 1, false);
        auto* nested_child = add_row("Spec", Kind::OpenTab, 2, false);
        auto* collapsed_folder = add_row("Later", Kind::DeskFolder, 0, true);
        add_row("Loose", Kind::OpenTab, 0, false);
        list.show();
        QCoreApplication::processEvents();

        auto folder_rect = list.visualItemRect(expanded_folder);
        auto top_pos = QPoint(folder_rect.center().x(), folder_rect.top() + 2);
        auto mid_pos = folder_rect.center();
        auto bottom_pos = QPoint(folder_rect.center().x(), folder_rect.bottom() - 2);

        auto [top_target, top_zone] = send_desk_drop(list, top_pos);
        EXPECT_EQ(top_target, expanded_folder);
        EXPECT(top_zone == Placement::Above);

        auto [mid_target, mid_zone] = send_desk_drop(list, mid_pos);
        EXPECT_EQ(mid_target, expanded_folder);
        EXPECT(mid_zone == Placement::Onto);

        // Just below the expanded folder (above its first child) drops inside the folder, not outside it.
        auto [bottom_target, bottom_zone] = send_desk_drop(list, bottom_pos);
        EXPECT_EQ(bottom_target, first_child);
        EXPECT(bottom_zone == Placement::Above);

        // Same for an expanded parent tab with visible children.
        auto parent_rect = list.visualItemRect(first_child);
        auto parent_bottom = QPoint(parent_rect.center().x(), parent_rect.bottom() - 2);
        auto [parent_bottom_target, parent_bottom_zone] = send_desk_drop(list, parent_bottom);
        EXPECT_EQ(parent_bottom_target, nested_child);
        EXPECT(parent_bottom_zone == Placement::Above);

        // A collapsed folder has no visible children below it, so its bottom zone still targets Below.
        auto collapsed_rect = list.visualItemRect(collapsed_folder);
        auto collapsed_bottom = QPoint(collapsed_rect.center().x(), collapsed_rect.bottom() - 2);
        auto [collapsed_target, collapsed_zone] = send_desk_drop(list, collapsed_bottom);
        EXPECT_EQ(collapsed_target, collapsed_folder);
        EXPECT(collapsed_zone == Placement::Below);
    }

    // Shelf: expanded non-empty folder vs empty expanded folder.
    {
        Ladybird::BlujayOverlayList list(Ladybird::BlujayOverlayPane::Shelf);
        list.setItemDelegate(new Ladybird::OverlayRowDelegate(Ladybird::LEFT_NUMBER_GUTTER_PX, &list));
        list.set_drag_drop_enabled(true);
        list.resize(400, 500);

        auto add_row = [&](QString const& title, Kind kind, int depth, bool collapsed = false) {
            auto* item = new QListWidgetItem(title, &list);
            item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(kind));
            item->setData(Ladybird::ROW_DEPTH_ROLE, depth);
            item->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, collapsed);
            return item;
        };

        auto* expanded_folder = add_row("Reading", Kind::ShelfFolder, 0, false);
        auto* first_bookmark = add_row("Article", Kind::Bookmark, 1, false);
        auto* empty_folder = add_row("Empty", Kind::ShelfFolder, 0, false);
        add_row("Standalone", Kind::Bookmark, 0, false);
        list.show();
        QCoreApplication::processEvents();

        auto folder_rect = list.visualItemRect(expanded_folder);
        auto [bottom_target, bottom_zone] = send_desk_drop(list, QPoint(folder_rect.center().x(), folder_rect.bottom() - 2));
        EXPECT_EQ(bottom_target, first_bookmark);
        EXPECT(bottom_zone == Placement::Above);

        auto empty_rect = list.visualItemRect(empty_folder);
        auto [empty_target, empty_zone] = send_desk_drop(list, QPoint(empty_rect.center().x(), empty_rect.bottom() - 2));
        EXPECT_EQ(empty_target, empty_folder);
        EXPECT(empty_zone == Placement::Below);
    }
}

TEST_CASE(vector_symbol_renderer_draws_arrows_and_icons_without_font_fallback)
{
    QFont font;
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    QFontMetrics metrics(font);

    for (auto const* symbol : { "←", "→", "↑", "↓", "↗", "↳", "↴", "↵", "⇄", "★", "♪", "●" }) {
        auto text = QString::fromUtf8(symbol);
        auto width = Ladybird::blujay_measure_vector_symbol_text(text, font, metrics);
        EXPECT(width > 0.0);

        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            Ladybird::blujay_draw_vector_symbol_text(painter, QRectF(0, 0, 32, 32), Qt::AlignCenter, text, font, metrics, QColor(255, 255, 255));
        }

        int lit_pixels = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) > 64)
                    ++lit_pixels;
            }
        }
        EXPECT(lit_pixels > 8);
    }
}

TEST_CASE(pane_header_scoped_folder_renders_cleanly_with_larger_title_and_hover_pencil)
{
    using Ladybird::DESK_LEFT_GUTTER_PX;
    using Ladybird::PaneHeaderWidget;

    PaneHeaderWidget header(QStringLiteral("Desk"), DESK_LEFT_GUTTER_PX);
    header.resize(480, header.height());
    header.set_active(true);
    header.set_scope_path({ { 1, QStringLiteral("Work") }, { 2, QStringLiteral("Design") } });
    header.set_action(QStringLiteral("Folder"), QStringLiteral("New folder"));

    auto edit_rect = header.scope_edit_rect();
    EXPECT(edit_rect.isValid());
    EXPECT(header.height() >= 38);

    QImage normal(header.size(), QImage::Format_ARGB32);
    normal.fill(Qt::transparent);
    header.render(&normal);

    // Hover over the scoped folder pill to reveal the vector rename pencil.
    QPointF hover_pos(edit_rect.left() + 12.0, header.height() / 2.0);
    QMouseEvent move_event(QEvent::MouseMove, hover_pos, hover_pos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&header, &move_event);

    QImage hovered(header.size(), QImage::Format_ARGB32);
    hovered.fill(Qt::transparent);
    header.render(&hovered);
    EXPECT(normal != hovered);
}

TEST_CASE(unloaded_duplicate_tabs_keep_most_recent_and_preserve_stateful_or_distinct_tabs)
{
    using Candidate = BlujayOverlay::DedupTabCandidate;

    auto tab_ptr = [](uintptr_t id) { return reinterpret_cast<void*>(id); };
    auto make_tab = [&](uintptr_t id, StringView url, bool is_loaded = false) {
        Candidate candidate;
        candidate.tab = tab_ptr(id);
        candidate.serialized_url = MUST(String::from_utf8(url));
        candidate.is_loaded = is_loaded;
        return candidate;
    };

    // 1. Multiple unloaded copies of the same URL keep the most recent and drop older ones.
    {
        auto release = "https://github.com/Arcolye/blujay/releases/tag/v0.1.0"sv;
        Vector<Candidate> tabs {
            make_tab(1, release, false),
            make_tab(2, release, false),
            make_tab(3, release, false),
        };
        auto removed = BlujayOverlay::find_unloaded_duplicate_tabs(tabs);
        EXPECT_EQ(removed.size(), 2u);
        EXPECT_EQ(removed[0], tab_ptr(2));
        EXPECT_EQ(removed[1], tab_ptr(3));
    }

    // 2. Loaded duplicates are never removed, while older unloaded duplicates behind a loaded tab are removed.
    {
        auto url = "https://example.com/page"sv;
        Vector<Candidate> tabs {
            make_tab(10, url, true),
            make_tab(11, url, true),
            make_tab(12, url, false),
        };
        auto removed = BlujayOverlay::find_unloaded_duplicate_tabs(tabs);
        EXPECT_EQ(removed.size(), 1u);
        EXPECT_EQ(removed[0], tab_ptr(12));
    }

    // 3. Unloaded most-recent + loaded older keeps both.
    {
        auto url = "https://example.com/page"sv;
        Vector<Candidate> tabs {
            make_tab(20, url, false),
            make_tab(21, url, true),
        };
        auto removed = BlujayOverlay::find_unloaded_duplicate_tabs(tabs);
        EXPECT(removed.is_empty());
    }

    // 4. Distinct fragments, blank tabs, sessions, and Desk folders do not collide; same-folder duplicates do.
    {
        auto url = "https://example.com/docs"sv;
        auto url_frag_a = "https://example.com/docs#a"sv;
        auto url_frag_b = "https://example.com/docs#b"sv;

        auto iso_a = make_tab(30, url, false);
        iso_a.session_key = "iso-work"_string;
        auto iso_b = make_tab(31, url, false);
        iso_b.session_key = "iso-personal"_string;
        auto priv = make_tab(32, url, false);
        priv.is_private = WebView::IsPrivate::Yes;

        auto folder1_new = make_tab(33, url, false);
        folder1_new.folder_id = 1;
        auto folder1_old = make_tab(34, url, false);
        folder1_old.folder_id = 1;
        auto folder2 = make_tab(35, url, false);
        folder2.folder_id = 2;

        auto blank1 = make_tab(36, "about:blank"sv, false);
        blank1.is_blank = true;
        auto blank2 = make_tab(37, "about:blank"sv, false);
        blank2.is_blank = true;

        Vector<Candidate> tabs {
            make_tab(29, url, false),
            make_tab(28, url_frag_a, false),
            make_tab(27, url_frag_b, false),
            iso_a,
            iso_b,
            priv,
            folder1_new,
            folder1_old,
            folder2,
            blank1,
            blank2,
        };
        auto removed = BlujayOverlay::find_unloaded_duplicate_tabs(tabs);
        EXPECT_EQ(removed.size(), 1u);
        EXPECT_EQ(removed[0], tab_ptr(34));
    }

    // 5. Older unloaded duplicates with children, custom titles, pending first load, pinned, active, or being edited are preserved.
    {
        auto url = "https://example.com/protected"sv;
        auto with_children = make_tab(41, url, false);
        with_children.has_children = true;
        auto renamed = make_tab(42, url, false);
        renamed.has_custom_title = true;
        auto pending_load = make_tab(43, url, false);
        pending_load.is_pending_first_load = true;
        auto pinned = make_tab(44, url, false);
        pinned.is_pinned = true;
        auto active = make_tab(45, url, false);
        active.is_current_in_window = true;
        auto editing = make_tab(46, url, false);
        editing.is_being_edited = true;
        auto plain_old = make_tab(47, url, false);

        Vector<Candidate> tabs {
            make_tab(40, url, true),
            with_children,
            renamed,
            pending_load,
            pinned,
            active,
            editing,
            plain_old,
        };
        auto removed = BlujayOverlay::find_unloaded_duplicate_tabs(tabs);
        EXPECT_EQ(removed.size(), 1u);
        EXPECT_EQ(removed[0], tab_ptr(47));
    }
}

TEST_CASE(overlay_list_and_header_animations_render_and_stop_cleanly)
{
    using Ladybird::BlujayOverlayColors;
    using Ladybird::BlujayOverlayList;
    using Ladybird::BlujayOverlayPane;
    using Ladybird::BlujayOverlayRowKind;
    using Ladybird::DESK_LEFT_GUTTER_PX;
    using Ladybird::LEFT_NUMBER_GUTTER_PX;
    using Ladybird::OverlayRowDelegate;
    using Ladybird::PaneHeaderWidget;

    BlujayOverlayColors colors;
    colors.backdrop = QColor(24, 24, 30);
    colors.text = QColor(235, 235, 240);
    colors.muted_text = QColor(150, 150, 165);
    colors.accent = QColor(90, 155, 255);
    colors.selection = QColor(55, 95, 165);
    colors.selection_text = QColor(255, 255, 255);
    colors.hover = QColor(255, 255, 255, 24);
    colors.guide = QColor(140, 140, 160);
    colors.is_dark = true;

    // 1. Folder expand/collapse animation captures subtree, survives width-only resize, paints mid-flight, and stops cleanly.
    BlujayOverlayList shelf(BlujayOverlayPane::Shelf);
    auto* delegate = new OverlayRowDelegate(LEFT_NUMBER_GUTTER_PX, &shelf);
    delegate->set_colors(colors);
    shelf.setItemDelegate(delegate);
    shelf.set_colors(colors);
    shelf.resize(320, 260);
    shelf.show();

    auto add_row = [&](QString const& title, BlujayOverlayRowKind kind, int depth, bool collapsed = false) {
        auto* item = new QListWidgetItem(title, &shelf);
        item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(kind));
        item->setData(Ladybird::ROW_TITLE_ROLE, title);
        item->setData(Ladybird::ROW_DEPTH_ROLE, depth);
        item->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, collapsed);
        return item;
    };

    add_row(QStringLiteral("Work"), BlujayOverlayRowKind::ShelfFolder, 0, false);
    add_row(QStringLiteral("Docs"), BlujayOverlayRowKind::Bookmark, 1);
    add_row(QStringLiteral("Issues"), BlujayOverlayRowKind::Bookmark, 1);
    add_row(QStringLiteral("News"), BlujayOverlayRowKind::Bookmark, 0);
    shelf.setCurrentRow(0);
    shelf.doItemsLayout();

    // Capture subtree before collapse and verify non-empty snapshot.
    auto collapse_snapshot = shelf.capture_subtree_for_collapse(0);
    EXPECT(collapse_snapshot.valid);
    EXPECT(collapse_snapshot.span > 0);
    EXPECT(!collapse_snapshot.children_pixmap.isNull());

    // Remove children as a collapse rebuild would, then run collapse animation and paint mid-flight.
    delete shelf.takeItem(2);
    delete shelf.takeItem(1);
    shelf.item(0)->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, true);
    shelf.doItemsLayout();

    shelf.animate_collapse(0, AK::move(collapse_snapshot));
    EXPECT(shelf.is_animating());

    // Width-only resize (e.g. compact Shelf width animation) does not abort an active expand/collapse animation.
    shelf.resize(280, 260);
    EXPECT(shelf.is_animating());

    // Painting mid-flight works without error, and height resize stops the animation cleanly.
    QPixmap frame(shelf.size());
    frame.fill(Qt::transparent);
    shelf.render(&frame);
    shelf.resize(280, 220);
    EXPECT(!shelf.is_animating());

    // Re-add children and test expand animation + compact progress rendering.
    shelf.item(0)->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, false);
    auto* child1 = new QListWidgetItem(QStringLiteral("Docs"));
    child1->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::Bookmark));
    child1->setData(Ladybird::ROW_TITLE_ROLE, QStringLiteral("Docs"));
    child1->setData(Ladybird::ROW_DEPTH_ROLE, 1);
    shelf.insertItem(1, child1);
    shelf.doItemsLayout();

    delegate->set_compact_progress(0.5);
    shelf.animate_expand(0);
    EXPECT(shelf.is_animating());
    shelf.render(&frame);
    shelf.stop_animations();
    EXPECT(!shelf.is_animating());

    // 2. Step-in / step-out horizontal transition on Desk list and Desk header.
    BlujayOverlayList desk(BlujayOverlayPane::Desk);
    auto* desk_delegate = new OverlayRowDelegate(DESK_LEFT_GUTTER_PX, &desk);
    desk_delegate->set_colors(colors);
    desk.setItemDelegate(desk_delegate);
    desk.set_colors(colors);
    desk.resize(400, 260);
    desk.show();
    auto* tab_item = new QListWidgetItem(QStringLiteral("Example"), &desk);
    tab_item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::OpenTab));
    tab_item->setData(Ladybird::ROW_TITLE_ROLE, QStringLiteral("Example"));
    desk.doItemsLayout();

    auto outgoing_list = desk.capture_viewport_snapshot();
    EXPECT(!outgoing_list.isNull());
    desk.animate_horizontal_transition(1, AK::move(outgoing_list));
    EXPECT(desk.is_animating());
    QPixmap desk_frame(desk.size());
    desk_frame.fill(Qt::transparent);
    desk.render(&desk_frame);
    desk.stop_animations();
    EXPECT(!desk.is_animating());

    PaneHeaderWidget desk_header(QStringLiteral("Desk"), DESK_LEFT_GUTTER_PX);
    desk_header.set_colors(colors);
    desk_header.set_active(true);
    desk_header.resize(400, 40);
    desk_header.show();

    auto outgoing_header = desk_header.capture_title_snapshot();
    EXPECT(!outgoing_header.isNull());
    desk_header.set_scope_path({ { .folder_id = 1, .title = QStringLiteral("Research") } });
    desk_header.animate_title_transition(1, AK::move(outgoing_header));
    QPixmap header_frame(desk_header.size());
    header_frame.fill(Qt::transparent);
    desk_header.render(&header_frame);
    desk_header.stop_animations();

    // 3. Shelf header smoothly renders intermediate compact progress values.
    PaneHeaderWidget shelf_header(QStringLiteral("Shelf"), LEFT_NUMBER_GUTTER_PX);
    shelf_header.set_colors(colors);
    shelf_header.set_action(QStringLiteral("Folder"), QStringLiteral("New folder"));
    shelf_header.set_collapse_toggle(true, false);
    shelf_header.resize(200, 40);
    shelf_header.show();
    shelf_header.set_compact_progress(0.5);
    QPixmap shelf_header_frame(shelf_header.size());
    shelf_header_frame.fill(Qt::transparent);
    shelf_header.render(&shelf_header_frame);

    // 4. Row removal captures orphaned section headers, animates cleanly, and row insert + highlight pulse render cleanly.
    BlujayOverlayList remove_list(BlujayOverlayPane::Desk);
    auto* remove_delegate = new OverlayRowDelegate(DESK_LEFT_GUTTER_PX, &remove_list);
    remove_delegate->set_colors(colors);
    remove_list.setItemDelegate(remove_delegate);
    remove_list.set_colors(colors);
    remove_list.resize(360, 260);
    remove_list.show();

    auto* tab_today = new QListWidgetItem(QStringLiteral("Today Tab"), &remove_list);
    tab_today->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::OpenTab));
    tab_today->setData(Ladybird::ROW_TITLE_ROLE, QStringLiteral("Today Tab"));
    auto* header_yesterday = new QListWidgetItem(QStringLiteral("Yesterday"), &remove_list);
    header_yesterday->setFlags(Qt::NoItemFlags);
    header_yesterday->setData(Ladybird::ROW_IS_HEADER_ROLE, true);
    auto* tab_yesterday = new QListWidgetItem(QStringLiteral("Old Tab"), &remove_list);
    tab_yesterday->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::OpenTab));
    tab_yesterday->setData(Ladybird::ROW_TITLE_ROLE, QStringLiteral("Old Tab"));
    remove_list.doItemsLayout();

    // Removing the sole tab under "Yesterday" captures the orphaned header at index 1 along with row 2.
    auto removal = remove_list.capture_rows_for_removal(2, 2);
    EXPECT(removal.valid);
    EXPECT_EQ(removal.first_row, 1);
    EXPECT(removal.span > 42);
    EXPECT(!removal.rows_pixmap.isNull());

    delete remove_list.takeItem(2);
    delete remove_list.takeItem(1);
    remove_list.doItemsLayout();

    remove_list.animate_rows_removed(AK::move(removal));
    EXPECT(remove_list.is_animating());
    QPixmap remove_frame(remove_list.size());
    remove_frame.fill(Qt::transparent);
    remove_list.render(&remove_frame);
    remove_list.stop_animations();
    EXPECT(!remove_list.is_animating());

    // Inserting a saved Shelf row starts both insert reveal and accent highlight pulse.
    auto* saved_item = new QListWidgetItem(QStringLiteral("Saved Bookmark"), &shelf);
    saved_item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::Bookmark));
    saved_item->setData(Ladybird::ROW_TITLE_ROLE, QStringLiteral("Saved Bookmark"));
    saved_item->setData(Ladybird::ROW_DEPTH_ROLE, 0);
    shelf.doItemsLayout();

    int saved_row = shelf.count() - 1;
    shelf.animate_rows_inserted(saved_row, saved_row, true);
    EXPECT(shelf.is_animating());
    EXPECT(shelf.is_pulsing());
    shelf.render(&frame);
    shelf.stop_animations();
    EXPECT(!shelf.is_animating());
    EXPECT(!shelf.is_pulsing());
}

TEST_CASE(folder_badges_use_mode_colors_independent_of_theme_accent)
{
    using Ladybird::BlujayOverlayColors;
    using Ladybird::BlujayOverlayList;
    using Ladybird::BlujayOverlayPane;
    using Ladybird::BlujayOverlayRowKind;
    using Ladybird::BlujayTabTree;
    using Ladybird::DESK_LEFT_GUTTER_PX;
    using Ladybird::OverlayRowDelegate;

    // Deliberately pick a vivid purple theme accent so any unintended accent leakage into Normal or Isolated
    // folder badges shows up immediately in the rendered pixels.
    BlujayOverlayColors colors;
    colors.backdrop = QColor(18, 18, 22);
    colors.text = QColor(240, 240, 240);
    colors.muted_text = QColor(168, 168, 168);
    colors.accent = QColor(160, 70, 255);
    colors.selection = QColor(80, 50, 140);
    colors.selection_text = QColor(255, 255, 255);
    colors.hover = QColor(255, 255, 255, 20);
    colors.guide = QColor(140, 140, 140);
    colors.is_dark = true;

    BlujayOverlayList desk(BlujayOverlayPane::Desk);
    auto* delegate = new OverlayRowDelegate(DESK_LEFT_GUTTER_PX, &desk);
    delegate->set_colors(colors);
    desk.setItemDelegate(delegate);
    desk.set_colors(colors);
    desk.resize(320, 180);

    auto add_folder = [&](QString const& title, BlujayTabTree::FolderMode mode) {
        auto* item = new QListWidgetItem(title, &desk);
        item->setData(Ladybird::ROW_KIND_ROLE, to_underlying(BlujayOverlayRowKind::DeskFolder));
        item->setData(Ladybird::ROW_TITLE_ROLE, title);
        item->setData(Ladybird::ROW_DEPTH_ROLE, 0);
        item->setData(Ladybird::ROW_IS_COLLAPSED_ROLE, true);
        item->setData(Ladybird::ROW_SESSION_MODE_ROLE, to_underlying(mode));
        return item;
    };

    add_folder(QStringLiteral("Normal"), BlujayTabTree::FolderMode::Default);
    add_folder(QStringLiteral("Isolated"), BlujayTabTree::FolderMode::Isolated);
    add_folder(QStringLiteral("Private"), BlujayTabTree::FolderMode::Private);
    desk.clearSelection();
    desk.setCurrentRow(-1);
    desk.doItemsLayout();

    QImage image(320, 140, QImage::Format_ARGB32_Premultiplied);
    image.fill(colors.backdrop);
    QPainter painter(&image);
    constexpr int row_height = 42;
    for (int row = 0; row < desk.count(); ++row) {
        QStyleOptionViewItem option;
        option.rect = QRect(0, row * row_height, 320, row_height);
        option.font = desk.font();
        option.state = QStyle::State_Enabled;
        delegate->paint(&painter, option, desk.model()->index(row, 0));
    }
    painter.end();

    // DeskFolder has a chevron gutter (16px), so its 24x24 badge sits at x = DESK_LEFT_GUTTER_PX + 10 + 16.
    // Sample both the badge background near its corner and the folder glyph near its center.
    auto sample_badge = [&](int row) -> QPair<QColor, QColor> {
        int badge_x = DESK_LEFT_GUTTER_PX + 26;
        int cy = row * row_height + row_height / 2;
        return { image.pixelColor(badge_x + 3, cy - 9), image.pixelColor(badge_x + 12, cy + 2) };
    };

    auto [normal_bg, normal_glyph] = sample_badge(0);
    auto [isolated_bg, isolated_glyph] = sample_badge(1);
    auto [private_bg, private_glyph] = sample_badge(2);

    // Normal folder uses warm retro-82 amber (#faa968): R > G > B on both badge background and glyph (no purple bleed).
    EXPECT(normal_bg.red() > normal_bg.blue() + 10);
    EXPECT(normal_glyph.red() > normal_glyph.green() + 10);
    EXPECT(normal_glyph.green() > normal_glyph.blue() + 10);

    // Isolated folder badge background and glyph are teal/cyan (G and B clearly above R, not purple).
    EXPECT(isolated_bg.green() > isolated_bg.red() + 10);
    EXPECT(isolated_bg.blue() > isolated_bg.red() + 10);
    EXPECT(isolated_glyph.green() > isolated_glyph.red() + 20);
    EXPECT(isolated_glyph.blue() > isolated_glyph.red() + 20);

    // Private folder badge background and glyph are violet/purple (B clearly above G, R above G).
    EXPECT(private_bg.blue() > private_bg.green() + 10);
    EXPECT(private_glyph.blue() > private_glyph.green() + 20);
    EXPECT(private_glyph.red() > private_glyph.green() + 5);
}
