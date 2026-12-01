/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/LexicalPath.h>
#include <AK/TemporaryChange.h>
#include <AK/TypeCasts.h>
#include <LibURL/Parser.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/AutocompleteService.h>
#include <LibWebView/URL.h>
#include <LibWebView/Utilities.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace Ladybird {

static constexpr int ROW_KIND_ROLE = Qt::UserRole;
static constexpr int ROW_URL_ROLE = Qt::UserRole + 1;
static constexpr int ROW_TAB_INDEX_ROLE = Qt::UserRole + 2;
static constexpr int ROW_DEPTH_ROLE = Qt::UserRole + 3;

static constexpr int TREE_INDENT_PX = 24;
static constexpr int MAX_VISUAL_TREE_DEPTH = 4;
static constexpr size_t MAX_CLOSED_TAB_PARENTS = 32;

#if defined(AK_OS_MACOS)
// Layered over NSVisualEffectView's own translucent frosted glass tint so total opacity lands near ~0.90.
static constexpr qreal MACOS_OVERLAY_TINT_OPACITY = 0.71;
#else
// Cap live backdrop refreshes at 20 Hz while the page animates; static pages do zero refreshes after opening.
static constexpr int BACKDROP_REFRESH_INTERVAL_MS = 50;
static constexpr int BACKDROP_DOWNSCALE_DIVISOR = 4;
static constexpr int BACKDROP_MIN_DIMENSION = 32;
static constexpr int BACKDROP_MAX_DIMENSION = 480;
static constexpr qreal BACKDROP_LOGICAL_BLUR_SIGMA = 10.0;
static constexpr qreal OVERLAY_TINT_OPACITY = 0.9;
#endif

// Indents child tab rows (including their favicon and selection highlight) and draws subtle tree guide lines.
class OverlayRowDelegate final : public QStyledItemDelegate {
public:
    AK_ALLOC_WITH_KMALLOC;
    using QStyledItemDelegate::QStyledItemDelegate;

    virtual void paint(QPainter* painter, QStyleOptionViewItem const& option, QModelIndex const& index) const override
    {
        auto depth = index.data(ROW_DEPTH_ROLE).toInt();
        if (depth <= 0) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        auto visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
        auto indent = visual_depth * TREE_INDENT_PX;

        painter->save();
        auto guide_color = option.palette.color(QPalette::Mid);
        guide_color.setAlphaF(0.45);
        painter->setPen(QPen(guide_color, 1));
        for (int level = 1; level <= visual_depth; ++level) {
            auto x = option.rect.left() + (level - 1) * TREE_INDENT_PX + TREE_INDENT_PX / 2;
            painter->drawLine(x, option.rect.top(), x, option.rect.bottom());
        }
        painter->restore();

        auto shifted = option;
        shifted.rect.adjust(indent, 0, 0, 0);
        QStyledItemDelegate::paint(painter, shifted, index);
    }
};

static ByteString tab_tree_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayTabTree.json"sv).string();
}

#if !defined(AK_OS_MACOS)
// xkb names keys by their evdev code plus 8, so KEY_F18 (188) is 196, whatever the layout makes of it.
static constexpr quint32 XKB_KEYCODE_F18 = 196;
// xkb's keysym for left Ctrl, which is also what a key mapped to left Ctrl sends, such as Caps Lock with ctrl:nocaps.
static constexpr quint32 XKB_KEY_CONTROL_L = 0xffe3;
// xkb names keys by their evdev code plus 8, so KEY_LEFTCTRL (29) is 37.
static constexpr quint32 XKB_KEYCODE_LEFT_CONTROL = 37;

static bool is_left_control(QKeyEvent const& event)
{
    if (event.key() != Qt::Key_Control)
        return false;
    if (event.nativeVirtualKey() != 0)
        return event.nativeVirtualKey() == XKB_KEY_CONTROL_L;
    return event.nativeScanCode() == XKB_KEYCODE_LEFT_CONTROL;
}

// Holding Ctrl longer than this and letting go is not a tap, as when you hold it for a chord and change your mind.
static constexpr u64 CTRL_TAP_MAX_HOLD_MS = 300;

// NB: A key remapper sends a real Ctrl press and release before the key it sends for a tap: keyd does for
//     overload(control, f18), and for overload(control, esc) on Caps Lock. Waiting this long for such a key keeps a tap
//     from counting twice, or the overlay from flashing open before an Escape. Remapped keys follow within a
//     millisecond, and a person can't press another key this soon after letting go of Ctrl.
static constexpr int CTRL_TAP_SETTLE_MS = 30;
#endif

bool BlujayOverlay::is_toggle_key(QKeyEvent const& event)
{
#if defined(AK_OS_MACOS)
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9;
#else
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9 || event.nativeScanCode() == XKB_KEYCODE_F18;
#endif
}

// A tab showing nothing yet, such as a new one, which the overlay offers to fill.
static bool is_blank(URL::URL const& url)
{
    auto serialized = url.serialize();
    return serialized == "about:blank"sv || serialized == "about:newtab"sv;
}

static QToolButton* make_button(QWidget* parent, QString const& text, QString const& tool_tip)
{
    auto* button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(tool_tip);
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

BlujayOverlay::BlujayOverlay(BrowserWindow& window)
    : QWidget(&window)
    , WebView::SettingsObserver(Application::settings())
    , m_window(window)
{
    setObjectName("BlujayOverlay");
    setAttribute(Qt::WA_StyledBackground, false);
#if defined(AK_OS_MACOS)
    // NB: The page view is a native NSView on macOS, so the overlay must also be native to stack above it.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_TranslucentBackground);
#else
    // NB: On Linux the overlay paints the blurred backdrop itself, so Qt can skip repainting the page underneath.
    setAttribute(Qt::WA_OpaquePaintEvent);
#endif
    // NB: The overlay itself has the focus while single keys run commands, so that no key types into the address field.
    //     TabFocus lets it take focus programmatically without clicks on the list or background stealing focus from the
    //     address field while editing.
    setFocusPolicy(Qt::TabFocus);
    hide();

    // One column, as wide as the window up to a comfortable reading width, centered.
    auto* outer = new QHBoxLayout(this);
#if defined(AK_OS_MACOS)
    outer->setContentsMargins(32, 44, 32, 32);
#else
    outer->setContentsMargins(32, 32, 32, 32);
#endif
    auto* column = new QWidget(this);
    column->setMaximumWidth(980);
    column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    outer->addStretch(1);
    outer->addWidget(column, 100);
    outer->addStretch(1);

    auto* layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);

    // Back, forward, reload, and the address of the page under the overlay.
    auto* top_row = new QHBoxLayout;
    top_row->setSpacing(6);
#if defined(AK_OS_MACOS)
    m_back_button = make_button(column, QStringLiteral("←"), tr("Back (⌘←)"));
    m_forward_button = make_button(column, QStringLiteral("→"), tr("Forward (⌘→)"));
    m_reload_button = make_button(column, QStringLiteral("↻"), tr("Reload (⌘R)"));
#else
    m_back_button = make_button(column, QStringLiteral("←"), tr("Back (Ctrl+Left)"));
    m_forward_button = make_button(column, QStringLiteral("→"), tr("Forward (Ctrl+Right)"));
    m_reload_button = make_button(column, QStringLiteral("↻"), tr("Reload (F5)"));
#endif
    for (auto* button : { m_back_button, m_forward_button, m_reload_button })
        top_row->addWidget(button);

    m_location = new NativeTextEditingLineEdit(column);
    m_location->setObjectName("BlujayLocation");
#if defined(AK_OS_MACOS)
    m_location->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
    m_location->setPlaceholderText(tr("Search or enter address"));
    m_location->setClearButtonEnabled(false);
    m_location->installEventFilter(this);
    top_row->addWidget(m_location, 1);
    layout->addLayout(top_row);

    m_rows = new QListWidget(column);
    m_rows->setObjectName("BlujayRows");
    m_rows->setFocusPolicy(Qt::NoFocus);
    m_rows->setUniformItemSizes(true);
    m_rows->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rows->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_rows->setTextElideMode(Qt::ElideRight);
    m_rows->setIconSize({ 16, 16 });
    m_rows->setItemDelegate(new OverlayRowDelegate(m_rows));
    layout->addWidget(m_rows, 1);

    auto* bottom_row = new QHBoxLayout;
    m_hint = new QLabel(column);
    m_hint->setObjectName("BlujayHint");
    bottom_row->addWidget(m_hint, 1);
    auto* history_button = make_button(column, tr("History"), tr("about:history"));
    auto* bookmarks_button = make_button(column, tr("Bookmarks"), tr("about:bookmarks"));
    auto* settings_button = make_button(column, tr("Settings"), tr("about:settings"));
    for (auto* button : { history_button, bookmarks_button, settings_button })
        bottom_row->addWidget(button);
    layout->addLayout(bottom_row);

    connect(m_back_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().traverse_the_history_by_delta(-1);
        close();
    });
    connect(m_forward_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().traverse_the_history_by_delta(1);
        close();
    });
    connect(m_reload_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().reload();
        close();
    });
    connect(history_button, &QToolButton::clicked, this, [this] { open_page("about:history"sv); });
    connect(bookmarks_button, &QToolButton::clicked, this, [this] { open_page("about:bookmarks"sv); });
    connect(settings_button, &QToolButton::clicked, this, [this] { open_page("about:settings"sv); });

    connect(m_location, &QLineEdit::textEdited, this, [this] {
        rebuild_rows();
        query_history();
    });
    m_history_client_id = Application::the().autocomplete_service().register_client([this](auto query_id, auto suggestions) {
        did_receive_history(query_id, AK::move(suggestions));
    });
    connect(m_rows, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_rows->setCurrentItem(item);
        activate_selected_row(QApplication::keyboardModifiers() & Qt::ControlModifier);
    });

    note_tab_activated(m_window.current_tab());
    // NB: This runs after the window's own handler, which gives the page the focus.
    connect(&m_window.tab_widget(), &TabWidget::current_tab_changed, this, [this](int index) {
        note_tab_activated(m_window.tab_at(index));
        refresh_after_tab_change();
    });

    m_toast_label = new QLabel(&m_window);
    m_toast_label->setObjectName("BlujayToast");
    m_toast_label->setAttribute(Qt::WA_TransparentForMouseEvents);
#if defined(AK_OS_MACOS)
    m_toast_label->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_toast_label->setAttribute(Qt::WA_NativeWindow);
#endif
    m_toast_label->hide();
    m_toast_timer = new QTimer(this);
    m_toast_timer->setSingleShot(true);
    m_toast_timer->setInterval(1500);
    connect(m_toast_timer, &QTimer::timeout, this, [this] { hide_toast(); });

    apply_theme();
#if defined(AK_OS_LINUX)
    connect(&BlujayOmarchyThemeWatcher::the(), &BlujayOmarchyThemeWatcher::changed, this, [this] { apply_theme(); });
#endif

#if !defined(AK_OS_MACOS)
    m_backdrop_refresh_timer = new QTimer(this);
    m_backdrop_refresh_timer->setSingleShot(true);
    connect(m_backdrop_refresh_timer, &QTimer::timeout, this, [this] {
        if (!isVisible() || !m_backdrop_frame_dirty)
            return;
        m_backdrop_frame_dirty = false;
        refresh_blurred_backdrop();
        update();
    });

    m_ctrl_tap_timer = new QTimer(this);
    m_ctrl_tap_timer->setSingleShot(true);
    m_ctrl_tap_timer->setInterval(CTRL_TAP_SETTLE_MS);
    connect(m_ctrl_tap_timer, &QTimer::timeout, this, [this] { toggle(); });
#endif

    // NB: The filter sees every key before the focused widget or a shortcut does, so the page never gets the toggle key.
    qApp->installEventFilter(this);
    m_window.installEventFilter(this);

    // NB: A window that opens on the new tab page gets the overlay, ready for an address, from Ladybird asking to focus
    //     its address bar (see edit_address()). A restored window's first tab is briefly blank too, before its page
    //     loads, so the overlay doesn't guess from that.
}

BlujayOverlay::~BlujayOverlay()
{
    qApp->removeEventFilter(this);
    Application::the().autocomplete_service().unregister_client(m_history_client_id);
}

void BlujayOverlay::query_history()
{
    auto& service = Application::the().autocomplete_service();
    auto text = m_location->text().trimmed();
    if (m_mode == Mode::Switcher || text.isEmpty()) {
        service.cancel(m_history_client_id);
        return;
    }
    m_pending_history_query = text;
    service.query(m_history_client_id, ++m_history_query_id, ak_string_from_qstring(text), WebView::default_autocomplete_suggestion_limit);
}

static QIcon icon_from_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    QPixmap pixmap;
    if (!pixmap.loadFromData(png->data(), png->size(), "PNG"))
        return {};
    return QIcon { pixmap };
}

void BlujayOverlay::did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion> suggestions)
{
    // NB: Matches for typing that has changed since are dropped; the ones for the newest typing are on their way.
    if (query_id != m_history_query_id)
        return;

    m_history.clear();
    for (auto& suggestion : suggestions) {
        Optional<URL::URL> url;
        if (suggestion.source == WebView::AutocompleteSuggestionSource::History)
            url = URL::Parser::basic_parse(suggestion.text);
        // NB: A learned row holds the address as the user typed it, such as "github.com".
        else if (suggestion.source == WebView::AutocompleteSuggestionSource::Adaptive)
            url = WebView::sanitize_url(suggestion.text);
        if (!url.has_value())
            continue;
        auto address = qstring_from_ak_string(url->serialize());
        if (any_of(m_history, [&](auto const& row) { return row.url == address; }))
            continue;
        auto title = suggestion.title.has_value() ? qstring_from_ak_string(*suggestion.title) : QString {};
        m_history.append({ .title = AK::move(title), .url = AK::move(address), .icon = icon_from_png(suggestion.favicon_png) });
    }
    m_history_query = m_pending_history_query;

    if (isVisible())
        rebuild_rows_keeping_current_item();
}

#if defined(AK_OS_MACOS)
// With no title bar on macOS, dragging empty overlay background moves the window.
void BlujayOverlay::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_window.start_window_move()) {
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}
#endif

void BlujayOverlay::blur_backdrop_image(QImage& image, int radius)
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

void BlujayOverlay::attach_to_tab_under_overlay(Tab* tab)
{
    m_tab_under_overlay = tab;
    if (!tab) {
#if !defined(AK_OS_MACOS)
        m_blurred_backdrop = {};
#endif
        return;
    }

#if defined(AK_OS_MACOS)
    tab->view().add_floating_surface(*this);
#else
    tab->view().add_floating_surface(*this, WebContentView::FloatingSurfaceCoverage::OpaqueFullView);
    m_backdrop_frame_connection = connect(&tab->view(), &WebContentView::frame_presented, this, [this] {
        schedule_backdrop_refresh();
    });
    m_backdrop_frame_dirty = false;
    m_backdrop_refresh_timer->stop();
    refresh_blurred_backdrop();
#endif
}

void BlujayOverlay::detach_from_tab_under_overlay()
{
#if !defined(AK_OS_MACOS)
    QObject::disconnect(m_backdrop_frame_connection);
    m_backdrop_frame_connection = {};
    m_backdrop_frame_dirty = false;
    if (m_backdrop_refresh_timer)
        m_backdrop_refresh_timer->stop();
    m_blurred_backdrop = {};
#endif
    if (m_tab_under_overlay)
        m_tab_under_overlay->view().remove_floating_surface(*this);
    m_tab_under_overlay = nullptr;
}

#if !defined(AK_OS_MACOS)
void BlujayOverlay::refresh_blurred_backdrop()
{
    m_last_backdrop_refresh.restart();
    if (!m_tab_under_overlay) {
        m_blurred_backdrop = {};
        return;
    }

    auto logical_size = size().isEmpty() ? m_window.size() : size();
    if (logical_size.width() <= 0 || logical_size.height() <= 0) {
        m_blurred_backdrop = {};
        return;
    }

    QSize max_target {
        clamp(logical_size.width() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
        clamp(logical_size.height() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
    };
    auto snapshot = m_tab_under_overlay->view().scaled_visible_snapshot(max_target);
    if (snapshot.isNull()) {
        m_blurred_backdrop = {};
        return;
    }

    auto scaled_sigma = BACKDROP_LOGICAL_BLUR_SIGMA * static_cast<qreal>(snapshot.width()) / static_cast<qreal>(logical_size.width());
    int radius = max(1, static_cast<int>(qRound(scaled_sigma - 0.5)));
    blur_backdrop_image(snapshot, radius);
    m_blurred_backdrop = AK::move(snapshot);
}

void BlujayOverlay::schedule_backdrop_refresh()
{
    if (!isVisible())
        return;
    m_backdrop_frame_dirty = true;
    if (m_backdrop_refresh_timer->isActive())
        return;
    auto elapsed = m_last_backdrop_refresh.isValid() ? m_last_backdrop_refresh.elapsed() : BACKDROP_REFRESH_INTERVAL_MS;
    auto delay = elapsed >= BACKDROP_REFRESH_INTERVAL_MS ? 0 : static_cast<int>(BACKDROP_REFRESH_INTERVAL_MS - elapsed);
    m_backdrop_refresh_timer->start(delay);
}
#endif

static QString qss_color(QColor const& color)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

void BlujayOverlay::apply_theme()
{
    if (m_is_applying_theme)
        return;

    Optional<OmarchyThemeColors> omarchy;
#if defined(AK_OS_LINUX)
    omarchy = BlujayOmarchyThemeWatcher::the().colors();
#endif
    auto colors = resolve_blujay_overlay_colors(
        m_window,
        m_window.is_private() == WebView::IsPrivate::Yes,
        Application::settings().appearance(),
        omarchy);
    if (m_has_applied_theme && colors == m_colors)
        return;

    TemporaryChange applying { m_is_applying_theme, true };
    m_colors = colors;
    m_has_applied_theme = true;

    auto overlay_palette = palette();
    overlay_palette.setColor(QPalette::Window, colors.backdrop);
    overlay_palette.setColor(QPalette::WindowText, colors.text);
    overlay_palette.setColor(QPalette::Base, colors.field_background);
    overlay_palette.setColor(QPalette::Text, colors.text);
    overlay_palette.setColor(QPalette::ButtonText, colors.text);
    overlay_palette.setColor(QPalette::Mid, colors.guide);
    overlay_palette.setColor(QPalette::PlaceholderText, colors.muted_text);
    overlay_palette.setColor(QPalette::Highlight, colors.selection);
    overlay_palette.setColor(QPalette::HighlightedText, colors.selection_text);
    setPalette(overlay_palette);
    m_location->setPalette(overlay_palette);
    m_rows->setPalette(overlay_palette);

    auto scrollbar_thumb = colors.muted_text;
    scrollbar_thumb.setAlphaF(0.45);
    auto scrollbar_thumb_hover = colors.muted_text;
    scrollbar_thumb_hover.setAlphaF(0.75);

    // NB: Fonts are sized for a full-screen window seen from a desk, and colors follow Omarchy or Ladybird Appearance.
    auto overlay_style = QStringLiteral(R"(
        #BlujayLocation { font-size: 22px; padding: 10px 14px; border-radius: 10px;
                          border: 2px solid %1; background: %2; color: %3;
                          selection-background-color: %4; selection-color: %5; }
        #BlujayLocation:focus { border-color: %6; }
        #BlujayRows { font-size: 16px; border: none; background: transparent; outline: none; color: %3; }
        #BlujayRows::item { padding: 7px 10px; border-radius: 8px; color: %3; }
        #BlujayRows::item:selected { background: %4; color: %5; }
        #BlujayHint { color: %7; }
        QToolButton { font-size: 18px; padding: 6px 12px; border-radius: 8px; color: %3; }
        QToolButton:hover { background: %8; }
        QToolButton:disabled { color: %7; }
    )")
                             .arg(qss_color(colors.field_border), qss_color(colors.field_background), qss_color(colors.text),
                                 qss_color(colors.selection), qss_color(colors.selection_text), qss_color(colors.accent),
                                 qss_color(colors.muted_text), qss_color(colors.hover));

    auto scrollbar_style = QStringLiteral(R"(
        #BlujayRows QScrollBar:vertical { background: transparent; border: none; width: 12px; margin: 2px 0 2px 6px; }
        #BlujayRows QScrollBar::handle:vertical { background: %1; border-radius: 3px; min-height: 32px; }
        #BlujayRows QScrollBar::handle:vertical:hover { background: %2; }
        #BlujayRows QScrollBar::handle:vertical:pressed { background: %3; }
        #BlujayRows QScrollBar::add-line:vertical,
        #BlujayRows QScrollBar::sub-line:vertical { height: 0; width: 0; background: none; border: none; }
        #BlujayRows QScrollBar::add-page:vertical,
        #BlujayRows QScrollBar::sub-page:vertical { background: transparent; }
    )")
                               .arg(qss_color(scrollbar_thumb), qss_color(scrollbar_thumb_hover), qss_color(colors.accent));

    setStyleSheet(overlay_style + scrollbar_style);

    m_toast_label->setStyleSheet(
        QStringLiteral("#BlujayToast { background: %1; color: %2; border-radius: 8px; padding: 6px 12px; }")
            .arg(qss_color(colors.selection), qss_color(colors.selection_text)));

    if (isVisible()) {
#if defined(AK_OS_MACOS)
        m_appkit_backdrop_blur.follow(*this, m_window.is_private() == WebView::IsPrivate::Yes);
#endif
        update();
    }
}

void BlujayOverlay::appearance_changed()
{
    apply_theme();
}

void BlujayOverlay::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
        apply_theme();
}

void BlujayOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    auto background = m_colors.backdrop.isValid() ? m_colors.backdrop : palette().color(QPalette::Window);
#if defined(AK_OS_MACOS)
    // NSVisualEffectView below supplies the live GPU blur and base frosted tint; layer a light window tint over it.
    background.setAlphaF(MACOS_OVERLAY_TINT_OPACITY);
    painter.fillRect(rect(), background);
#else
    if (!m_blurred_backdrop.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(rect(), m_blurred_backdrop);
        background.setAlphaF(OVERLAY_TINT_OPACITY);
    } else {
        background.setAlphaF(1.0);
    }
    painter.fillRect(rect(), background);
#endif
}

void BlujayOverlay::open(Mode mode, Focus focus)
{
    m_mode = mode;
    m_edit_target_tab = nullptr;
    // A new tab has nothing to act on but the address to type, and the switcher takes its keys with Ctrl held.
    m_is_editing = mode == Mode::NewTab || mode == Mode::Search || (mode == Mode::CurrentTab && focus == Focus::Address);
    setGeometry(m_window.rect());
    if (!isVisible())
        attach_to_tab_under_overlay(m_window.current_tab());

    m_filled_address = mode == Mode::CurrentTab ? address_of(m_tab_under_overlay) : QString {};
    m_location->setText(m_filled_address);
    m_location->setPlaceholderText(mode == Mode::Search ? tr("Search open tabs, bookmarks and history") : tr("Search or enter address"));
    update_navigation_buttons();
    update_hint();
    rebuild_rows();

    show();
    raise();
#if defined(AK_OS_MACOS)
    m_appkit_backdrop_blur.follow(*this, m_window.is_private() == WebView::IsPrivate::Yes);
    ensure_appkit_window_is_exposed(*this);
    set_appkit_window_controls_visible(m_window, true);
    make_appkit_window_first_responder(*this);
#endif
    if (m_is_editing) {
        m_location->setFocus(Qt::ShortcutFocusReason);
        m_location->selectAll();
    } else {
        m_location->deselect();
        m_location->setCursorPosition(0);
        setFocus(Qt::ShortcutFocusReason);
    }
}

void BlujayOverlay::start_editing(Mode mode, bool keep_address)
{
    m_mode = mode;
    m_is_editing = true;
    m_edit_target_tab = keep_address ? selected_tab() : nullptr;
    m_filled_address = keep_address ? (m_rows->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay)) : QString {};
    m_location->setText(m_filled_address);
    m_location->setPlaceholderText(mode == Mode::Search ? tr("Search open tabs, bookmarks and history") : tr("Search or enter address"));
    update_navigation_buttons();
    update_hint();
    if (keep_address)
        rebuild_rows_keeping_selection();
    else
        rebuild_rows();
    m_location->setFocus(Qt::ShortcutFocusReason);
    m_location->selectAll();
}

static QString clean_pasted_address(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    text.replace('\r', ' ');
    text.replace('\n', ' ');
    return text.trimmed();
}

void BlujayOverlay::paste_into_address()
{
    auto text = clean_pasted_address(QGuiApplication::clipboard()->text());
    if (text.isEmpty())
        return;
    start_editing(Mode::NewTab, false);
    m_location->setText(text);
    rebuild_rows();
    query_history();
}

void BlujayOverlay::did_focus_location()
{
    if (m_is_editing)
        return;
    if (m_mode == Mode::Switcher) {
        m_mode = Mode::CurrentTab;
        update_navigation_buttons();
    }
    m_edit_target_tab = selected_tab();
    m_is_editing = true;
    update_hint();
    rebuild_rows_keeping_selection();
}

// Esc while typing goes back to single keys, rather than all the way back to the page.
void BlujayOverlay::stop_editing()
{
    auto* target_tab = m_edit_target_tab.data();
    m_edit_target_tab = nullptr;
    m_mode = Mode::CurrentTab;
    m_is_editing = false;
    m_filled_address = address_of(target_tab ? target_tab : m_tab_under_overlay.data());
    m_location->setText(m_filled_address);
    m_location->setCursorPosition(0);
    m_location->setPlaceholderText(tr("Search or enter address"));
    m_location->deselect();
    update_navigation_buttons();
    update_hint();
    rebuild_rows();
    if (target_tab) {
        for (int i = 0; i < m_rows->count(); ++i) {
            if (m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).isValid() && m_window.tab_at(m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).toInt()) == target_tab) {
                select_row(i);
                break;
            }
        }
    }
#if defined(AK_OS_MACOS)
    make_appkit_window_first_responder(*this);
#endif
    setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::cycle_recent_tabs(int direction)
{
    if (m_mode == Mode::Switcher && isVisible()) {
        move_selection(direction);
        return;
    }
    open(Mode::Switcher);
    // The tab under the overlay is first, so one step forward is the tab used before it, and one step back the
    // least recently used one.
    move_selection(direction);
}

bool BlujayOverlay::commit_switcher()
{
    if (!isVisible() || m_mode != Mode::Switcher)
        return false;
    activate_selected_row(false);
    return true;
}

void BlujayOverlay::note_tab_activated(Tab* tab)
{
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == tab; });
    if (tab)
        m_recent_tabs.prepend(tab);
}

Vector<Tab*> BlujayOverlay::tabs_by_recency()
{
    Vector<Tab*> tabs;
    for (auto const& recent : m_recent_tabs) {
        if (recent && m_window.tab_index(recent) >= 0)
            tabs.append(recent);
    }
    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i); tab && !tabs.contains_slow(tab))
            tabs.append(tab);
    }
    return tabs;
}

void BlujayOverlay::update_hint()
{
#if defined(AK_OS_MACOS)
    if (m_mode == Mode::Switcher)
        m_hint->setText(tr("Release Ctrl: switch · Tab / Shift+Tab: move · ⌘W: close tab · Esc: cancel"));
    else if (m_mode == Mode::Search)
        m_hint->setText(tr("Enter: go to the selected match · ⌘Enter: open it in a new tab · Esc: single keys"));
    else if (m_is_editing)
        m_hint->setText(tr("Enter: go · ⌘Enter: new tab · Esc: single keys"));
    else
        m_hint->setText(tr("L: edit address · T: new tab · /: search · W: close tab · ?: all keys · Esc: back to page"));
#else
    if (m_mode == Mode::Switcher)
        m_hint->setText(tr("Release Ctrl: switch · Tab / Shift+Tab: move · Ctrl+W: close tab · Esc: cancel"));
    else if (m_mode == Mode::Search)
        m_hint->setText(tr("Enter: go to the selected match · Ctrl+Enter: open it in a new tab · Esc: single keys"));
    else if (m_is_editing)
        m_hint->setText(tr("Enter: go · Ctrl+Enter: new tab · Esc: single keys"));
    else
        m_hint->setText(tr("L: edit address · T: new tab · /: search · W: close tab · ?: all keys · Esc: back to page"));
#endif
}

void BlujayOverlay::close()
{
    if (!isVisible())
        return;
    m_middle_pressed_row = -1;
    m_edit_target_tab = nullptr;
    hide();
#if defined(AK_OS_MACOS)
    m_appkit_backdrop_blur.hide();
    set_appkit_window_controls_visible(m_window, false);
#endif
    detach_from_tab_under_overlay();

    if (auto* tab = m_window.current_tab()) {
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(tab->view());
#endif
        tab->view().setFocus(Qt::OtherFocusReason);
    }
}

void BlujayOverlay::edit_address()
{
    open(Mode::CurrentTab, Focus::Address);
}

void BlujayOverlay::toggle()
{
    if (is_open())
        close();
    else
        open();
}

void BlujayOverlay::copy_url(QString const& url)
{
    if (url.isEmpty())
        return;
    QGuiApplication::clipboard()->setText(url);
    show_toast(tr("Copied %1").arg(url));
}

void BlujayOverlay::copy_current_url()
{
    copy_url(address_of(m_window.current_tab()));
}

void BlujayOverlay::copy_selected_url()
{
    auto url = selected_row_url();
    if (selected_tab() == m_window.current_tab())
        close();
    copy_url(url);
}

void BlujayOverlay::did_open_background_tab(Tab& tab)
{
    // The tab goes right after the current one in the switcher, so a single Ctrl+Tab gets to it. A later one goes in
    // front of it, as the more recent.
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_recent_tabs.insert(min(static_cast<size_t>(1), m_recent_tabs.size()), QPointer<Tab> { &tab });
    show_toast(tr("Opened ↴"));
}

void BlujayOverlay::did_open_child_tab(Tab& child, Tab& parent)
{
    m_tab_tree.attach_child(&child, &parent, BlujayTabTree::InsertPosition::First);
    schedule_persist_tab_tree();
    if (isVisible())
        schedule_rows_refresh();
}

void BlujayOverlay::did_duplicate_tab(Tab& duplicate, Tab& source)
{
    m_tab_tree.attach_sibling(&duplicate, &source);
    schedule_persist_tab_tree();
    if (isVisible())
        schedule_rows_refresh();
}

void BlujayOverlay::did_reopen_tab(Tab& tab, URL::URL const& url)
{
    for (size_t i = m_closed_tab_parents.size(); i > 0; --i) {
        auto const& entry = m_closed_tab_parents[i - 1];
        if (entry.url != url)
            continue;
        auto parent = entry.parent;
        m_closed_tab_parents.remove(i - 1);
        if (parent && m_window.tab_index(parent) >= 0)
            did_open_child_tab(tab, *parent);
        return;
    }
}

void BlujayOverlay::did_close_tab(Tab& tab)
{
    if (auto* parent = parent_tab_of(&tab); parent && !is_blank(tab.url())) {
        m_closed_tab_parents.append({ .url = tab.url(), .parent = parent });
        if (m_closed_tab_parents.size() > MAX_CLOSED_TAB_PARENTS)
            m_closed_tab_parents.remove(0);
    }

    m_tab_tree.remove(&tab);
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
}

void BlujayOverlay::did_detach_tab(Tab& tab)
{
    m_tab_tree.remove(&tab);
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
}

void BlujayOverlay::did_replace_tab(Tab& old_tab, Tab& new_tab)
{
    m_tab_tree.replace(&old_tab, &new_tab);
    for (auto& recent : m_recent_tabs) {
        if (recent == &old_tab)
            recent = &new_tab;
    }
    if (m_tab_under_overlay == &old_tab) {
        if (isVisible()) {
            detach_from_tab_under_overlay();
            attach_to_tab_under_overlay(&new_tab);
            update();
        } else {
            m_tab_under_overlay = &new_tab;
        }
    }
    if (m_edit_target_tab == &old_tab)
        m_edit_target_tab = &new_tab;
    for (auto& closed : m_closed_tab_parents) {
        if (closed.parent == &old_tab)
            closed.parent = &new_tab;
    }
}

void BlujayOverlay::restore_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    auto json = WebView::read_json_file(path);
    if (json.is_error())
        return;

    auto children_by_parent = BlujayTabTree::deserialize_children_map(json.value());
    if (children_by_parent.is_empty())
        return;

    HashMap<i64, void*> tab_for_session_id;
    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i)) {
            if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
                tab_for_session_id.set(*session_tab_id, tab);
        }
    }
    m_tab_tree.restore_from_session_children(children_by_parent, tab_for_session_id);
}

void BlujayOverlay::schedule_persist_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;
    if (m_tab_tree_persist_is_pending)
        return;
    m_tab_tree_persist_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_tab_tree_persist_is_pending = false;
        persist_tab_tree();
    });
}

void BlujayOverlay::persist_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    HashMap<i64, Vector<i64>> children_by_parent;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window || window->is_private() == WebView::IsPrivate::Yes)
            continue;
        auto* overlay = window->blujay_overlay();
        if (!overlay)
            continue;
        overlay->tab_tree().collect_session_children(
            [](void* raw_tab) -> Optional<i64> {
                auto* tab = static_cast<Tab*>(raw_tab);
                return tab ? tab->session_tab_id() : Optional<i64> {};
            },
            children_by_parent);
    }

    auto json = BlujayTabTree::serialize_children_map(children_by_parent);
    if (auto result = WebView::write_json_file(path, json); result.is_error())
        dbgln("Unable to persist Blujay tab tree: {}", result.error());
}

void BlujayOverlay::schedule_tab_change_refresh()
{
    if (!isVisible() || m_tab_change_refresh_is_pending)
        return;
    m_tab_change_refresh_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_tab_change_refresh_is_pending = false;
        if (isVisible())
            refresh_after_tab_change();
    });
}

bool BlujayOverlay::nested_tabs_enabled() const
{
    return Application::settings().tab_settings().nested_tabs_enabled;
}

void BlujayOverlay::tab_settings_changed()
{
    if (isVisible())
        schedule_rows_refresh();
}

Tab* BlujayOverlay::parent_tab_of(Tab const* tab) const
{
    if (!tab)
        return nullptr;
    auto* parent = static_cast<Tab*>(m_tab_tree.parent_of(const_cast<Tab*>(tab)));
    return (parent && m_window.tab_index(parent) >= 0) ? parent : nullptr;
}

QString BlujayOverlay::parent_prefix_for(Tab const* tab) const
{
    if (!nested_tabs_enabled())
        return {};
    auto* parent = parent_tab_of(tab);
    if (!parent)
        return {};
    auto parent_title = parent->title();
    if (parent_title.isEmpty())
        parent_title = qstring_from_ak_string(parent->url().serialize());
    static constexpr int max_parent_label_chars = 28;
    if (parent_title.length() > max_parent_label_chars)
        parent_title = parent_title.left(max_parent_label_chars - 1) + QChar(0x2026);
    return parent_title + QStringLiteral(" › ");
}

void BlujayOverlay::show_toast(QString const& message)
{
    hide_toast();

    if (isVisible()) {
        auto font = m_toast_label->font();
        QFontMetrics metrics(font);
        auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, m_window.width() / 2));
        m_toast_label->setText(text);
        m_toast_label->adjustSize();
        auto y = qMax(24, m_window.height() - m_toast_label->height() - 72);
        m_toast_label->move({ (m_window.width() - m_toast_label->width()) / 2, y });
        if (m_tab_under_overlay && m_tab_under_overlay->is_loaded()) {
            m_toast_tab = m_tab_under_overlay;
            m_tab_under_overlay->view().add_floating_surface(*m_toast_label);
        }
        m_toast_label->show();
        m_toast_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_toast_label, 8, Qt::transparent);
#endif
        m_toast_timer->start();
        return;
    }

    auto* tab = m_window.current_tab();
    if (!tab || !tab->is_loaded())
        return;
    auto& view = tab->view();
    m_toast_tab = tab;

    auto font = m_toast_label->font();
    QFontMetrics metrics(font);
    auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, view.width() / 2));
    static constexpr int horizontal_padding = 12;
    static constexpr int vertical_padding = 6;
    QSize size { metrics.horizontalAdvance(text) + 2 * horizontal_padding, metrics.height() + 2 * vertical_padding };
    QPoint position { (view.width() - size.width()) / 2, 24 };

    auto device_pixel_ratio = view.devicePixelRatioF();
    QImage image(size * device_pixel_ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(device_pixel_ratio);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Highlight));
        painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }, 8, 8);
        painter.setFont(font);
        painter.setPen(palette().color(QPalette::HighlightedText));
        painter.drawText(QRect { QPoint {}, size }, Qt::AlignCenter, text);
    }

    if (view.show_image_over_page(image, position)) {
        m_toast_is_on_page = true;
    } else {
        m_toast_label->setText(text);
        m_toast_label->adjustSize();
        m_toast_label->move(view.mapTo(&m_window, position));
        view.add_floating_surface(*m_toast_label);
        m_toast_label->show();
        m_toast_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_toast_label, 8, Qt::transparent);
#endif
    }
    m_toast_timer->start();
}

void BlujayOverlay::hide_toast()
{
    m_toast_timer->stop();
    // NB: The label goes even when its tab has gone, closed while the toast was up.
    auto label_was_visible = m_toast_label->isVisible();
    m_toast_label->hide();
    if (!m_toast_tab)
        return;
    if (m_toast_is_on_page) {
        m_toast_tab->view().hide_image_over_page();
        // NB: The page's surface has room for one image, which the address of a hovered link shares with the toast.
        m_toast_tab->update_hover_label();
    } else if (label_was_visible) {
        m_toast_tab->view().remove_floating_surface(*m_toast_label);
    }
    m_toast_tab = nullptr;
    m_toast_is_on_page = false;
}

void BlujayOverlay::update_navigation_buttons()
{
    auto* tab = m_tab_under_overlay.data();
    auto has_page = tab && tab->is_loaded() && (m_mode == Mode::CurrentTab || m_mode == Mode::Search);
    m_back_button->setEnabled(has_page && tab->view().can_navigate_back());
    m_forward_button->setEnabled(has_page && tab->view().can_navigate_forward());
    m_reload_button->setEnabled(has_page);
}

static bool matches(QString const& needle, QString const& title, QString const& url)
{
    if (needle.isEmpty())
        return true;
    // Every word has to be found, in the title or the address, in any order.
    for (auto const& word : needle.split(' ', Qt::SkipEmptyParts)) {
        if (!title.contains(word, Qt::CaseInsensitive) && !url.contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

static void collect_bookmarks(Vector<BookmarkItem> const& items, QString const& folder_path, Vector<std::pair<QString, QString>>& out)
{
    for (auto const& item : items) {
        if (item.is_bookmark()) {
            auto const& bookmark = item.bookmark();
            auto url = qstring_from_ak_string(bookmark.url.serialize());
            auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;
            if (!folder_path.isEmpty())
                title = folder_path + QStringLiteral(" / ") + title;
            out.append({ title, url });
        } else {
            auto const& folder = item.folder();
            auto name = folder.title.has_value() ? qstring_from_ak_string(*folder.title) : QStringLiteral("Folder");
            collect_bookmarks(folder.children, folder_path.isEmpty() ? name : folder_path + QStringLiteral(" / ") + name, out);
        }
    }
}

void BlujayOverlay::rebuild_rows()
{
    m_middle_pressed_row = -1;
    m_rows->clear();

    auto is_switcher = m_mode == Mode::Switcher;
    auto is_search = m_mode == Mode::Search;
    auto text = is_switcher ? QString {} : m_location->text().trimmed();
    // The address filled in for the selected row filters nothing until the user edits it. In a search, nothing is
    // filled in, so all of the typing filters.
    auto is_filtering = m_is_editing && !text.isEmpty() && (is_search || text != m_filled_address);
    auto filter = is_filtering ? text : QString {};

    auto add_header = [&](QString const& title) {
        auto* item = new QListWidgetItem(title, m_rows);
        item->setFlags(Qt::NoItemFlags);
        auto font = item->font();
        font.setBold(true);
        font.setPointSizeF(font.pointSizeF() * 0.85);
        item->setFont(font);
    };

    if (is_filtering && !is_search) {
        auto* item = new QListWidgetItem(tr("Go to “%1”").arg(text), m_rows);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Go));
        item->setData(ROW_URL_ROLE, text);
    }

    // History leaves out the pages the list already has as an open tab or a bookmark.
    QSet<QString> listed_urls;

    bool added_open_header = false;
    // Single keys 1 to 9 go to the tabs numbered so, which only makes sense while nothing filters the list.
    auto shows_numbers = !is_filtering && !is_switcher && !m_is_editing;
    auto shows_tree = nested_tabs_enabled() && !is_filtering && !is_switcher;
    int tab_number = 0;

    auto add_open_tab_row = [&](Tab* tab, size_t depth) {
        // A tab that loads while the overlay is up, such as one restored from the last session, gets its title then.
        connect(tab, &Tab::title_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::favicon_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        auto i = m_window.tab_index(tab);
        auto title = tab->title();
        auto url = qstring_from_ak_string(tab->url().serialize());
        listed_urls.insert(url);
        if (!matches(filter, title, url))
            return;
        if (!added_open_header) {
            add_header(is_switcher ? tr("Recent tabs") : tr("Open"));
            added_open_header = true;
        }
        auto label = title.isEmpty() ? url : title;
        if (shows_tree && depth > static_cast<size_t>(MAX_VISUAL_TREE_DEPTH))
            label = QStringLiteral("↳%1 ").arg(depth) + label;
        else if (!shows_tree)
            label = parent_prefix_for(tab) + label;
        if (tab == m_tab_under_overlay)
            label = QStringLiteral("● ") + label;
        if (shows_numbers && ++tab_number <= 9)
            label = QStringLiteral("%1   %2").arg(tab_number).arg(label);
        if (tab->is_pinned())
            label += tr("  · pinned");
        if (tab->is_loaded() && tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
            label += tr("  · muted");
        else if (tab->is_loaded() && tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
            label += tr("  · playing");
        auto* item = new QListWidgetItem(tab->favicon(), label, m_rows);
        item->setToolTip(url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::OpenTab));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TAB_INDEX_ROLE, i);
        item->setData(ROW_DEPTH_ROLE, shows_tree ? static_cast<int>(depth) : 0);
    };

    for (auto const& entry : ordered_open_tab_entries(shows_tree))
        add_open_tab_row(static_cast<Tab*>(entry.tab), entry.depth);

    Vector<std::pair<QString, QString>> bookmarks;
    if (!is_switcher)
        collect_bookmarks(Application::bookmark_store().root_items(), {}, bookmarks);
    bool added_bookmarks_header = false;
    for (auto const& [title, url] : bookmarks) {
        listed_urls.insert(url);
        if (!matches(filter, title, url))
            continue;
        if (!added_bookmarks_header) {
            add_header(tr("Bookmarks"));
            added_bookmarks_header = true;
        }
        auto* item = new QListWidgetItem(title, m_rows);
        item->setToolTip(url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
        item->setData(ROW_URL_ROLE, url);
    }

    // History shows only for typing, as Arc's does. Matches for older typing that no longer fit are left out until the
    // matches for the newest typing arrive.
    if (is_filtering && !is_switcher) {
        bool added_history_header = false;
        auto matches_are_current = m_history_query == filter;
        for (auto const& row : m_history) {
            if (listed_urls.contains(row.url))
                continue;
            if (!matches_are_current && !matches(filter, row.title, row.url))
                continue;
            if (!added_history_header) {
                add_header(tr("History"));
                added_history_header = true;
            }
            auto* item = new QListWidgetItem(row.icon, row.title.isEmpty() ? row.url : row.title, m_rows);
            item->setToolTip(row.url);
            item->setData(ROW_KIND_ROLE, to_underlying(RowKind::History));
            item->setData(ROW_URL_ROLE, row.url);
        }
    }

    // With a filter, Enter takes the first row; without one, it stays on the page under the overlay.
    if (is_filtering) {
        // NB: A search has no row for the typing itself, so its first row is the header of the first matches.
        m_rows->setCurrentRow(-1);
        move_selection(1);
    } else {
        m_rows->setCurrentRow(-1);
        for (int i = 0; i < m_rows->count(); ++i) {
            if (m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).isValid() && m_window.tab_at(m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).toInt()) == m_tab_under_overlay) {
                select_row(i);
                break;
            }
        }
    }
}

void BlujayOverlay::select_row(int row)
{
    if (row < 0 || row >= m_rows->count())
        return;
    if (!(m_rows->item(row)->flags() & Qt::ItemIsSelectable))
        return;
    m_rows->setCurrentRow(row);
    m_rows->scrollToItem(m_rows->item(row));
    sync_location_to_selection();
}

void BlujayOverlay::sync_location_to_selection()
{
    if (m_is_editing || m_mode != Mode::CurrentTab)
        return;
    auto preview = m_rows->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay);
    m_filled_address = preview;
    if (m_location->text() != m_filled_address) {
        m_location->setText(m_filled_address);
        m_location->setCursorPosition(0);
    }
}

void BlujayOverlay::move_selection(int delta)
{
    auto count = m_rows->count();
    if (count == 0)
        return;
    auto row = m_rows->currentRow();
    for (int i = 0; i < count; ++i) {
        row = row < 0 ? (delta > 0 ? 0 : count - 1) : (row + delta + count) % count;
        if (m_rows->item(row)->flags() & Qt::ItemIsSelectable) {
            select_row(row);
            return;
        }
    }
}

void BlujayOverlay::activate_selected_row(bool in_new_tab)
{
    auto* item = m_rows->currentItem();
    auto text = m_location->text().trimmed();

    if (!item) {
        // A search that matched nothing goes nowhere; its typing is never an address.
        if (m_mode == Mode::Search)
            return;
        // Nothing picked: Enter on the unchanged address reloads it, as it would in a location bar.
        if (text.isEmpty()) {
            close();
            return;
        }
        if (auto url = WebView::sanitize_url(ak_string_from_qstring(text), Application::settings().search_engine_settings().engine); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    }

    auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
    auto row_url = ak_string_from_qstring(item->data(ROW_URL_ROLE).toString());

    switch (kind) {
    case RowKind::OpenTab:
        if (auto* tab = m_window.tab_at(item->data(ROW_TAB_INDEX_ROLE).toInt()))
            m_window.tab_widget().set_current_tab(tab);
        close();
        return;
    case RowKind::Go:
        if (auto url = WebView::sanitize_url(row_url, Application::settings().search_engine_settings().engine); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    case RowKind::Bookmark:
    case RowKind::History:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    }
}

void BlujayOverlay::navigate_to(URL::URL const& url, bool in_new_tab)
{
    auto* tab = m_edit_target_tab ? m_edit_target_tab.data() : m_tab_under_overlay.data();
    close();
    if (in_new_tab || m_mode == Mode::NewTab || !tab) {
        m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        return;
    }
    if (tab != m_window.current_tab())
        m_window.tab_widget().set_current_tab(tab);
    tab->navigate(url);
    tab->view().setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::open_page(StringView url)
{
    if (auto parsed = URL::Parser::basic_parse(url); parsed.has_value()) {
        if (m_window.activate_tab_with_url(*parsed, URL::ExcludeFragment::Yes)) {
            close();
            return;
        }
        navigate_to(*parsed, true);
    }
}

Tab* BlujayOverlay::selected_tab() const
{
    auto* item = m_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab)
        return nullptr;
    return m_window.tab_at(item->data(ROW_TAB_INDEX_ROLE).toInt());
}

QString BlujayOverlay::selected_row_url() const
{
    if (auto* tab = selected_tab())
        return address_of(tab);
    if (auto* item = m_rows->currentItem()) {
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::Bookmark || kind == RowKind::History)
            return item->data(ROW_URL_ROLE).toString();
    }
    return {};
}

void BlujayOverlay::handle_middle_click(QListWidgetItem& item)
{
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::OpenTab) {
        close_tab(m_window.tab_at(item.data(ROW_TAB_INDEX_ROLE).toInt()));
        return;
    }
    m_rows->setCurrentItem(&item);
    activate_selected_row(true);
}

void BlujayOverlay::schedule_rows_refresh()
{
    if (!isVisible() || m_rows_refresh_is_pending)
        return;
    m_rows_refresh_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_rows_refresh_is_pending = false;
        if (isVisible())
            rebuild_rows_keeping_selection();
    });
}

void BlujayOverlay::rebuild_rows_keeping_current_item()
{
    auto* item = m_rows->currentItem();
    auto kind = item ? item->data(ROW_KIND_ROLE) : QVariant {};
    auto url = item ? item->data(ROW_URL_ROLE) : QVariant {};
    rebuild_rows();
    if (!kind.isValid())
        return;
    for (int row = 0; row < m_rows->count(); ++row) {
        auto* candidate = m_rows->item(row);
        if (candidate->data(ROW_KIND_ROLE) == kind && candidate->data(ROW_URL_ROLE) == url) {
            select_row(row);
            return;
        }
    }
}

void BlujayOverlay::rebuild_rows_keeping_selection()
{
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(row);
}

Vector<BlujayTabTree::Entry> BlujayOverlay::ordered_open_tab_entries(bool include_tree)
{
    if (include_tree) {
        Vector<void*> all_tabs;
        all_tabs.ensure_capacity(m_window.tab_count());
        for (int i = 0; i < m_window.tab_count(); ++i) {
            if (auto* tab = m_window.tab_at(i))
                all_tabs.append(tab);
        }
        Vector<void*> recent_tabs;
        for (auto* tab : tabs_by_recency())
            recent_tabs.append(tab);
        return m_tab_tree.ordered_entries(all_tabs, recent_tabs);
    }

    Vector<BlujayTabTree::Entry> entries;
    for (auto* tab : tabs_by_recency())
        entries.append({ tab, 0 });
    return entries;
}

void BlujayOverlay::activate_tab_number(int number)
{
    if (number < 1)
        return;
    auto entries = ordered_open_tab_entries(nested_tabs_enabled());
    auto index = static_cast<size_t>(number - 1);
    if (index >= entries.size())
        return;
    if (auto* tab = static_cast<Tab*>(entries[index].tab)) {
        m_window.tab_widget().set_current_tab(tab);
        if (isVisible())
            close();
    }
}

void BlujayOverlay::go_to_tab_number(int number)
{
    int seen = 0;
    for (int row = 0; row < m_rows->count(); ++row) {
        auto* item = m_rows->item(row);
        if (static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab || !item->data(ROW_TAB_INDEX_ROLE).isValid())
            continue;
        if (++seen == number) {
            select_row(row);
            activate_selected_row(false);
            return;
        }
    }
}

void BlujayOverlay::toggle_bookmark()
{
    auto& store = Application::bookmark_store();
    if (auto* tab = selected_tab()) {
        auto is_current_tab = tab == m_window.current_tab();
        if (is_current_tab)
            close();
        if (is_blank(tab->url()))
            return;
        auto url = tab->url();
        if (auto existing = store.find_bookmark_by_url(url); existing.has_value()) {
            auto id = existing->id;
            store.remove_item(id);
            if (!is_current_tab)
                rebuild_rows_keeping_selection();
            show_toast(tr("Bookmark removed"));
            return;
        }
        auto title = tab->title();
        store.add_bookmark(url, title.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title) }, {});
        if (!is_current_tab)
            rebuild_rows_keeping_selection();
        show_toast(tr("Bookmarked ★"));
        return;
    }

    auto* item = m_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::Bookmark)
        return;
    auto url = URL::Parser::basic_parse(ak_string_from_qstring(item->data(ROW_URL_ROLE).toString()));
    if (!url.has_value())
        return;
    auto existing = store.find_bookmark_by_url(*url);
    if (!existing.has_value())
        return;
    auto id = existing->id;
    store.remove_item(id);
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(qMin(row, m_rows->count() - 1));
    if (!m_rows->currentItem())
        move_selection(-1);
    show_toast(tr("Bookmark removed"));
}

void BlujayOverlay::run_command(BlujayBinding const& binding, bool ctrl)
{
    auto* tab = m_window.current_tab();
    auto has_page = tab && tab->is_loaded();

    switch (binding.command) {
    case BlujayCommand::EditAddress:
        start_editing(Mode::CurrentTab, true);
        return;
    case BlujayCommand::NewTabAddress:
        start_editing(Mode::NewTab, false);
        return;
    case BlujayCommand::Search:
        start_editing(Mode::Search, false);
        return;
    case BlujayCommand::CloseTab:
        close_selected_tab();
        return;
    case BlujayCommand::CloseBranch:
        close_selected_branch();
        return;
    case BlujayCommand::ReopenClosedTab:
        close();
        Application::the().reopen_recently_closed_tab(&m_window);
        return;
    case BlujayCommand::Reload:
    case BlujayCommand::HardReload:
        if (auto* target = selected_tab()) {
            auto bypass_cache = binding.command == BlujayCommand::HardReload ? WebView::BypassCache::Yes : WebView::BypassCache::No;
            auto is_current_tab = target == m_window.current_tab();
            if (is_current_tab)
                close();
            if (target->is_loaded()) {
                target->view().reload(bypass_cache);
                if (!is_current_tab)
                    show_toast(tr("Reloading…"));
            }
        }
        return;
    case BlujayCommand::CopyUrl:
        copy_selected_url();
        return;
    case BlujayCommand::PasteAddress:
        paste_into_address();
        return;
    case BlujayCommand::FindInPage:
        close();
        m_window.show_find_in_page();
        return;
    case BlujayCommand::ToggleBookmark:
        toggle_bookmark();
        return;
    case BlujayCommand::History:
        open_page("about:history"sv);
        return;
    case BlujayCommand::Downloads:
        open_page("about:downloads"sv);
        return;
    case BlujayCommand::Settings:
        open_page("about:settings"sv);
        return;
    case BlujayCommand::NewWindow:
    case BlujayCommand::NewPrivateWindow:
        close();
        Application::the().open_new_window(binding.command == BlujayCommand::NewPrivateWindow ? WebView::IsPrivate::Yes : WebView::IsPrivate::No);
        return;
    case BlujayCommand::ZoomIn:
    case BlujayCommand::ZoomOut:
    case BlujayCommand::ResetZoom:
        close();
        if (!has_page)
            return;
        if (binding.command == BlujayCommand::ZoomIn)
            tab->view().zoom_in();
        else if (binding.command == BlujayCommand::ZoomOut)
            tab->view().zoom_out();
        else
            tab->view().reset_zoom();
        return;
    case BlujayCommand::Back:
        if (m_back_button->isEnabled())
            m_back_button->click();
        return;
    case BlujayCommand::Forward:
        if (m_forward_button->isEnabled())
            m_forward_button->click();
        return;
    case BlujayCommand::SelectNext:
        move_selection(1);
        return;
    case BlujayCommand::SelectPrevious:
        move_selection(-1);
        return;
    case BlujayCommand::SelectPageDown:
        move_selection(8);
        return;
    case BlujayCommand::SelectPageUp:
        move_selection(-8);
        return;
    case BlujayCommand::Activate:
        activate_selected_row(ctrl);
        return;
    case BlujayCommand::GoToTab:
        go_to_tab_number(binding.argument);
        return;
    case BlujayCommand::ToggleMute:
        if (auto* selected = selected_tab(); selected && selected->is_loaded()) {
            selected->view().toggle_page_mute_state();
            // NB: The page mutes in another process, and the view hears that it did a moment later.
            QTimer::singleShot(150, this, [this] {
                if (isVisible())
                    rebuild_rows_keeping_selection();
            });
        }
        return;
    case BlujayCommand::TogglePin:
        if (auto* selected = selected_tab()) {
            if (selected->is_pinned())
                m_window.unpin_tab(*selected);
            else
                m_window.pin_tab(*selected);
            rebuild_rows_keeping_selection();
        }
        return;
    case BlujayCommand::ShowShortcuts:
        open_page("about:shortcuts"sv);
        return;
    case BlujayCommand::Close:
        close();
        return;
    }
}

void BlujayOverlay::close_tab(Tab* tab)
{
    if (!tab)
        return;
    tab->request_close();
}

void BlujayOverlay::close_selected_tab()
{
    close_tab(selected_tab());
}

void BlujayOverlay::close_selected_branch()
{
    if (!nested_tabs_enabled()) {
        close_selected_tab();
        return;
    }
    auto* root = selected_tab();
    if (!root)
        return;
    Vector<QPointer<Tab>> targets;
    for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
        targets.append(static_cast<Tab*>(raw_tab));
    for (auto const& target : targets) {
        if (target)
            close_tab(target);
    }
}

QString BlujayOverlay::address_of(Tab const* tab) const
{
    return tab && !is_blank(tab->url()) ? qstring_from_ak_string(tab->url().serialize()) : QString {};
}

void BlujayOverlay::refresh_after_tab_change()
{
    if (!isVisible())
        return;

    auto* current = m_window.current_tab();
    if (current != m_tab_under_overlay) {
        detach_from_tab_under_overlay();
        attach_to_tab_under_overlay(current);
        // NB: The address filled in was the page's, which would filter the list once it is another page's. What the
        //     user typed stays.
        // NB: An empty field the user is about to type a search into stays empty.
        auto is_empty_search = m_is_editing && m_filled_address.isEmpty();
        if (m_mode == Mode::CurrentTab && m_location->text() == m_filled_address && !is_empty_search) {
            m_filled_address = address_of(current);
            m_location->setText(m_filled_address);
            if (m_is_editing)
                m_location->selectAll();
        }
        update_navigation_buttons();
        update();
    }

    // The selection stays at the same place in the list, so that closing one tab after another goes down the list.
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(qMin(row, m_rows->count() - 1));
    if (!m_rows->currentItem())
        move_selection(-1);
    reclaim_focus();
}

void BlujayOverlay::reclaim_focus()
{
    if (m_is_editing) {
        m_location->setFocus(Qt::OtherFocusReason);
    } else {
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(*this);
#endif
        setFocus(Qt::OtherFocusReason);
    }
}

// On macOS, physical Ctrl (Qt::MetaModifier) stays held while cycling the switcher, so ⌘W still closes the selected tab.
static bool is_close_tab_modifiers(Qt::KeyboardModifiers modifiers)
{
#if defined(AK_OS_MACOS)
    return (modifiers & ~Qt::MetaModifier) == Qt::ControlModifier;
#else
    return modifiers == Qt::ControlModifier;
#endif
}

// The keys handle_overlay_key() takes, some of which are also bound to menu actions, such as Ctrl+W.
static bool is_overlay_key(QKeyEvent const& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    switch (event.key()) {
    case Qt::Key_Escape:
    case Qt::Key_Down:
    case Qt::Key_Up:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_PageDown:
    case Qt::Key_PageUp:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_F5:
        return true;
    case Qt::Key_W:
        return is_close_tab_modifiers(modifiers);
    case Qt::Key_R:
        return modifiers == Qt::ControlModifier;
#if defined(AK_OS_MACOS)
    case Qt::Key_BracketLeft:
    case Qt::Key_BracketRight:
        return modifiers == Qt::ControlModifier;
#else
    case Qt::Key_Left:
    case Qt::Key_Right:
        return modifiers == Qt::AltModifier;
#endif
    default:
        return false;
    }
}

bool BlujayOverlay::handle_overlay_key(QKeyEvent& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    auto ctrl = modifiers == Qt::ControlModifier;
#if !defined(AK_OS_MACOS)
    auto alt = modifiers == Qt::AltModifier;
#endif

    switch (event.key()) {
    case Qt::Key_Escape:
        if (m_is_editing)
            stop_editing();
        else
            close();
        return true;
    case Qt::Key_Down:
        move_selection(1);
        return true;
    case Qt::Key_Up:
        move_selection(-1);
        return true;
    case Qt::Key_Tab:
        move_selection(modifiers & Qt::ShiftModifier ? -1 : 1);
        return true;
    case Qt::Key_Backtab:
        move_selection(-1);
        return true;
    case Qt::Key_PageDown:
        move_selection(8);
        return true;
    case Qt::Key_PageUp:
        move_selection(-8);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        activate_selected_row(ctrl);
        return true;
    case Qt::Key_W:
        if (is_close_tab_modifiers(modifiers)) {
            close_selected_tab();
            return true;
        }
        break;
#if defined(AK_OS_MACOS)
    case Qt::Key_BracketLeft:
        if (ctrl && m_back_button->isEnabled()) {
            m_back_button->click();
            return true;
        }
        break;
    case Qt::Key_BracketRight:
        if (ctrl && m_forward_button->isEnabled()) {
            m_forward_button->click();
            return true;
        }
        break;
#else
    case Qt::Key_Left:
        if (alt && m_back_button->isEnabled()) {
            m_back_button->click();
            return true;
        }
        break;
    case Qt::Key_Right:
        if (alt && m_forward_button->isEnabled()) {
            m_forward_button->click();
            return true;
        }
        break;
#endif
    case Qt::Key_F5:
        if (m_reload_button->isEnabled())
            m_reload_button->click();
        return true;
    case Qt::Key_R:
        if (ctrl && m_reload_button->isEnabled()) {
            m_reload_button->click();
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

#if !defined(AK_OS_MACOS)
void BlujayOverlay::cancel_ctrl_tap()
{
    m_ctrl_tap_press_time.clear();
    m_ctrl_tap_timer->stop();
}

void BlujayOverlay::track_ctrl_tap(QEvent const& event)
{
    switch (event.type()) {
    // Ctrl with a click opens a link in a new tab, and with the wheel zooms, so neither is a tap.
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
        cancel_ctrl_tap();
        return;
    // NB: A key bound to a shortcut, such as Ctrl+Q, comes only as a shortcut override, never as a key press.
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        auto const& key_event = static_cast<QKeyEvent const&>(event);
        if (!is_left_control(key_event)) {
            cancel_ctrl_tap();
            return;
        }
        // Ctrl pressed while another modifier is held is a chord, as is the Ctrl that keyd presses and lets go of
        // while Alt is held, so that letting go of Alt alone doesn't open a menu.
        auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
        if (modifiers != Qt::ControlModifier) {
            cancel_ctrl_tap();
            return;
        }
        if (!key_event.isAutoRepeat() && !m_ctrl_tap_press_time.has_value()) {
            m_ctrl_tap_timer->stop();
            m_ctrl_tap_press_time = key_event.timestamp();
        }
        return;
    }
    case QEvent::KeyRelease: {
        auto const& key_event = static_cast<QKeyEvent const&>(event);
        if (!is_left_control(key_event) || key_event.isAutoRepeat())
            return;
        auto press_time = m_ctrl_tap_press_time;
        m_ctrl_tap_press_time.clear();
        if (press_time.has_value() && key_event.timestamp() - *press_time <= CTRL_TAP_MAX_HOLD_MS)
            m_ctrl_tap_timer->start();
        return;
    }
    default:
        return;
    }
}
#endif

bool BlujayOverlay::eventFilter(QObject* object, QEvent* event)
{
    if (object == &m_window) {
        if (event->type() == QEvent::Resize && isVisible()) {
            setGeometry(m_window.rect());
#if defined(AK_OS_MACOS)
            m_appkit_backdrop_blur.follow(*this, m_window.is_private() == WebView::IsPrivate::Yes);
#else
            schedule_backdrop_refresh();
#endif
        }
#if !defined(AK_OS_MACOS)
        // Ctrl goes down in this window and up in another, or the other way around, so neither half is a tap.
        if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::WindowActivate)
            cancel_ctrl_tap();
#endif
        // The release of Ctrl goes to another window now, so the switcher would never hear it.
        if (event->type() == QEvent::WindowDeactivate && isVisible() && m_mode == Mode::Switcher)
            close();
        return false;
    }

    auto type = event->type();

    if (object == m_rows->viewport() && isVisible()) {
        if (type == QEvent::MouseButtonPress) {
            auto const& mouse_event = static_cast<QMouseEvent const&>(*event);
            if (mouse_event.button() == Qt::MiddleButton) {
#if !defined(AK_OS_MACOS)
                cancel_ctrl_tap();
#endif
                auto* item = m_rows->itemAt(mouse_event.position().toPoint());
                m_middle_pressed_row = (item && (item->flags() & Qt::ItemIsSelectable)) ? m_rows->row(item) : -1;
                return true;
            }
        } else if (type == QEvent::MouseButtonRelease) {
            auto const& mouse_event = static_cast<QMouseEvent const&>(*event);
            if (mouse_event.button() == Qt::MiddleButton) {
                auto pressed_row = m_middle_pressed_row;
                m_middle_pressed_row = -1;
                auto* item = m_rows->itemAt(mouse_event.position().toPoint());
                if (item && m_rows->row(item) == pressed_row && (item->flags() & Qt::ItemIsSelectable))
                    handle_middle_click(*item);
                return true;
            }
        }
    }

    // Nothing in the window but the overlay gets the keys while the overlay is up, such as the page that the window
    // gives the focus to when its tabs change.
    if (type == QEvent::FocusIn && isVisible()) {
        if (object == m_location) {
            did_focus_location();
            return false;
        }
        if (auto* widget = as_if<QWidget>(object); widget && widget->window() == &m_window && widget != this && !isAncestorOf(widget)) {
            QTimer::singleShot(0, this, [this] {
                if (isVisible())
                    reclaim_focus();
            });
        }
        return false;
    }

    auto is_key_event = type == QEvent::KeyPress || type == QEvent::KeyRelease || type == QEvent::ShortcutOverride;
#if defined(AK_OS_MACOS)
    if (!is_key_event)
        return false;
#else
    auto is_pointer_event = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick || type == QEvent::Wheel;
    if (!is_key_event && !is_pointer_event)
        return false;
#endif

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != &m_window)
        return false;

#if !defined(AK_OS_MACOS)
    track_ctrl_tap(*event);
    if (!is_key_event)
        return false;
#endif

    auto& key_event = static_cast<QKeyEvent&>(*event);
    auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);

    if (type == QEvent::KeyRelease) {
#if !defined(AK_OS_MACOS)
        // Letting go of Ctrl picks the tab the switcher shows selected, as letting go of Alt does with Alt+Tab.
        // On macOS, AppKit's native event filter handles Ctrl+Tab and Ctrl release directly.
        if (key_event.key() == Qt::Key_Control)
            return commit_switcher();
#endif
        return false;
    }

    // Keys that replace what the hidden toolbar did: the toggle key, Ctrl+L to edit the address, Ctrl+T for a new tab.
    enum class Action : u8 {
        None,
        Toggle,
        OpenCurrent,
        OpenNew,
        OpenSearch,
#if !defined(AK_OS_MACOS)
        RecentForward,
        RecentBack,
#endif
        CopyUrl,
    };
    auto action = Action::None;
    if (is_toggle_key(key_event))
        action = Action::Toggle;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_L)
        action = Action::OpenCurrent;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_T)
        action = Action::OpenNew;
    // NB: / takes Shift on some layouts, such as German, where it is Shift+7.
    else if ((modifiers & ~Qt::ShiftModifier) == Qt::ControlModifier && key_event.key() == Qt::Key_Slash)
        action = Action::OpenSearch;
#if !defined(AK_OS_MACOS)
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_Tab)
        action = Action::RecentForward;
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && (key_event.key() == Qt::Key_Backtab || key_event.key() == Qt::Key_Tab))
        action = Action::RecentBack;
#endif
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && key_event.key() == Qt::Key_C)
        action = Action::CopyUrl;

    // NB: Accepting the shortcut override keeps Qt from running the menu action bound to the same key, so the key
    //     comes back as a key press, which is where it is acted on.
    // While single keys run commands, the overlay answers every key it has a command for, before any menu shortcut.
    auto is_command_key = isVisible() && !m_is_editing && m_mode != Mode::Switcher && (widget == this || isAncestorOf(widget));
    auto command = is_command_key ? blujay_binding_for(key_event) : Optional<BlujayBinding const&> {};

    if (type == QEvent::ShortcutOverride) {
        if (action != Action::None || command.has_value() || (isVisible() && (widget == this || isAncestorOf(widget)) && is_overlay_key(key_event))) {
            event->accept();
            return true;
        }
        return false;
    }

    switch (action) {
    case Action::Toggle:
        if (!key_event.isAutoRepeat())
            toggle();
        return true;
    case Action::OpenCurrent:
        open(Mode::CurrentTab, Focus::Address);
        return true;
    case Action::OpenSearch:
        open(Mode::Search);
        return true;
    case Action::OpenNew:
        open(Mode::NewTab);
        return true;
#if !defined(AK_OS_MACOS)
    case Action::RecentForward:
        cycle_recent_tabs(1);
        return true;
    case Action::RecentBack:
        cycle_recent_tabs(-1);
        return true;
#endif
    case Action::CopyUrl:
        if (!key_event.isAutoRepeat())
            copy_current_url();
        return true;
    case Action::None:
        break;
    }

    if (!isVisible() || !(widget == this || isAncestorOf(widget)))
        return false;

    if (is_command_key) {
        if (command.has_value()) {
            run_command(*command, modifiers & Qt::ControlModifier);
            return true;
        }
        // A key that has no command does nothing, rather than reaching the page or a menu. Chords with Ctrl, such as
        // Ctrl+Q, still do what they always do.
        return !(modifiers & Qt::ControlModifier);
    }
    return handle_overlay_key(key_event);
}

}
