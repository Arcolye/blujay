/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayHistoryTrail.h>

#include <QColor>
#include <QIcon>
#include <QImage>
#include <QPixmap>

using Ladybird::BlujayHistoryTrail;
using Ladybird::BlujayHistoryTrailNode;
using Ladybird::BlujayHistoryTrailNodeKind;
using Ladybird::BlujayHistoryTrailState;
using Ladybird::BlujayHistoryTrailTraversalAction;
using Ladybird::BlujayOverlayColors;

static BlujayOverlayColors sample_dark_colors()
{
    return {
        .backdrop = QColor(0x1a, 0x1b, 0x26),
        .field_background = QColor(0x24, 0x28, 0x3b),
        .field_border = QColor(0x41, 0x48, 0x68),
        .accent = QColor(0x7a, 0xa2, 0xf7),
        .selection = QColor(0x7a, 0xa2, 0xf7),
        .selection_text = QColor(0x1a, 0x1b, 0x26),
        .text = QColor(0xc0, 0xca, 0xf5),
        .muted_text = QColor(0x88, 0x92, 0xb8),
        .hover = QColor(0x29, 0x2e, 0x42),
        .guide = QColor(0x41, 0x48, 0x68),
        .is_dark = true,
    };
}

static QIcon solid_icon(QColor color)
{
    QPixmap pixmap(20, 20);
    pixmap.fill(color);
    return QIcon(pixmap);
}

TEST_CASE(history_trail_window_fits_short_trails_completely)
{
    auto single = BlujayHistoryTrail::compute_trail_window(1, 0, 9);
    EXPECT_EQ(single.start_index, 0u);
    EXPECT_EQ(single.end_index, 1u);
    EXPECT_EQ(single.hidden_left, 0u);
    EXPECT_EQ(single.hidden_right, 0u);

    auto five = BlujayHistoryTrail::compute_trail_window(5, 2, 9);
    EXPECT_EQ(five.start_index, 0u);
    EXPECT_EQ(five.end_index, 5u);
    EXPECT_EQ(five.hidden_left, 0u);
    EXPECT_EQ(five.hidden_right, 0u);
}

TEST_CASE(history_trail_window_centers_and_clamps_long_trails)
{
    // At the start of a 15-node trail with window size 7.
    auto at_start = BlujayHistoryTrail::compute_trail_window(15, 0, 7);
    EXPECT_EQ(at_start.start_index, 0u);
    EXPECT_EQ(at_start.end_index, 7u);
    EXPECT_EQ(at_start.hidden_left, 0u);
    EXPECT_EQ(at_start.hidden_right, 8u);

    // Near the middle (index 7): 3 on the left, 3 on the right inside the window.
    auto in_middle = BlujayHistoryTrail::compute_trail_window(15, 7, 7);
    EXPECT_EQ(in_middle.start_index, 4u);
    EXPECT_EQ(in_middle.end_index, 11u);
    EXPECT_EQ(in_middle.hidden_left, 4u);
    EXPECT_EQ(in_middle.hidden_right, 4u);

    // At the end of a 15-node trail.
    auto at_end = BlujayHistoryTrail::compute_trail_window(15, 14, 7);
    EXPECT_EQ(at_end.start_index, 8u);
    EXPECT_EQ(at_end.end_index, 15u);
    EXPECT_EQ(at_end.hidden_left, 8u);
    EXPECT_EQ(at_end.hidden_right, 0u);

    // Out-of-range index clamps safely.
    auto clamped = BlujayHistoryTrail::compute_trail_window(15, 99, 7);
    EXPECT_EQ(clamped.start_index, 8u);
    EXPECT_EQ(clamped.end_index, 15u);
    EXPECT_EQ(clamped.hidden_left, 8u);
    EXPECT_EQ(clamped.hidden_right, 0u);
}

TEST_CASE(history_trail_monogram_fallback)
{
    BlujayHistoryTrailNode host_node { .step = 0, .title = QStringLiteral("Welcome"), .url = {}, .host = QStringLiteral("github.com"), .favicon = {} };
    EXPECT(BlujayHistoryTrail::monogram_for_node(host_node) == QStringLiteral("G"));

    BlujayHistoryTrailNode title_only { .step = 0, .title = QStringLiteral("docs"), .url = {}, .host = {}, .favicon = {} };
    EXPECT(BlujayHistoryTrail::monogram_for_node(title_only) == QStringLiteral("D"));

    BlujayHistoryTrailNode empty_node {};
    EXPECT(BlujayHistoryTrail::monogram_for_node(empty_node) == QStringLiteral("•"));
}

TEST_CASE(history_trail_renders_valid_images_for_short_long_and_boundary_states)
{
    auto colors = sample_dark_colors();

    // Empty state produces a null image.
    BlujayHistoryTrailState empty_state;
    EXPECT(BlujayHistoryTrail::render_trail_image(empty_state, colors, 600, 1.0).isNull());

    // Normal 5-node trail in the middle, HiDPI 2x, mix of favicons and monogram fallbacks.
    BlujayHistoryTrailState mid_state;
    mid_state.current_index = 2;
    mid_state.last_direction = -1;
    mid_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 0, QStringLiteral("Search"), QStringLiteral("https://kagi.com"), QStringLiteral("kagi.com"), solid_icon(Qt::yellow) });
    mid_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 1, QStringLiteral("Hacker News"), QStringLiteral("https://news.ycombinator.com"), QStringLiteral("news.ycombinator.com"), solid_icon(QColor(0xff, 0x66, 0x00)) });
    mid_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 2, QStringLiteral("Ladybird Browser Repository"), QStringLiteral("https://github.com/LadybirdBrowser/ladybird"), QStringLiteral("github.com"), solid_icon(Qt::white) });
    mid_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 3, QStringLiteral("Documentation"), QStringLiteral("https://docs.example.com"), QStringLiteral("docs.example.com"), {} });
    mid_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 4, QStringLiteral("Release Notes"), QStringLiteral("https://blog.example.com"), QStringLiteral("blog.example.com"), solid_icon(Qt::cyan) });

    auto image = BlujayHistoryTrail::render_trail_image(mid_state, colors, 640, 2.0);
    EXPECT(!image.isNull());
    EXPECT_EQ(image.devicePixelRatio(), 2.0);
    EXPECT(image.deviceIndependentSize().width() >= 300);
    EXPECT(image.deviceIndependentSize().height() > 80);

    // Verify corners are transparent (shadow margin) while card center is opaque.
    EXPECT_EQ(qAlpha(image.pixel(0, 0)), 0);
    EXPECT(qAlpha(image.pixel(image.width() / 2, image.height() / 2)) > 200);

    // Native-card mode (used on macOS with Core Animation rounded corners and AppKitViewShadow) omits the shadow margin
    // and fills the full card surface opaquely.
    auto native_card_image = BlujayHistoryTrail::render_trail_image(mid_state, colors, 640, 2.0, false);
    EXPECT(!native_card_image.isNull());
    EXPECT_EQ(native_card_image.devicePixelRatio(), 2.0);
    EXPECT(native_card_image.deviceIndependentSize().width() < image.deviceIndependentSize().width());
    EXPECT(native_card_image.deviceIndependentSize().height() < image.deviceIndependentSize().height());
    EXPECT_EQ(qAlpha(native_card_image.pixel(0, 0)), 255);
    EXPECT_EQ(qAlpha(native_card_image.pixel(native_card_image.width() / 2, native_card_image.height() / 2)), 255);

    // Overflowed 18-node trail hitting the start boundary.
    BlujayHistoryTrailState long_state;
    long_state.current_index = 0;
    long_state.last_direction = -1;
    long_state.hit_boundary = true;
    for (int i = 0; i < 18; ++i) {
        long_state.nodes.append({
            .step = i,
            .title = QStringLiteral("Page %1").arg(i + 1),
            .url = QStringLiteral("https://site%1.example.com").arg(i + 1),
            .host = QStringLiteral("site%1.example.com").arg(i + 1),
            .favicon = (i % 2 == 0) ? solid_icon(Qt::blue) : QIcon {},
        });
    }

    auto long_image = BlujayHistoryTrail::render_trail_image(long_state, colors, 500, 1.0);
    EXPECT(!long_image.isNull());
    EXPECT(long_image.width() <= 500);
    EXPECT(qAlpha(long_image.pixel(long_image.width() / 2, long_image.height() / 2)) > 200);
}

TEST_CASE(history_trail_metadata_update_only_touches_matching_url_without_shifting_index)
{
    BlujayHistoryTrailState state;
    state.current_index = 0;
    state.last_direction = -1;
    state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 0, QStringLiteral("Page A"), QStringLiteral("https://a.example.com/"), QStringLiteral("a.example.com"), solid_icon(Qt::green) });
    state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 1, QStringLiteral("Page B"), QStringLiteral("https://b.example.com/"), QStringLiteral("b.example.com"), solid_icon(Qt::red) });

    // An update for Page B must not alter Page A or the active index.
    EXPECT(BlujayHistoryTrail::apply_metadata_update_to_state(state, QStringLiteral("https://b.example.com/"), QStringLiteral("Page B Updated"), {}));
    EXPECT_EQ(state.current_index, 0u);
    EXPECT(state.nodes[0].title == QStringLiteral("Page A"));
    EXPECT(state.nodes[1].title == QStringLiteral("Page B Updated"));

    // Updating Page A with the same title reports no redundant change, and a null favicon does not clear the existing icon.
    EXPECT(!BlujayHistoryTrail::apply_metadata_update_to_state(state, QStringLiteral("https://a.example.com/"), QStringLiteral("Page A"), QIcon {}));
    EXPECT(!state.nodes[0].favicon.isNull());
}

static BlujayHistoryTrailState sample_forked_trail_state()
{
    BlujayHistoryTrailState state;
    state.nodes.append({ BlujayHistoryTrailNodeKind::SourceTab, 0, QStringLiteral("Search"), QStringLiteral("https://kagi.com"), QStringLiteral("kagi.com"), solid_icon(Qt::yellow) });
    state.nodes.append({ BlujayHistoryTrailNodeKind::SourceTab, {}, QStringLiteral("Hacker News"), QStringLiteral("https://news.ycombinator.com"), QStringLiteral("news.ycombinator.com"), solid_icon(QColor(0xff, 0x66, 0x00)) });
    state.nodes.append({ BlujayHistoryTrailNodeKind::CloseTabGate, {}, QStringLiteral("Close tab?"), {}, QStringLiteral("Hacker News"), {} });
    state.current_tab_start_index = state.nodes.size();
    state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 10, QStringLiteral("Article"), QStringLiteral("https://article.example.com"), QStringLiteral("article.example.com"), solid_icon(Qt::white) });
    state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 11, QStringLiteral("Comments"), QStringLiteral("https://article.example.com/comments"), QStringLiteral("article.example.com"), solid_icon(Qt::cyan) });
    return state;
}

TEST_CASE(history_trail_forked_tab_gate_resistance_and_close_flow)
{
    // 1. Stepping back at the start of a forked tab lands on the CloseTabGate (one keypress of resistance).
    auto state = sample_forked_trail_state();
    BlujayHistoryTrail::apply_initial_position_for_traversal(state, 0, -1, true);
    EXPECT_EQ(state.current_index, 2u);
    EXPECT_EQ(state.nodes[state.current_index].kind, BlujayHistoryTrailNodeKind::CloseTabGate);
    EXPECT(!state.hit_boundary);

    // 2. A second back without a held modifier (mouse Back, swipe, or Back action) commits closing to the source tab.
    auto transient_outcome = BlujayHistoryTrail::apply_traversal_while_visible(state, -1, 0, true, false);
    EXPECT_EQ(transient_outcome.action, BlujayHistoryTrailTraversalAction::CloseToSource);
    EXPECT(!transient_outcome.source_step.has_value());
    EXPECT_EQ(state.current_index, 1u);
    EXPECT_EQ(state.nodes[state.current_index].kind, BlujayHistoryTrailNodeKind::SourceTab);

    // 3. With a modifier held, stepping past the gate selects the source tab node without immediately closing,
    //    allowing further scrubbing back into the source tab's earlier history or forward back into the child tab.
    auto held_state = sample_forked_trail_state();
    BlujayHistoryTrail::apply_initial_position_for_traversal(held_state, 0, -1, true);
    auto held_outcome = BlujayHistoryTrail::apply_traversal_while_visible(held_state, -1, 0, true, true);
    EXPECT_EQ(held_outcome.action, BlujayHistoryTrailTraversalAction::UpdateTrail);
    EXPECT_EQ(held_state.current_index, 1u);
    EXPECT_EQ(held_state.nodes[held_state.current_index].kind, BlujayHistoryTrailNodeKind::SourceTab);

    EXPECT(BlujayHistoryTrail::step_state_by_delta(held_state, -1));
    EXPECT_EQ(held_state.current_index, 0u);
    EXPECT(held_state.nodes[0].step.has_value());
    EXPECT_EQ(*held_state.nodes[0].step, 0);

    // Hitting the oldest node of the source tab clamps and marks hit_boundary.
    EXPECT(!BlujayHistoryTrail::step_state_by_delta(held_state, -1));
    EXPECT_EQ(held_state.current_index, 0u);
    EXPECT(held_state.hit_boundary);

    // Scrubbing back right returns cleanly across the gate into the child tab.
    EXPECT(BlujayHistoryTrail::step_state_by_delta(held_state, 1));
    EXPECT(BlujayHistoryTrail::step_state_by_delta(held_state, 1));
    EXPECT_EQ(held_state.nodes[held_state.current_index].kind, BlujayHistoryTrailNodeKind::CloseTabGate);
    EXPECT(BlujayHistoryTrail::step_state_by_delta(held_state, 1));
    EXPECT_EQ(held_state.current_index, 3u);
    EXPECT_EQ(held_state.nodes[held_state.current_index].kind, BlujayHistoryTrailNodeKind::CurrentTab);

    // 4. Stepping forward off the CloseTabGate returns onto the child tab without marking a boundary bump.
    auto forward_state = sample_forked_trail_state();
    BlujayHistoryTrail::apply_initial_position_for_traversal(forward_state, 0, -1, true);
    auto forward_outcome = BlujayHistoryTrail::apply_traversal_while_visible(forward_state, 1, 0, true, false);
    EXPECT_EQ(forward_outcome.action, BlujayHistoryTrailTraversalAction::UpdateTrail);
    EXPECT_EQ(forward_state.current_index, 3u);
    EXPECT(!forward_state.hit_boundary);
}

TEST_CASE(history_trail_renders_forked_source_and_close_gate_states)
{
    auto colors = sample_dark_colors();

    // Active on the CloseTabGate node.
    auto gate_state = sample_forked_trail_state();
    BlujayHistoryTrail::apply_initial_position_for_traversal(gate_state, 0, -1, true);
    auto gate_image = BlujayHistoryTrail::render_trail_image(gate_state, colors, 640, 2.0);
    EXPECT(!gate_image.isNull());
    EXPECT(qAlpha(gate_image.pixel(gate_image.width() / 2, gate_image.height() / 2)) > 200);

    // Active on a prepended SourceTab node.
    EXPECT(BlujayHistoryTrail::step_state_by_delta(gate_state, -1));
    auto source_image = BlujayHistoryTrail::render_trail_image(gate_state, colors, 640, 2.0);
    EXPECT(!source_image.isNull());
    EXPECT(qAlpha(source_image.pixel(source_image.width() / 2, source_image.height() / 2)) > 200);

    // Active inside the child tab while source history + gate are visible on the left.
    auto child_state = sample_forked_trail_state();
    BlujayHistoryTrail::apply_initial_position_for_traversal(child_state, 0, -1, false);
    EXPECT_EQ(child_state.current_index, 3u);
    auto child_image = BlujayHistoryTrail::render_trail_image(child_state, colors, 640, 2.0);
    EXPECT(!child_image.isNull());
    EXPECT(qAlpha(child_image.pixel(child_image.width() / 2, child_image.height() / 2)) > 200);
}

TEST_CASE(history_trail_nav_pill_geometry_preserves_exact_button_alignment)
{
    QRect back_rect(28, 14, 36, 36);
    QRect forward_rect(72, 14, 36, 36);
    QSize window_size(1280, 800);

    // With painted shadow margin (Linux/Windows): button rects map back to exact overlay coordinates.
    auto with_shadow = BlujayHistoryTrail::compute_nav_pill_geometry(back_rect, forward_rect, window_size, true);
    EXPECT(with_shadow.widget_rect.isValid());
    EXPECT_EQ(with_shadow.widget_rect.topLeft() + with_shadow.back_button_rect.topLeft(), back_rect.topLeft());
    EXPECT_EQ(with_shadow.back_button_rect.size(), back_rect.size());
    EXPECT_EQ(with_shadow.widget_rect.topLeft() + with_shadow.forward_button_rect.topLeft(), forward_rect.topLeft());
    EXPECT_EQ(with_shadow.forward_button_rect.size(), forward_rect.size());
    EXPECT(with_shadow.card_rect.contains(with_shadow.back_button_rect));
    EXPECT(with_shadow.card_rect.contains(with_shadow.forward_button_rect));
    EXPECT(with_shadow.widget_rect.width() > with_shadow.card_rect.width());

    // Without shadow margin (macOS native card + AppKitViewShadow): widget_rect matches card_rect directly.
    auto native_card = BlujayHistoryTrail::compute_nav_pill_geometry(back_rect, forward_rect, window_size, false);
    EXPECT_EQ(native_card.card_rect.topLeft(), QPoint(0, 0));
    EXPECT_EQ(native_card.card_rect.size(), native_card.widget_rect.size());
    EXPECT_EQ(native_card.widget_rect.topLeft() + native_card.back_button_rect.topLeft(), back_rect.topLeft());
    EXPECT_EQ(native_card.widget_rect.topLeft() + native_card.forward_button_rect.topLeft(), forward_rect.topLeft());

    // Clamps cleanly inside a narrow window if resized while visible.
    auto clamped = BlujayHistoryTrail::compute_nav_pill_geometry(QRect(400, 38, 36, 36), QRect(444, 38, 36, 36), QSize(300, 200), false);
    EXPECT(clamped.widget_rect.right() < 300);
    EXPECT(clamped.widget_rect.left() >= 0);
}

TEST_CASE(history_trail_nav_pill_button_state_tracks_boundaries_and_close_gate)
{
    // Empty state disables both buttons.
    BlujayHistoryTrailState empty_state;
    auto empty_buttons = BlujayHistoryTrail::nav_pill_button_state(empty_state);
    EXPECT(!empty_buttons.can_go_back);
    EXPECT(!empty_buttons.can_go_forward);
    EXPECT(!empty_buttons.back_is_close_gate);

    // Normal tab with 3 entries.
    BlujayHistoryTrailState normal_state;
    normal_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 0, QStringLiteral("A"), QStringLiteral("https://a.example"), QStringLiteral("a.example"), {} });
    normal_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 1, QStringLiteral("B"), QStringLiteral("https://b.example"), QStringLiteral("b.example"), {} });
    normal_state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, 2, QStringLiteral("C"), QStringLiteral("https://c.example"), QStringLiteral("c.example"), {} });

    normal_state.current_index = 1;
    auto middle = BlujayHistoryTrail::nav_pill_button_state(normal_state);
    EXPECT(middle.can_go_back);
    EXPECT(middle.can_go_forward);
    EXPECT(!middle.back_is_close_gate);

    normal_state.current_index = 0;
    auto at_start = BlujayHistoryTrail::nav_pill_button_state(normal_state);
    EXPECT(!at_start.can_go_back);
    EXPECT(at_start.can_go_forward);
    EXPECT(!at_start.back_is_close_gate);

    normal_state.current_index = 2;
    auto at_end = BlujayHistoryTrail::nav_pill_button_state(normal_state);
    EXPECT(at_end.can_go_back);
    EXPECT(!at_end.can_go_forward);
    EXPECT(!at_end.back_is_close_gate);

    // Forked tab: Back stays enabled on the first page of the child tab and flags closeGate on CloseTabGate.
    auto forked = sample_forked_trail_state();
    forked.current_index = 3; // First page of child tab ("Article")
    auto forked_first = BlujayHistoryTrail::nav_pill_button_state(forked);
    EXPECT(forked_first.can_go_back);
    EXPECT(forked_first.can_go_forward);
    EXPECT(!forked_first.back_is_close_gate);

    BlujayHistoryTrail::apply_initial_position_for_traversal(forked, 0, -1, true);
    auto on_gate = BlujayHistoryTrail::nav_pill_button_state(forked);
    EXPECT(on_gate.can_go_back);
    EXPECT(on_gate.can_go_forward);
    EXPECT(on_gate.back_is_close_gate);
    EXPECT(on_gate.close_gate_target == QStringLiteral("Hacker News"));
}

TEST_CASE(history_trail_nav_pill_never_auto_hides_while_hovered)
{
    // While the mouse hovers over the nav pill, no auto-hide timer runs (normal or CloseTabGate).
    EXPECT(!BlujayHistoryTrail::transient_hide_timeout_ms(true, true, false).has_value());
    EXPECT(!BlujayHistoryTrail::transient_hide_timeout_ms(true, true, true).has_value());

    // Once the mouse leaves the nav pill, a finite timeout starts (longer on CloseTabGate).
    auto leave_normal = BlujayHistoryTrail::transient_hide_timeout_ms(true, false, false);
    auto leave_gate = BlujayHistoryTrail::transient_hide_timeout_ms(true, false, true);
    EXPECT(leave_normal.has_value());
    EXPECT(leave_gate.has_value());
    EXPECT(*leave_normal > 0);
    EXPECT(*leave_gate > *leave_normal);

    // Without the nav pill (mouse side button / swipe), normal transient timeouts apply.
    auto plain_normal = BlujayHistoryTrail::transient_hide_timeout_ms(false, false, false);
    auto plain_gate = BlujayHistoryTrail::transient_hide_timeout_ms(false, false, true);
    EXPECT(plain_normal.has_value());
    EXPECT(plain_gate.has_value());
    EXPECT(*plain_gate > *plain_normal);
}

TEST_CASE(history_trail_preview_source_rect_preserves_aspect_and_anchors_top)
{
    // Matching aspect ratio uses the full image without cropping.
    auto exact = BlujayHistoryTrail::compute_preview_source_rect(QSize(320, 200), QSize(1280, 800));
    EXPECT_EQ(exact, QRect(0, 0, 320, 200));

    // Wider viewport than snapshot crops from the bottom while keeping top y=0 anchored.
    auto wider_target = BlujayHistoryTrail::compute_preview_source_rect(QSize(320, 200), QSize(1600, 500));
    EXPECT_EQ(wider_target.left(), 0);
    EXPECT_EQ(wider_target.top(), 0);
    EXPECT_EQ(wider_target.width(), 320);
    EXPECT_EQ(wider_target.height(), 100);

    // Narrower viewport than snapshot crops symmetrically left/right while keeping full height.
    auto narrower_target = BlujayHistoryTrail::compute_preview_source_rect(QSize(320, 200), QSize(400, 500));
    EXPECT_EQ(narrower_target.top(), 0);
    EXPECT_EQ(narrower_target.height(), 200);
    EXPECT_EQ(narrower_target.width(), 160);
    EXPECT_EQ(narrower_target.left(), 80);

    // Invalid image dimensions return an empty rect.
    EXPECT(!BlujayHistoryTrail::compute_preview_source_rect(QSize(0, 0), QSize(1280, 800)).isValid());
}

TEST_CASE(history_trail_preview_matches_url_rejects_stale_intermediate_pages)
{
    EXPECT(BlujayHistoryTrail::preview_matches_url(QStringLiteral("https://example.com/a"), QStringLiteral("https://example.com/a")));
    EXPECT(BlujayHistoryTrail::preview_matches_url(QStringLiteral("https://EXAMPLE.com"), QStringLiteral("https://example.com/")));
    EXPECT(!BlujayHistoryTrail::preview_matches_url(QStringLiteral("https://example.com/intermediate"), QStringLiteral("https://example.com/target")));
    EXPECT(!BlujayHistoryTrail::preview_matches_url(QStringLiteral("https://example.com/page#one"), QStringLiteral("https://example.com/page#two")));
    EXPECT(!BlujayHistoryTrail::preview_matches_url({}, QStringLiteral("https://example.com/target")));
}

TEST_CASE(history_trail_preview_dismiss_rejects_backup_and_stale_origin_frames)
{
    // Never clear before navigation commits or while the outgoing page's backup frame is displayed.
    EXPECT(!BlujayHistoryTrail::should_clear_awaiting_preview_on_frame(false, false, false, 42u, 43u));
    EXPECT(!BlujayHistoryTrail::should_clear_awaiting_preview_on_frame(true, true, true, 42u, 0u));

    // Cross-process navigation: a real front bitmap from a new page_id clears immediately after commit.
    EXPECT(BlujayHistoryTrail::should_clear_awaiting_preview_on_frame(true, false, false, 42u, 43u));

    // Same-process navigation: the frame may be the departing page's until the load finishes.
    EXPECT(!BlujayHistoryTrail::should_clear_awaiting_preview_on_frame(true, false, false, 42u, 42u));
    EXPECT(BlujayHistoryTrail::should_clear_awaiting_preview_on_frame(true, true, false, 42u, 42u));
}

TEST_CASE(history_trail_nav_pill_waits_only_for_steps_that_can_follow)
{
    BlujayHistoryTrailState state;
    for (int step = 0; step < 3; ++step)
        state.nodes.append({ BlujayHistoryTrailNodeKind::CurrentTab, step, QStringLiteral("Page"), QStringLiteral("https://example.com"), QStringLiteral("example.com"), {} });

    state.last_direction = -1;
    state.current_index = 1;
    EXPECT(BlujayHistoryTrail::nav_pill_commit_delay_ms(state, true) > 0);
    EXPECT_EQ(BlujayHistoryTrail::nav_pill_commit_delay_ms(state, false), 0);
    state.current_index = 0;
    EXPECT_EQ(BlujayHistoryTrail::nav_pill_commit_delay_ms(state, true), 0);

    state.last_direction = 1;
    EXPECT(BlujayHistoryTrail::nav_pill_commit_delay_ms(state, true) > 0);
    state.current_index = 2;
    EXPECT_EQ(BlujayHistoryTrail::nav_pill_commit_delay_ms(state, true), 0);

    // The page that a forked tab came from is a further step back.
    auto forked_state = sample_forked_trail_state();
    forked_state.last_direction = -1;
    forked_state.current_index = forked_state.current_tab_start_index;
    EXPECT(BlujayHistoryTrail::nav_pill_commit_delay_ms(forked_state, true) > 0);
}
