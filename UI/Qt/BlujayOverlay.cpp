/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/TypeCasts.h>
#include <LibURL/Parser.h>
#include <LibWebView/URL.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace Ladybird {

static constexpr int ROW_KIND_ROLE = Qt::UserRole;
static constexpr int ROW_URL_ROLE = Qt::UserRole + 1;
static constexpr int ROW_TAB_INDEX_ROLE = Qt::UserRole + 2;

// xkb names keys by their evdev code plus 8, so KEY_F18 (188) is 196, whatever the layout makes of it.
static constexpr quint32 XKB_KEYCODE_F18 = 196;

bool BlujayOverlay::is_toggle_key(QKeyEvent const& event)
{
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9 || event.nativeScanCode() == XKB_KEYCODE_F18;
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
    , m_window(window)
{
    setObjectName("BlujayOverlay");
    setAttribute(Qt::WA_StyledBackground, false);
    hide();

    // One column, as wide as the window up to a comfortable reading width, centered.
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(32, 32, 32, 32);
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
    m_back_button = make_button(column, QStringLiteral("←"), tr("Back (Alt+Left)"));
    m_forward_button = make_button(column, QStringLiteral("→"), tr("Forward (Alt+Right)"));
    m_reload_button = make_button(column, QStringLiteral("↻"), tr("Reload (F5)"));
    for (auto* button : { m_back_button, m_forward_button, m_reload_button })
        top_row->addWidget(button);

    m_location = new QLineEdit(column);
    m_location->setObjectName("BlujayLocation");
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
    m_rows->setTextElideMode(Qt::ElideRight);
    m_rows->setIconSize({ 16, 16 });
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

    // NB: Fonts are sized for a full-screen window seen from a desk, and colors come from the palette so that the
    //     overlay follows the system theme.
    setStyleSheet(QStringLiteral(R"(
        #BlujayLocation { font-size: 22px; padding: 10px 14px; border-radius: 10px;
                          border: 2px solid palette(highlight); background: palette(base); }
        #BlujayRows { font-size: 16px; border: none; background: transparent; outline: none; }
        #BlujayRows::item { padding: 7px 10px; border-radius: 8px; }
        #BlujayRows::item:selected { background: palette(highlight); color: palette(highlighted-text); }
        #BlujayHint { color: palette(placeholder-text); }
        QToolButton { font-size: 18px; padding: 6px 12px; border-radius: 8px; }
        QToolButton:hover { background: palette(button); }
        QToolButton:disabled { color: palette(placeholder-text); }
    )"));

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

    connect(m_location, &QLineEdit::textEdited, this, [this] { rebuild_rows(); });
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
    m_toast_label->setStyleSheet(QStringLiteral("#BlujayToast { background: palette(highlight); color: palette(highlighted-text); border-radius: 8px; padding: 6px 12px; }"));
    m_toast_label->hide();
    m_toast_timer = new QTimer(this);
    m_toast_timer->setSingleShot(true);
    m_toast_timer->setInterval(1500);
    connect(m_toast_timer, &QTimer::timeout, this, [this] { hide_toast(); });

    // NB: The filter sees every key before the focused widget or a shortcut does, so the page never gets the toggle key.
    qApp->installEventFilter(this);
    m_window.installEventFilter(this);

    // A window that opens on a blank page has nothing to show but the overlay, whose address field takes the typing.
    QTimer::singleShot(0, this, [this] {
        if (auto* tab = m_window.current_tab(); tab && is_blank(tab->url()))
            open();
    });
}

BlujayOverlay::~BlujayOverlay()
{
    qApp->removeEventFilter(this);
}

void BlujayOverlay::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    auto background = palette().color(QPalette::Window);
    background.setAlphaF(0.96);
    painter.fillRect(rect(), background);
}

void BlujayOverlay::open(Mode mode)
{
    m_mode = mode;
    if (!isVisible()) {
        m_tab_under_overlay = m_window.current_tab();
        if (m_tab_under_overlay)
            m_tab_under_overlay->view().add_floating_surface(*this);
    }

    m_filled_address = mode == Mode::CurrentTab ? address_of(m_tab_under_overlay) : QString {};
    m_location->setText(m_filled_address);
    update_navigation_buttons();
    update_hint();
    rebuild_rows();

    setGeometry(m_window.rect());
    show();
    raise();
    m_location->setFocus(Qt::ShortcutFocusReason);
    m_location->selectAll();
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
    if (m_mode == Mode::Switcher)
        m_hint->setText(tr("Release Ctrl: switch · Tab / Shift+Tab: move · Ctrl+W: close tab · Esc: cancel"));
    else
        m_hint->setText(tr("Enter: go · Ctrl+Enter: new tab · Ctrl+Tab: recent tabs · Ctrl+Shift+C: copy URL · Ctrl+W: close tab · Esc: back to page"));
}

void BlujayOverlay::close()
{
    if (!isVisible())
        return;
    hide();
    if (m_tab_under_overlay)
        m_tab_under_overlay->view().remove_floating_surface(*this);
    m_tab_under_overlay = nullptr;

    if (auto* tab = m_window.current_tab())
        tab->view().setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::edit_address()
{
    open(Mode::CurrentTab);
}

void BlujayOverlay::toggle()
{
    if (is_open())
        close();
    else
        open();
}

void BlujayOverlay::copy_current_url()
{
    auto* tab = m_window.current_tab();
    if (!tab || is_blank(tab->url()))
        return;
    auto url = qstring_from_ak_string(tab->url().serialize());
    QGuiApplication::clipboard()->setText(url);
    show_toast(tr("Copied %1").arg(url));
}

void BlujayOverlay::did_open_background_tab(Tab& tab)
{
    // The tab goes right after the current one in the switcher, so a single Ctrl+Tab gets to it. A later one goes in
    // front of it, as the more recent.
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_recent_tabs.insert(min(static_cast<size_t>(1), m_recent_tabs.size()), QPointer<Tab> { &tab });
    show_toast(tr("Opened ↴"));
}

void BlujayOverlay::show_toast(QString const& message)
{
    hide_toast();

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
    auto has_page = tab && tab->is_loaded() && m_mode == Mode::CurrentTab;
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
    m_rows->clear();

    auto is_switcher = m_mode == Mode::Switcher;
    auto text = is_switcher ? QString {} : m_location->text().trimmed();
    auto current_url = m_tab_under_overlay ? qstring_from_ak_string(m_tab_under_overlay->url().serialize()) : QString {};
    // The address of the page under the overlay, as it was filled in, filters nothing until the user types.
    auto is_filtering = !text.isEmpty() && text != current_url;
    auto filter = is_filtering ? text : QString {};

    auto add_header = [&](QString const& title) {
        auto* item = new QListWidgetItem(title, m_rows);
        item->setFlags(Qt::NoItemFlags);
        auto font = item->font();
        font.setBold(true);
        font.setPointSizeF(font.pointSizeF() * 0.85);
        item->setFont(font);
    };

    if (is_filtering) {
        auto* item = new QListWidgetItem(tr("Go to “%1”").arg(text), m_rows);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Go));
        item->setData(ROW_URL_ROLE, text);
    }

    bool added_open_header = false;
    for (auto* tab : tabs_by_recency()) {
        auto i = m_window.tab_index(tab);
        auto title = tab->title();
        auto url = qstring_from_ak_string(tab->url().serialize());
        if (!matches(filter, title, url))
            continue;
        if (!added_open_header) {
            add_header(is_switcher ? tr("Recent tabs") : tr("Open"));
            added_open_header = true;
        }
        auto label = title.isEmpty() ? url : title;
        if (tab == m_tab_under_overlay)
            label = QStringLiteral("● ") + label;
        auto* item = new QListWidgetItem(tab->favicon(), label, m_rows);
        item->setToolTip(url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::OpenTab));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TAB_INDEX_ROLE, i);
    }

    Vector<std::pair<QString, QString>> bookmarks;
    if (!is_switcher)
        collect_bookmarks(Application::bookmark_store().root_items(), {}, bookmarks);
    bool added_bookmarks_header = false;
    for (auto const& [title, url] : bookmarks) {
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

    // With a filter, Enter takes the first row; without one, it stays on the page under the overlay.
    if (is_filtering) {
        select_row(0);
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
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    }
}

void BlujayOverlay::navigate_to(URL::URL const& url, bool in_new_tab)
{
    auto* tab = m_tab_under_overlay.data();
    close();
    if (in_new_tab || m_mode == Mode::NewTab || !tab) {
        m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        return;
    }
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

void BlujayOverlay::close_selected_tab()
{
    auto* item = m_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab)
        return;
    auto* tab = m_window.tab_at(item->data(ROW_TAB_INDEX_ROLE).toInt());
    if (!tab)
        return;
    // NB: The tab goes once its page agrees to close, which may take a moment or not happen at all, so the overlay
    //     follows along once the tab is gone. A tab that was current makes another one current before that.
    connect(tab, &QObject::destroyed, this, [this] { refresh_after_tab_change(); });
    tab->request_close();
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
        if (m_tab_under_overlay)
            m_tab_under_overlay->view().remove_floating_surface(*this);
        m_tab_under_overlay = current;
        if (current)
            current->view().add_floating_surface(*this);
        // NB: The address filled in was the page's, which would filter the list once it is another page's. What the
        //     user typed stays.
        if (m_mode == Mode::CurrentTab && m_location->text() == m_filled_address) {
            m_filled_address = address_of(current);
            m_location->setText(m_filled_address);
            m_location->selectAll();
        }
        update_navigation_buttons();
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
    m_location->setFocus(Qt::OtherFocusReason);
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
    case Qt::Key_R:
        return modifiers == Qt::ControlModifier;
    case Qt::Key_Left:
    case Qt::Key_Right:
        return modifiers == Qt::AltModifier;
    default:
        return false;
    }
}

bool BlujayOverlay::handle_overlay_key(QKeyEvent& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    auto ctrl = modifiers == Qt::ControlModifier;
    auto alt = modifiers == Qt::AltModifier;

    switch (event.key()) {
    case Qt::Key_Escape:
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
        if (ctrl) {
            close_selected_tab();
            return true;
        }
        break;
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

bool BlujayOverlay::eventFilter(QObject* object, QEvent* event)
{
    if (object == &m_window) {
        if (event->type() == QEvent::Resize && isVisible())
            setGeometry(m_window.rect());
        // The release of Ctrl goes to another window now, so the switcher would never hear it.
        if (event->type() == QEvent::WindowDeactivate && isVisible() && m_mode == Mode::Switcher)
            close();
        return false;
    }

    auto type = event->type();

    // Nothing in the window but the overlay gets the keys while the overlay is up, such as the page that the window
    // gives the focus to when its tabs change.
    if (type == QEvent::FocusIn && isVisible()) {
        if (auto* widget = as_if<QWidget>(object); widget && widget->window() == &m_window && widget != this && !isAncestorOf(widget)) {
            QTimer::singleShot(0, this, [this] {
                if (isVisible())
                    reclaim_focus();
            });
        }
        return false;
    }

    if (type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ShortcutOverride)
        return false;

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != &m_window)
        return false;

    auto& key_event = static_cast<QKeyEvent&>(*event);
    auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);

    if (type == QEvent::KeyRelease) {
        // Letting go of Ctrl picks the tab the switcher shows selected, as letting go of Alt does with Alt+Tab.
        if (key_event.key() == Qt::Key_Control && isVisible() && m_mode == Mode::Switcher) {
            activate_selected_row(false);
            return true;
        }
        return false;
    }

    // Keys that replace what the hidden toolbar did: the toggle key, Ctrl+L to edit the address, Ctrl+T for a new tab.
    enum class Action : u8 {
        None,
        Toggle,
        OpenCurrent,
        OpenNew,
        RecentForward,
        RecentBack,
        CopyUrl,
    };
    auto action = Action::None;
    if (is_toggle_key(key_event))
        action = Action::Toggle;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_L)
        action = Action::OpenCurrent;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_T)
        action = Action::OpenNew;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_Tab)
        action = Action::RecentForward;
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && (key_event.key() == Qt::Key_Backtab || key_event.key() == Qt::Key_Tab))
        action = Action::RecentBack;
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && key_event.key() == Qt::Key_C)
        action = Action::CopyUrl;

    // NB: Accepting the shortcut override keeps Qt from running the menu action bound to the same key, so the key
    //     comes back as a key press, which is where it is acted on.
    if (type == QEvent::ShortcutOverride) {
        if (action != Action::None || (isVisible() && object == m_location && is_overlay_key(key_event))) {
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
        open(Mode::CurrentTab);
        return true;
    case Action::OpenNew:
        open(Mode::NewTab);
        return true;
    case Action::RecentForward:
        cycle_recent_tabs(1);
        return true;
    case Action::RecentBack:
        cycle_recent_tabs(-1);
        return true;
    case Action::CopyUrl:
        if (!key_event.isAutoRepeat())
            copy_current_url();
        return true;
    case Action::None:
        break;
    }

    if (isVisible() && object == m_location)
        return handle_overlay_key(key_event);
    return false;
}

}
