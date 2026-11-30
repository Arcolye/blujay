/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayOverlay.h>

#include <QColor>
#include <QImage>

using Ladybird::BlujayOverlay;

TEST_CASE(blur_preserves_solid_color_without_edge_darkening)
{
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(QColor(180, 120, 60));

    BlujayOverlay::blur_backdrop_image(image, 4);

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

    BlujayOverlay::blur_backdrop_image(image, 3);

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
    BlujayOverlay::blur_backdrop_image(one_pixel, 8);
    EXPECT_EQ(one_pixel.pixel(0, 0), qRgb(42, 84, 126));

    QImage tiny(3, 2, QImage::Format_RGB32);
    tiny.fill(QColor(200, 100, 50));
    tiny.setPixel(0, 0, qRgb(20, 40, 60));
    BlujayOverlay::blur_backdrop_image(tiny, 10);
    EXPECT_EQ(tiny.size(), QSize(3, 2));
    EXPECT(qRed(tiny.pixel(0, 0)) > 20 && qRed(tiny.pixel(0, 0)) < 200);
}
