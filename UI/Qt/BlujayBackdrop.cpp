/*
 * Blujay: frosted backdrop blur behind the overlay (native NSVisualEffectView on macOS,
 * downscaled readback + box blur with Auto/Live/Still power awareness on other platforms).
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Vector.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayBackdrop.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QPainter>
#include <QTimer>
#include <QWidget>
#if defined(AK_OS_LINUX)
#    include <dirent.h>
#    include <fcntl.h>
#    include <unistd.h>
#elif defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#endif

namespace Ladybird {

static constexpr int BACKDROP_DOWNSCALE_DIVISOR = 4;
static constexpr int BACKDROP_MIN_DIMENSION = 32;
static constexpr int BACKDROP_MAX_DIMENSION = 480;
static constexpr qreal BACKDROP_LOGICAL_BLUR_SIGMA = 10.0;
static constexpr qreal OVERLAY_TINT_OPACITY = 0.9;
#if defined(AK_OS_MACOS)
// Layered over NSVisualEffectView's HUDWindow frosted glass tint (~40-48%) so the blurred page reads clearly through
// Blujay's own theme color with ~81-83% combined tint opacity.
static constexpr qreal MACOS_OVERLAY_TINT_OPACITY = 0.68;
#else
// Cap live backdrop refreshes at 20 Hz while the page animates; static pages do zero refreshes after opening.
static constexpr int BACKDROP_REFRESH_INTERVAL_MS = 50;
static constexpr int BACKDROP_STILL_RESIZE_DEBOUNCE_MS = 150;
#endif

#if defined(AK_OS_LINUX)
static Optional<StringView> read_sysfs_attribute(int dir_fd, char const* name, char (&buffer)[64])
{
    int fd = openat(dir_fd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return {};
    ssize_t n = read(fd, buffer, sizeof(buffer) - 1);
    ::close(fd);
    if (n <= 0)
        return {};
    return StringView { buffer, static_cast<size_t>(n) }.trim_whitespace();
}

static bool read_system_on_battery_power()
{
    int root_fd = open("/sys/class/power_supply", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root_fd < 0)
        return false;
    DIR* dir = fdopendir(root_fd);
    if (!dir) {
        ::close(root_fd);
        return false;
    }

    Vector<PowerSupplyReading, 8> supplies;
    while (auto* entry = readdir(dir)) {
        if (entry->d_name[0] == '.')
            continue;
        int supply_fd = openat(root_fd, entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (supply_fd < 0)
            continue;

        char scope_buf[64];
        auto scope = read_sysfs_attribute(supply_fd, "scope", scope_buf);
        if (scope == "Device"sv) {
            ::close(supply_fd);
            continue;
        }

        char type_buf[64];
        auto type = read_sysfs_attribute(supply_fd, "type", type_buf);
        if (!type.has_value()) {
            ::close(supply_fd);
            continue;
        }

        PowerSupplyReading reading;
        reading.type = MUST(String::from_utf8(*type));
        if (scope.has_value())
            reading.scope = MUST(String::from_utf8(*scope));

        if (*type == "Battery"sv) {
            char status_buf[64];
            if (auto status = read_sysfs_attribute(supply_fd, "status", status_buf); status.has_value())
                reading.status = MUST(String::from_utf8(*status));
        } else {
            char online_buf[64];
            if (auto online = read_sysfs_attribute(supply_fd, "online", online_buf); online.has_value()) {
                if (*online == "1"sv)
                    reading.online = true;
                else if (*online == "0"sv)
                    reading.online = false;
            }
        }
        ::close(supply_fd);
        supplies.append(AK::move(reading));
    }
    closedir(dir);
    return BlujayBackdrop::is_on_battery_power(supplies);
}
#elif defined(AK_OS_WINDOWS)
static bool read_system_on_battery_power()
{
    SYSTEM_POWER_STATUS status {};
    if (GetSystemPowerStatus(&status))
        return status.ACLineStatus == 0;
    return false;
}
#elif !defined(AK_OS_MACOS)
static bool read_system_on_battery_power()
{
    return false;
}
#endif

BlujayBackdrop::BlujayBackdrop(QWidget& overlay, QWidget& window)
    : m_overlay(overlay)
    , m_window(window)
{
#if !defined(AK_OS_MACOS)
    m_refresh_timer = new QTimer(&m_overlay);
    m_refresh_timer->setSingleShot(true);
    QObject::connect(m_refresh_timer, &QTimer::timeout, &m_overlay, [this] {
        if (!m_overlay.isVisible() || !m_window.isVisible() || m_window.isMinimized() || !m_frame_dirty)
            return;
        m_frame_dirty = false;
        refresh();
        m_overlay.update();
    });
#endif
}

BlujayBackdrop::~BlujayBackdrop()
{
    detach();
}

void BlujayBackdrop::blur_image(QImage& image, int radius)
{
    if (image.isNull() || radius <= 0 || image.width() <= 0 || image.height() <= 0)
        return;

    if (image.format() != QImage::Format_RGB32 && image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGB32);

    int const width = image.width();
    int const height = image.height();
    int const diameter = radius * 2 + 1;
    int const half = diameter / 2;

    QImage scratch(width, height, QImage::Format_RGB32);
    Vector<int> column_sum_r;
    Vector<int> column_sum_g;
    Vector<int> column_sum_b;
    column_sum_r.resize(width);
    column_sum_g.resize(width);
    column_sum_b.resize(width);

    auto run_horizontal = [&](QImage const& src, QImage& dst) {
        for (int y = 0; y < height; ++y) {
            auto const* in = reinterpret_cast<QRgb const*>(src.constScanLine(y));
            auto* out = reinterpret_cast<QRgb*>(dst.scanLine(y));
            auto first = in[0];
            int sum_r = qRed(first) * (radius + 1);
            int sum_g = qGreen(first) * (radius + 1);
            int sum_b = qBlue(first) * (radius + 1);
            for (int k = 1; k <= radius; ++k) {
                auto pixel = in[min(k, width - 1)];
                sum_r += qRed(pixel);
                sum_g += qGreen(pixel);
                sum_b += qBlue(pixel);
            }
            for (int x = 0; x < width; ++x) {
                out[x] = qRgb((sum_r + half) / diameter, (sum_g + half) / diameter, (sum_b + half) / diameter);
                auto entering = in[min(x + radius + 1, width - 1)];
                auto leaving = in[max(x - radius, 0)];
                sum_r += qRed(entering) - qRed(leaving);
                sum_g += qGreen(entering) - qGreen(leaving);
                sum_b += qBlue(entering) - qBlue(leaving);
            }
        }
    };

    auto run_vertical = [&](QImage const& src, QImage& dst) {
        auto const* first_row = reinterpret_cast<QRgb const*>(src.constScanLine(0));
        for (int x = 0; x < width; ++x) {
            column_sum_r[x] = qRed(first_row[x]) * (radius + 1);
            column_sum_g[x] = qGreen(first_row[x]) * (radius + 1);
            column_sum_b[x] = qBlue(first_row[x]) * (radius + 1);
        }
        for (int k = 1; k <= radius; ++k) {
            auto const* row = reinterpret_cast<QRgb const*>(src.constScanLine(min(k, height - 1)));
            for (int x = 0; x < width; ++x) {
                column_sum_r[x] += qRed(row[x]);
                column_sum_g[x] += qGreen(row[x]);
                column_sum_b[x] += qBlue(row[x]);
            }
        }
        for (int y = 0; y < height; ++y) {
            auto* out = reinterpret_cast<QRgb*>(dst.scanLine(y));
            auto const* entering_row = reinterpret_cast<QRgb const*>(src.constScanLine(min(y + radius + 1, height - 1)));
            auto const* leaving_row = reinterpret_cast<QRgb const*>(src.constScanLine(max(y - radius, 0)));
            for (int x = 0; x < width; ++x) {
                out[x] = qRgb((column_sum_r[x] + half) / diameter, (column_sum_g[x] + half) / diameter, (column_sum_b[x] + half) / diameter);
                column_sum_r[x] += qRed(entering_row[x]) - qRed(leaving_row[x]);
                column_sum_g[x] += qGreen(entering_row[x]) - qGreen(leaving_row[x]);
                column_sum_b[x] += qBlue(entering_row[x]) - qBlue(leaving_row[x]);
            }
        }
    };

    // Three clamped box passes approximate a smooth Gaussian blur with no edge darkening.
    for (int pass = 0; pass < 3; ++pass) {
        run_horizontal(image, scratch);
        run_vertical(scratch, image);
    }
}

bool BlujayBackdrop::is_on_battery_power(ReadonlySpan<PowerSupplyReading> supplies)
{
    bool has_online_external_power = false;
    bool has_offline_external_power = false;
    bool has_system_battery = false;
    bool any_battery_discharging = false;
    bool any_battery_charging_or_full = false;

    for (auto const& supply : supplies) {
        // Peripheral batteries (wireless mice, keyboards, headsets, etc.) report scope "Device".
        if (supply.scope == "Device"sv)
            continue;

        if (supply.type == "Battery"sv) {
            has_system_battery = true;
            if (supply.status == "Discharging"sv)
                any_battery_discharging = true;
            else if (supply.status == "Charging"sv || supply.status == "Full"sv)
                any_battery_charging_or_full = true;
            continue;
        }

        if (supply.online.has_value()) {
            if (*supply.online)
                has_online_external_power = true;
            else
                has_offline_external_power = true;
        }
    }

    if (has_online_external_power)
        return false;
    if (any_battery_discharging)
        return true;
    if (any_battery_charging_or_full)
        return false;
    return has_system_battery && has_offline_external_power;
}

bool BlujayBackdrop::should_use_live_backdrop(WebView::OverlayBlurMode mode, bool on_battery)
{
    switch (mode) {
    case WebView::OverlayBlurMode::Live:
        return true;
    case WebView::OverlayBlurMode::Still:
        return false;
    case WebView::OverlayBlurMode::Auto:
        return !on_battery;
    }
    return true;
}

void BlujayBackdrop::attach(Tab* tab)
{
    if (m_tab)
        detach();

    m_tab = tab;
    m_preview_tab = tab;
    m_preview_image = {};
    m_preview_cache.clear();
    if (!tab)
        return;

#if defined(AK_OS_MACOS)
    tab->view().add_floating_surface(m_overlay);
#else
    tab->view().add_floating_surface(m_overlay, WebContentView::FloatingSurfaceCoverage::OpaqueFullView);
    m_frame_dirty = false;
    if (m_refresh_timer)
        m_refresh_timer->stop();
    refresh();
    update_live_tracking();
#endif
}

void BlujayBackdrop::detach()
{
#if !defined(AK_OS_MACOS)
    QObject::disconnect(m_frame_connection);
    m_frame_connection = {};
    m_frame_dirty = false;
    if (m_refresh_timer)
        m_refresh_timer->stop();
    m_blurred_image = {};
#endif
    m_preview_tab = nullptr;
    m_preview_image = {};
    m_preview_cache.clear();
    if (m_tab && m_tab->is_loaded())
        m_tab->view().remove_floating_surface(m_overlay);
    m_tab = nullptr;
}

void BlujayBackdrop::hide()
{
#if defined(AK_OS_MACOS)
    m_appkit_blur.hide();
#endif
}

void BlujayBackdrop::set_preview_tab(Tab* preview_tab, bool is_dark)
{
    if (!preview_tab || !preview_tab->is_loaded())
        preview_tab = m_tab.data();

    if (preview_tab == m_preview_tab.data())
        return;

    m_preview_tab = preview_tab;
    if (!m_preview_tab || m_preview_tab == m_tab) {
        m_preview_image = {};
#if defined(AK_OS_MACOS)
        if (m_overlay.isVisible())
            m_appkit_blur.follow(m_overlay, is_dark);
#else
        (void)is_dark;
        update_live_tracking();
#endif
        if (m_overlay.isVisible())
            m_overlay.update();
        return;
    }

    QImage image;
    if (auto it = m_preview_cache.constFind(m_preview_tab.data()); it != m_preview_cache.constEnd()) {
        image = it.value();
    } else {
        image = capture_blurred_snapshot(*m_preview_tab);
        if (!image.isNull())
            m_preview_cache.insert(m_preview_tab.data(), image);
    }

    if (image.isNull()) {
        m_preview_image = {};
#if defined(AK_OS_MACOS)
        if (m_overlay.isVisible())
            m_appkit_blur.follow(m_overlay, is_dark);
#else
        update_live_tracking();
#endif
        if (m_overlay.isVisible())
            m_overlay.update();
        return;
    }

    m_preview_image = AK::move(image);
#if defined(AK_OS_MACOS)
    m_appkit_blur.hide();
#else
    QObject::disconnect(m_frame_connection);
    m_frame_connection = {};
    m_frame_dirty = false;
    if (m_refresh_timer)
        m_refresh_timer->stop();
#endif
    if (m_overlay.isVisible())
        m_overlay.update();
}

void BlujayBackdrop::forget_tab(Tab const* tab)
{
    if (!tab)
        return;
    m_preview_cache.remove(tab);
    if (m_preview_tab == tab) {
        m_preview_tab = m_tab;
        m_preview_image = {};
    }
}

void BlujayBackdrop::sync_theme(bool is_dark)
{
#if defined(AK_OS_MACOS)
    if (!m_preview_image.isNull())
        m_appkit_blur.hide();
    else
        m_appkit_blur.follow(m_overlay, is_dark);
#else
    (void)is_dark;
#endif
}

void BlujayBackdrop::on_appearance_changed(bool is_dark)
{
#if defined(AK_OS_MACOS)
    if (m_overlay.isVisible()) {
        if (!m_preview_image.isNull())
            m_appkit_blur.hide();
        else
            m_appkit_blur.follow(m_overlay, is_dark);
    }
#else
    (void)is_dark;
    if (m_overlay.isVisible() && m_tab && (!m_preview_tab || m_preview_tab == m_tab)) {
        update_live_tracking();
        if (m_live_enabled)
            schedule_refresh();
    }
#endif
}

void BlujayBackdrop::on_resize(bool is_dark)
{
    m_preview_cache.clear();
    if (m_preview_tab && m_preview_tab != m_tab && m_preview_tab->is_loaded()) {
        m_preview_image = capture_blurred_snapshot(*m_preview_tab);
        if (!m_preview_image.isNull())
            m_preview_cache.insert(m_preview_tab.data(), m_preview_image);
    } else {
        m_preview_image = {};
    }

#if defined(AK_OS_MACOS)
    if (!m_preview_image.isNull())
        m_appkit_blur.hide();
    else
        m_appkit_blur.follow(m_overlay, is_dark);
#else
    (void)is_dark;
    schedule_refresh(m_live_enabled ? Optional<int> {} : BACKDROP_STILL_RESIZE_DEBOUNCE_MS);
#endif
}

void BlujayBackdrop::paint(QPainter& painter, QRect const& overlay_rect, QRect const& dirty_rect, QColor background) const
{
#if defined(AK_OS_MACOS)
    if (!m_preview_image.isNull()) {
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        auto source_rect = BlujayHistoryTrail::compute_preview_source_rect(m_preview_image.size(), overlay_rect.size());
        painter.drawImage(overlay_rect, m_preview_image, source_rect);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        background.setAlphaF(OVERLAY_TINT_OPACITY);
        painter.fillRect(overlay_rect, background);
        return;
    }
    (void)overlay_rect;
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    background.setAlphaF(MACOS_OVERLAY_TINT_OPACITY);
    painter.fillRect(dirty_rect, background);
#else
    (void)dirty_rect;
    auto const& image = !m_preview_image.isNull() ? m_preview_image : m_blurred_image;
    if (!image.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        auto source_rect = BlujayHistoryTrail::compute_preview_source_rect(image.size(), overlay_rect.size());
        painter.drawImage(overlay_rect, image, source_rect);
        background.setAlphaF(OVERLAY_TINT_OPACITY);
    } else {
        background.setAlphaF(1.0);
    }
    painter.fillRect(overlay_rect, background);
#endif
}

QImage BlujayBackdrop::capture_blurred_snapshot(Tab& tab) const
{
    if (!tab.is_loaded())
        return {};

    auto logical_size = m_overlay.size().isEmpty() ? m_window.size() : m_overlay.size();
    if (logical_size.width() <= 0 || logical_size.height() <= 0)
        return {};

    QSize max_target {
        clamp(logical_size.width() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
        clamp(logical_size.height() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
    };
    auto snapshot = tab.view().scaled_visible_snapshot(max_target);
    if (snapshot.isNull()) {
        // Hidden tabs eventually have their GPU backing stores retired by the Compositor; fall back to the
        // lightweight blurred snapshot cached by BlujayHistoryTrail when available.
        if (auto* window = tab.browser_window()) {
            if (auto* trail = window->blujay_history_trail())
                return trail->cached_snapshot_for_tab(tab);
        }
        return {};
    }

    auto scaled_sigma = BACKDROP_LOGICAL_BLUR_SIGMA * static_cast<qreal>(snapshot.width()) / static_cast<qreal>(logical_size.width());
    int radius = max(1, static_cast<int>(qRound(scaled_sigma - 0.5)));
    blur_image(snapshot, radius);
    return snapshot;
}

#if !defined(AK_OS_MACOS)
void BlujayBackdrop::refresh()
{
    m_last_refresh.restart();
    if (!m_tab || !m_tab->is_loaded()) {
        m_blurred_image = {};
        return;
    }
    m_blurred_image = capture_blurred_snapshot(*m_tab);
}

void BlujayBackdrop::update_live_tracking()
{
    QObject::disconnect(m_frame_connection);
    m_frame_connection = {};

    auto mode = Application::settings().appearance().overlay_blur_mode;
    bool on_battery = mode == WebView::OverlayBlurMode::Auto && read_system_on_battery_power();
    m_live_enabled = should_use_live_backdrop(mode, on_battery);

    if (!m_tab || !m_tab->is_loaded())
        return;

    if (m_live_enabled) {
        m_frame_connection = QObject::connect(&m_tab->view(), &WebContentView::frame_presented, &m_overlay, [this] {
            schedule_refresh();
        });
        return;
    }

    m_frame_dirty = false;
    if (m_refresh_timer)
        m_refresh_timer->stop();

    // If the page hadn't painted yet when the overlay opened, capture the first frame that arrives and stop.
    if (m_blurred_image.isNull()) {
        m_frame_connection = QObject::connect(&m_tab->view(), &WebContentView::frame_presented, &m_overlay, [this] {
            refresh();
            if (!m_blurred_image.isNull()) {
                QObject::disconnect(m_frame_connection);
                m_frame_connection = {};
                m_overlay.update();
            }
        });
    }
}

void BlujayBackdrop::schedule_refresh(Optional<int> delay_override_ms)
{
    if (!m_overlay.isVisible() || !m_window.isVisible() || m_window.isMinimized())
        return;
    m_frame_dirty = true;
    if (delay_override_ms.has_value()) {
        m_refresh_timer->start(*delay_override_ms);
        return;
    }
    if (m_refresh_timer->isActive())
        return;
    auto elapsed = m_last_refresh.isValid() ? m_last_refresh.elapsed() : BACKDROP_REFRESH_INTERVAL_MS;
    auto delay = elapsed >= BACKDROP_REFRESH_INTERVAL_MS ? 0 : static_cast<int>(BACKDROP_REFRESH_INTERVAL_MS - elapsed);
    m_refresh_timer->start(delay);
}
#endif

}
