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
using Ladybird::BlujayHistoryTrailState;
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
    mid_state.nodes.append({ 0, QStringLiteral("Search"), QStringLiteral("https://kagi.com"), QStringLiteral("kagi.com"), solid_icon(Qt::yellow) });
    mid_state.nodes.append({ 1, QStringLiteral("Hacker News"), QStringLiteral("https://news.ycombinator.com"), QStringLiteral("news.ycombinator.com"), solid_icon(QColor(0xff, 0x66, 0x00)) });
    mid_state.nodes.append({ 2, QStringLiteral("Ladybird Browser Repository"), QStringLiteral("https://github.com/LadybirdBrowser/ladybird"), QStringLiteral("github.com"), solid_icon(Qt::white) });
    mid_state.nodes.append({ 3, QStringLiteral("Documentation"), QStringLiteral("https://docs.example.com"), QStringLiteral("docs.example.com"), {} });
    mid_state.nodes.append({ 4, QStringLiteral("Release Notes"), QStringLiteral("https://blog.example.com"), QStringLiteral("blog.example.com"), solid_icon(Qt::cyan) });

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
    state.nodes.append({ 0, QStringLiteral("Page A"), QStringLiteral("https://a.example.com/"), QStringLiteral("a.example.com"), solid_icon(Qt::green) });
    state.nodes.append({ 1, QStringLiteral("Page B"), QStringLiteral("https://b.example.com/"), QStringLiteral("b.example.com"), solid_icon(Qt::red) });

    // An update for Page B must not alter Page A or the active index.
    EXPECT(BlujayHistoryTrail::apply_metadata_update_to_state(state, QStringLiteral("https://b.example.com/"), QStringLiteral("Page B Updated"), {}));
    EXPECT_EQ(state.current_index, 0u);
    EXPECT(state.nodes[0].title == QStringLiteral("Page A"));
    EXPECT(state.nodes[1].title == QStringLiteral("Page B Updated"));

    // Updating Page A with the same title reports no redundant change, and a null favicon does not clear the existing icon.
    EXPECT(!BlujayHistoryTrail::apply_metadata_update_to_state(state, QStringLiteral("https://a.example.com/"), QStringLiteral("Page A"), QIcon {}));
    EXPECT(!state.nodes[0].favicon.isNull());
}
