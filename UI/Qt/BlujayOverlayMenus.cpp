/*
 * Blujay: themed row and header context menus for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibURL/Parser.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ContextMenus.h>
#include <UI/Qt/ExtensionPopover.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>
#include <QListWidgetItem>
#include <QMenu>
#include <QPalette>
#include <QTimer>
#include <QToolButton>

namespace Ladybird {

QMenu* BlujayOverlay::create_overlay_menu()
{
    if (m_context_menu)
        m_context_menu->close();

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto menu_bg = m_colors.field_background.isValid() ? m_colors.field_background : palette().color(QPalette::Base);
    menu_bg.setAlpha(248);
    auto menu_border = blujay_with_alpha(m_colors.field_border.isValid() ? m_colors.field_border : palette().color(QPalette::Mid), 0.85);
    auto item_hover = m_colors.selection.isValid() ? m_colors.selection : palette().color(QPalette::Highlight);
    auto item_hover_text = m_colors.selection_text.isValid() ? m_colors.selection_text : palette().color(QPalette::HighlightedText);
    auto separator_color = blujay_with_alpha(m_colors.guide.isValid() ? m_colors.guide : palette().color(QPalette::Mid), 0.30);

    menu->setStyleSheet(QStringLiteral(R"(
        QMenu {
            background: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 10px;
            padding: 5px;
            font-size: 13px;
        }
        QMenu::item {
            padding: 6px 14px;
            border-radius: 6px;
        }
        QMenu::item:selected {
            background: %4;
            color: %5;
        }
        QMenu::item:disabled {
            color: %6;
        }
        QMenu::separator {
            height: 1px;
            background: %7;
            margin: 5px 8px;
        }
    )")
                            .arg(blujay_qss_color(menu_bg), blujay_qss_color(m_colors.text), blujay_qss_color(menu_border),
                                blujay_qss_color(item_hover), blujay_qss_color(item_hover_text), blujay_qss_color(m_colors.muted_text),
                                blujay_qss_color(separator_color)));

    connect(menu, &QMenu::aboutToHide, this, [this] {
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && m_inline_edit_kind == InlineEditKind::None)
                reclaim_focus();
        });
    });

    m_context_menu = menu;
    return menu;
}

void BlujayOverlay::add_new_tab_actions(QMenu& menu)
{
    connect(menu.addAction(tr("New Tab")), &QAction::triggered, this, [this] {
        set_active_pane(Pane::Desk, false);
        start_editing(Mode::NewTab, false);
    });
    connect(menu.addAction(tr("New Private Tab")), &QAction::triggered, this, [this] {
        set_active_pane(Pane::Desk, false);
        start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Private);
    });
    if (!is_in_private_scope()) {
        connect(menu.addAction(tr("New Isolated Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Isolated);
        });
    }
}

void BlujayOverlay::add_open_in_mode_actions(QMenu& menu, URL::URL const& url)
{
    connect(menu.addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, url] {
        open_url_in_session_mode(url, BlujayTabTree::FolderMode::Private);
    });
    connect(menu.addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, url] {
        open_url_in_session_mode(url, BlujayTabTree::FolderMode::Isolated);
    });
}

void BlujayOverlay::show_extensions_menu()
{
    if (m_mode == Mode::Switcher || !m_extensions_button)
        return;

    auto* menu = create_overlay_menu();
    auto* target_tab = extension_target_tab();
    auto tab_id = (target_tab && target_tab->is_loaded()) ? Optional<u64> { target_tab->view().view_id() } : Optional<u64> {};
    auto tab_is_private = target_tab ? target_tab->is_private() : m_window.is_private();
    auto icon_color = m_colors.text.isValid() ? m_colors.text : palette().color(QPalette::ButtonText);

    auto const& actions = extension_actions();
    if (tab_is_private == WebView::IsPrivate::Yes && !any_of(actions, [](auto const& action) { return action.runs_in_private_windows; })) {
        auto* note = menu->addAction(tr("Extensions are off in Private tabs"));
        note->setEnabled(false);
        menu->addSeparator();
    }

    bool has_rows = false;
    bool has_pinnable = false;
    for (auto const& action : actions) {
        if (!action.is_sidebar)
            has_pinnable = true;
        if (action.pinned && !action.is_sidebar)
            continue;
        auto const& state = extension_action_state(action, tab_id);
        if (action.is_page_action && !state.enabled)
            continue;

        bool runs_in_tab = tab_is_private == WebView::IsPrivate::No || action.runs_in_private_windows;
        bool can_open = state.enabled && runs_in_tab;
        auto icon = icon_of_extension_action(state);
        if (icon.isNull())
            icon = create_chrome_icon(ChromeIcon::Extensions, icon_color);
        if (!can_open)
            icon = QIcon(icon.pixmap(TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE, QIcon::Disabled));
        icon = icon_with_extension_badge(icon, state, TOOLBAR_ICON_SIZE, palette());

        auto name = escape_ampersands(qstring_from_ak_string(action.display_name));
        auto label = action.is_sidebar ? tr("Toggle %1 Sidebar").arg(name) : name;
        auto* row = menu->addAction(icon, label);
        row->setEnabled(can_open);
        connect(row, &QAction::triggered, this, [this, extension_id = action.extension_id, sidebar = action.is_sidebar] {
            click_extension_action(extension_id, sidebar);
        });
        has_rows = true;
    }

    if (has_rows)
        menu->addSeparator();

    if (has_pinnable) {
        auto* pin_menu = menu->addMenu(tr("Pin to Overlay"));
        for (auto const& action : actions) {
            if (action.is_sidebar)
                continue;
            auto name = escape_ampersands(qstring_from_ak_string(action.display_name));
            auto* pin_action = pin_menu->addAction(name);
            pin_action->setCheckable(true);
            pin_action->setChecked(action.pinned);
            connect(pin_action, &QAction::triggered, this, [extension_id = action.extension_id, next_pinned = !action.pinned] {
                HubConnection::the().async_set_extension_pinned(extension_id, next_pinned);
            });
        }
        menu->addSeparator();
    }

    connect(menu->addAction(tr("Manage Extensions")), &QAction::triggered, this, [this] {
        open_page("about:extensions"sv);
    });

    // Pop upward above the footer puzzle button so the menu opens neatly into the overlay.
    menu->adjustSize();
    auto hint = menu->sizeHint();
    auto pos = m_extensions_button->mapToGlobal(QPoint(m_extensions_button->width() - hint.width(), -hint.height() - 4));
    menu->popup(pos);
}

void BlujayOverlay::show_extension_button_menu(String const& extension_id, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;

    auto* menu = create_overlay_menu();
    auto* target_tab = extension_target_tab();
    auto tab_is_private = target_tab ? target_tab->is_private() : m_window.is_private();

    connect(menu->addAction(tr("Unpin")), &QAction::triggered, this, [extension_id] {
        HubConnection::the().async_set_extension_pinned(extension_id, false);
    });

    auto has_options_page = any_of(extension_actions(), [&](auto const& action) {
        return action.extension_id == extension_id
            && action.has_options_page
            && (tab_is_private == WebView::IsPrivate::No || action.runs_in_private_windows);
    });
    if (has_options_page && target_tab && target_tab->is_loaded()) {
        connect(menu->addAction(tr("Options")), &QAction::triggered, this, [this, extension_id] {
            auto* tab = extension_target_tab();
            if (!tab || !tab->is_loaded())
                return;
            auto view_id = tab->view().view_id();
            close();
            HubConnection::the().async_open_extension_options_page(view_id, extension_id);
        });
    }

    if (target_tab && target_tab->is_loaded()) {
        auto view_id = target_tab->view().view_id();
        auto extension_menus = HubConnection::the().extension_button_menu_items(view_id, extension_id);
        if (!extension_menus.is_empty()) {
            menu->addSeparator();
            auto before_count = menu->actions().size();
            for (auto const& extension_menu : extension_menus)
                add_extension_menu_items(*menu, view_id, extension_menu.items);
            auto all_actions = menu->actions();
            auto connect_close = [&](auto& self, QList<QAction*> const& actions, qsizetype start_index) -> void {
                for (qsizetype i = start_index; i < actions.size(); ++i) {
                    if (auto* sub = actions[i]->menu())
                        self(self, sub->actions(), 0);
                    else
                        connect(actions[i], &QAction::triggered, this, [this] { close(); });
                }
            };
            connect_close(connect_close, all_actions, before_count);
        }
    }

    menu->addSeparator();
    connect(menu->addAction(tr("Manage Extensions")), &QAction::triggered, this, [this] {
        open_page("about:extensions"sv);
    });

    menu->popup(global_pos);
}

void BlujayOverlay::show_row_context_menu(Pane pane, QListWidgetItem& item, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;
    if (m_inline_edit_kind != InlineEditKind::None)
        commit_inline_edit(true);

    set_active_pane(pane, false);
    auto* list = list_for_pane(pane);
    list->setCurrentItem(&item);
    sync_location_to_selection();

    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    auto* menu = create_overlay_menu();

    auto add_mode_menu = [&](BlujayTabTree::FolderMode parent_effective_mode, BlujayTabTree::FolderMode own_mode, auto&& on_select) {
        auto* mode_menu = menu->addMenu(tr("Mode"));
        for (auto const& choice : allowed_folder_mode_choices(parent_effective_mode)) {
            auto* action = mode_menu->addAction(choice.menu_label);
            action->setCheckable(true);
            action->setChecked(own_mode == choice.mode);
            connect(action, &QAction::triggered, this, [on_select, target_mode = choice.mode] {
                on_select(target_mode);
            });
        }
    };

    if (!tabs_sharing_display_in_row(item).is_empty()) {
        connect(menu->addAction(tr("Stop Sharing")), &QAction::triggered, this, [this] {
            if (auto* selected = m_desk_rows->currentItem())
                stop_sharing_display_in_row(*selected);
        });
        menu->addSeparator();
    }

    switch (kind) {
    case RowKind::OpenTab: {
        auto* tab = tab_from_item(&item);
        if (!tab) {
            menu->deleteLater();
            return;
        }
        bool has_children = m_tab_tree.has_children(tab);
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();

        if (tab->is_loaded()) {
            connect(menu->addAction(tr("Reload")), &QAction::triggered, this, [this] { reload_selected_tab(false); });
            connect(menu->addAction(tr("Hard Reload")), &QAction::triggered, this, [this] { reload_selected_tab(true); });
        }
        connect(menu->addAction(tr("Edit Address")), &QAction::triggered, this, [this] { start_editing(Mode::CurrentTab, true); });
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });

        auto enclosing_folder = m_tab_tree.folder_of(tab);
        if (can_promote_tab_to_folder(tab, false)) {
            auto promote_label = enclosing_folder.has_value()
                ? (has_children ? tr("Move Branch Into Subfolder") : tr("Move Into Subfolder"))
                : (has_children ? tr("Move Branch Into Desk Folder") : tr("Move Into Desk Folder"));
            connect(menu->addAction(promote_label), &QAction::triggered, this, [this, tab_ptr = QPointer<Tab>(tab)] {
                if (tab_ptr && is_live_desk_tab(tab_ptr))
                    promote_tab_to_folder(tab_ptr, false);
            });
        }
        if (has_children) {
            connect(menu->addAction(is_collapsed ? tr("Expand Children") : tr("Collapse Children")), &QAction::triggered, this, [this] {
                toggle_collapse_selected();
            });
        }

        auto tab_mode = mode_of_tab(tab);
        if (tab_mode == BlujayTabTree::FolderMode::Default && !is_blank_url(tab->url()))
            add_open_in_mode_actions(*menu, tab->url());
        if (tab_mode != BlujayTabTree::FolderMode::Default && tab->session_key().has_value() && !tab->session_key()->is_empty()) {
            auto key = *tab->session_key();
            auto priv = tab->is_private();
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, priv, key] {
                clear_session_site_data(priv, key, tr("Cleared cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Save to Shelf")), &QAction::triggered, this, [this] { save_selected_to_shelf(false); });
        if (has_children)
            connect(menu->addAction(tr("Save Branch as Shelf Folder")), &QAction::triggered, this, [this] { save_selected_to_shelf(true); });
        if (tab->is_loaded()) {
            bool is_muted = tab->view().page_mute_state() == Web::HTML::MuteState::Muted;
            connect(menu->addAction(is_muted ? tr("Unmute") : tr("Mute")), &QAction::triggered, this, [this] {
                toggle_mute_selected_tab();
            });
        }
        connect(menu->addAction(tr("Copy Address")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });

        menu->addSeparator();
        connect(menu->addAction(tr("Close")), &QAction::triggered, this, [this] { close_selected_tab(); });
        if (tab_mode == BlujayTabTree::FolderMode::Default && !is_blank_url(tab->url())) {
            QPointer<Tab> tab_ptr = tab;
            connect(menu->addAction(tr("Close & Erase History")), &QAction::triggered, this, [this, tab_ptr] {
                if (tab_ptr)
                    close_tab_and_erase_history(tab_ptr);
            });
        }
        if (has_children)
            connect(menu->addAction(tr("Close Tab & Children")), &QAction::triggered, this, [this] { close_selected_branch(); });
        break;
    }
    case RowKind::DeskFolder: {
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(item.data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
        auto own_mode = m_tab_tree.own_folder_mode(folder_id);
        auto effective_mode = m_tab_tree.folder_mode(folder_id);
        auto parent_folder_id = m_tab_tree.parent_folder_of(folder_id);
        auto parent_effective_mode = parent_folder_id.has_value() ? m_tab_tree.folder_mode(*parent_folder_id) : BlujayTabTree::FolderMode::Default;
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
        connect(menu->addAction(tr("Step Into")), &QAction::triggered, this, [this] { step_into_selected_folder(); });
        connect(menu->addAction(is_collapsed ? tr("Expand") : tr("Collapse")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            start_new_folder_edit(Pane::Desk, folder_id);
        });
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        add_mode_menu(parent_effective_mode, own_mode, [this, folder_id](BlujayTabTree::FolderMode target_mode) {
            set_desk_folder_mode(folder_id, target_mode);
        });
        if (effective_mode != BlujayTabTree::FolderMode::Default) {
            if (auto key = m_tab_tree.folder_session_key(folder_id); key.has_value() && !key->is_empty()) {
                auto priv = effective_mode == BlujayTabTree::FolderMode::Private ? WebView::IsPrivate::Yes : WebView::IsPrivate::No;
                connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, priv, key = *key] {
                    clear_session_site_data(priv, key, tr("Cleared cookies & site data"));
                });
            }
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Save to Shelf")), &QAction::triggered, this, [this] { save_selected_to_shelf(false); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Close")), &QAction::triggered, this, [this] { close_selected_tab(); });
        if (effective_mode == BlujayTabTree::FolderMode::Default) {
            connect(menu->addAction(tr("Close & Erase History")), &QAction::triggered, this, [this, folder_id] {
                close_desk_folder_and_erase_history(folder_id);
            });
        }
        break;
    }
    case RowKind::Bookmark: {
        auto bookmark_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto parent_folder_id = parent_shelf_folder_id_of(bookmark_id);
        auto parent_effective_mode = parent_folder_id.has_value() ? shelf_item_session(*parent_folder_id).mode : BlujayTabTree::FolderMode::Default;
        auto direct_session = m_shelf_item_sessions.get(bookmark_id).value_or(ShelfItemSession {});
        auto own_mode = clamp_child_folder_mode(parent_effective_mode, direct_session.mode);
        auto effective_session = shelf_item_session(bookmark_id);
        auto bookmark_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString()));
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (bookmark_url.has_value())
            add_open_in_mode_actions(*menu, *bookmark_url);
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        connect(menu->addAction(tr("Edit Address…")), &QAction::triggered, this, [this] { edit_selected_shelf_item_address(); });
        menu->addSeparator();
        add_mode_menu(parent_effective_mode, own_mode, [this, bookmark_id](BlujayTabTree::FolderMode target_mode) {
            set_shelf_item_mode(bookmark_id, target_mode, false);
        });
        if (effective_session.mode == BlujayTabTree::FolderMode::Isolated && effective_session.container_id.has_value() && !effective_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *effective_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Copy Address")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::ShelfFolder: {
        auto folder_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto parent_folder_id = parent_shelf_folder_id_of(folder_id);
        auto parent_effective_mode = parent_folder_id.has_value() ? shelf_item_session(*parent_folder_id).mode : BlujayTabTree::FolderMode::Default;
        auto direct_session = m_shelf_item_sessions.get(folder_id).value_or(ShelfItemSession {});
        auto own_mode = clamp_child_folder_mode(parent_effective_mode, direct_session.mode);
        auto effective_session = shelf_item_session(folder_id);
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
        connect(menu->addAction(tr("Open All")), &QAction::triggered, this, [this, folder_id] {
            open_shelf_folder_all(folder_id);
        });
        connect(menu->addAction(is_collapsed ? tr("Expand") : tr("Collapse")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            start_new_folder_edit(Pane::Shelf, {}, folder_id);
        });
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        add_mode_menu(parent_effective_mode, own_mode, [this, folder_id](BlujayTabTree::FolderMode target_mode) {
            set_shelf_item_mode(folder_id, target_mode, true);
        });
        if (effective_session.mode == BlujayTabTree::FolderMode::Isolated && effective_session.container_id.has_value() && !effective_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *effective_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Import into Folder…")), &QAction::triggered, this, [this, folder_id] {
            import_shelf_from_file(folder_id);
        });
        auto* export_menu = menu->addMenu(tr("Export"));
        connect(export_menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        connect(export_menu->addAction(tr("Save as Markdown…")), &QAction::triggered, this, [this, folder_id] {
            save_shelf_markdown_to_file(folder_id);
        });
        connect(export_menu->addAction(tr("Save as Bookmarks HTML…")), &QAction::triggered, this, [this, folder_id] {
            export_shelf_as_bookmarks_html(folder_id);
        });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::History:
    case RowKind::SearchSuggestion:
    case RowKind::Go: {
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (kind == RowKind::History) {
            if (auto history_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString())); history_url.has_value())
                add_open_in_mode_actions(*menu, *history_url);
            menu->addSeparator();
            connect(menu->addAction(tr("Copy Address")), &QAction::triggered, this, [this] { copy_selected_url(); });
        }
        break;
    }
    }

    if (menu->isEmpty()) {
        menu->deleteLater();
        return;
    }
    menu->popup(global_pos);
}

void BlujayOverlay::show_header_context_menu(Pane pane, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;
    if (m_inline_edit_kind != InlineEditKind::None)
        commit_inline_edit(true);

    set_active_pane(pane, false);
    auto* menu = create_overlay_menu();

    if (pane == Pane::Desk) {
        add_new_tab_actions(*menu);
        connect(menu->addAction(m_scoped_desk_folder_id.has_value() ? tr("New Subfolder…") : tr("New Folder…")), &QAction::triggered, this, [this] {
            start_new_folder_edit(Pane::Desk);
        });
        connect(menu->addAction(tr("New Private Folder")), &QAction::triggered, this, [this] {
            create_new_private_folder();
        });
        menu->addSeparator();
        auto* undo_action = menu->addAction(tr("Undo"));
        undo_action->setEnabled(!m_undo_stack.is_empty() || m_window.session().has_closed_units());
        connect(undo_action, &QAction::triggered, this, [this] { undo(); });
        auto* reopen_action = menu->addAction(tr("Reopen Closed Tab"));
        reopen_action->setEnabled(m_window.session().has_closed_units());
        connect(reopen_action, &QAction::triggered, this, [this] {
            close();
            Application::the().reopen_recently_closed_tab(&m_window);
        });
        connect(menu->addAction(tr("Paste Address / Import Markdown")), &QAction::triggered, this, [this] {
            paste_into_address();
        });
        if (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
            menu->addSeparator();
            connect(menu->addAction(tr("Step Out")), &QAction::triggered, this, [this] { step_out_of_folder(); });
            connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] {
                if (m_desk_header && m_desk_header->on_scope_clicked)
                    m_desk_header->on_scope_clicked();
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Export All as Markdown")), &QAction::triggered, this, [this] { export_markdown_to_clipboard(); });
        connect(menu->addAction(tr("Save Markdown to File…")), &QAction::triggered, this, [this] { save_markdown_to_file(); });
        menu->addSeparator();
        connect(menu->addAction(tr("New Window")), &QAction::triggered, this, [this] {
            close();
            Application::the().open_new_window(WebView::IsPrivate::No);
        });
    } else {
        connect(menu->addAction(is_shelf_compact() ? tr("Expand Shelf") : tr("Collapse Shelf")), &QAction::triggered, this, [this] {
            toggle_shelf_collapsed();
        });
        menu->addSeparator();
        connect(menu->addAction(tr("New Folder…")), &QAction::triggered, this, [this] {
            start_new_folder_edit(Pane::Shelf);
        });
        menu->addSeparator();
        auto* import_menu = menu->addMenu(tr("Import"));
        connect(import_menu->addAction(tr("From Another Browser…")), &QAction::triggered, this, [this] {
            open_page("about:import"sv);
        });
        import_menu->addSeparator();
        connect(import_menu->addAction(tr("From File (HTML / Markdown)…")), &QAction::triggered, this, [this] {
            import_shelf_from_file();
        });
        connect(import_menu->addAction(tr("From Clipboard (Markdown)")), &QAction::triggered, this, [this] {
            import_shelf_from_clipboard_markdown();
        });
        auto* export_menu = menu->addMenu(tr("Export"));
        connect(export_menu->addAction(tr("Shelf as Bookmarks HTML…")), &QAction::triggered, this, [this] {
            export_shelf_as_bookmarks_html();
        });
        connect(export_menu->addAction(tr("Shelf as Markdown…")), &QAction::triggered, this, [this] {
            save_shelf_markdown_to_file();
        });
        connect(export_menu->addAction(tr("Copy Shelf as Markdown")), &QAction::triggered, this, [this] {
            copy_shelf_as_markdown();
        });
        export_menu->addSeparator();
        connect(export_menu->addAction(tr("Desk & Shelf as Markdown")), &QAction::triggered, this, [this] {
            export_markdown_to_clipboard();
        });
        connect(export_menu->addAction(tr("Save Desk & Shelf to File…")), &QAction::triggered, this, [this] {
            save_markdown_to_file();
        });
    }

    menu->popup(global_pos);
}

}
