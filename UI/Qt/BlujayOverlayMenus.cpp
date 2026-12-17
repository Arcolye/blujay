/*
 * Blujay: themed row and header context menus for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibURL/Parser.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>
#include <QLineEdit>
#include <QListWidgetItem>
#include <QMenu>
#include <QPalette>
#include <QTimer>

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

void BlujayOverlay::show_row_context_menu(Pane pane, QListWidgetItem& item, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;
    if (m_inline_edit_kind != InlineEditKind::None)
        commit_inline_edit();

    set_active_pane(pane, false);
    auto* list = list_for_pane(pane);
    list->setCurrentItem(&item);
    sync_location_to_selection();

    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    auto* menu = create_overlay_menu();

    switch (kind) {
    case RowKind::OpenTab: {
        auto* tab = tab_from_item(&item);
        if (!tab) {
            menu->deleteLater();
            return;
        }
        bool has_children = nested_tabs_enabled() && m_tab_tree.has_children(tab);
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();

        if (tab->is_loaded()) {
            connect(menu->addAction(tr("Reload")), &QAction::triggered, this, [this] { reload_selected_tab(false); });
            connect(menu->addAction(tr("Hard Reload")), &QAction::triggered, this, [this] { reload_selected_tab(true); });
        }
        connect(menu->addAction(tr("Edit Address")), &QAction::triggered, this, [this] { start_editing(Mode::CurrentTab, true); });
        connect(menu->addAction(tr("Rename Tab…")), &QAction::triggered, this, [this] { rename_selected_item(); });

        if (!m_task_scope_folder_id.has_value()) {
            connect(menu->addAction(has_children ? tr("Step Into Branch") : tr("Move Into Desk Folder")), &QAction::triggered, this, [this] {
                step_into_selected_task();
            });
        }
        if (has_children) {
            connect(menu->addAction(is_collapsed ? tr("Expand Children") : tr("Collapse Children")), &QAction::triggered, this, [this] {
                toggle_collapse_selected();
            });
        }

        auto tab_mode = mode_of_tab(tab);
        if (tab_mode == BlujayTabTree::FolderMode::Default && !is_blank_url(tab->url())) {
            auto tab_url = tab->url();
            connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, tab_url] {
                open_url_in_private_tab(tab_url);
            });
            connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, tab_url] {
                open_url_in_isolated_tab(tab_url);
            });
        }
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
            connect(menu->addAction(is_muted ? tr("Unmute Tab") : tr("Mute Tab")), &QAction::triggered, this, [this] {
                toggle_mute_selected_tab();
            });
        }
        connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });

        menu->addSeparator();
        connect(menu->addAction(tr("Close Tab")), &QAction::triggered, this, [this] { close_selected_tab(); });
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
        connect(menu->addAction(tr("Step Into Folder")), &QAction::triggered, this, [this] { step_into_selected_task(); });
        connect(menu->addAction(is_collapsed ? tr("Expand Folder") : tr("Collapse Folder")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            start_new_folder_edit(Pane::Desk, folder_id);
        });
        connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(own_mode == target_mode);
            connect(action, &QAction::triggered, this, [this, folder_id, target_mode] {
                set_desk_folder_mode(folder_id, target_mode);
            });
        };
        if (parent_effective_mode == BlujayTabTree::FolderMode::Private) {
            add_mode_choice(tr("Inherit (Private)"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Private (Separate Session)"), BlujayTabTree::FolderMode::Private);
        } else if (parent_effective_mode == BlujayTabTree::FolderMode::Isolated) {
            add_mode_choice(tr("Inherit (Isolated)"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Isolated (Separate Cookies)"), BlujayTabTree::FolderMode::Isolated);
            add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        } else {
            add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
            add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        }
        if (effective_mode != BlujayTabTree::FolderMode::Default) {
            if (auto key = m_tab_tree.folder_session_key(folder_id); key.has_value() && !key->is_empty()) {
                auto priv = effective_mode == BlujayTabTree::FolderMode::Private ? WebView::IsPrivate::Yes : WebView::IsPrivate::No;
                connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, priv, key = *key] {
                    clear_session_site_data(priv, key, tr("Cleared folder cookies & site data"));
                });
            }
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Save Folder to Shelf")), &QAction::triggered, this, [this] { save_selected_to_shelf(false); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Close Folder")), &QAction::triggered, this, [this] { close_selected_tab(); });
        if (effective_mode == BlujayTabTree::FolderMode::Default) {
            connect(menu->addAction(tr("Close & Erase History")), &QAction::triggered, this, [this, folder_id] {
                close_desk_folder_and_erase_history(folder_id);
            });
        }
        break;
    }
    case RowKind::Bookmark: {
        auto bookmark_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto direct_session = m_shelf_folder_sessions.get(bookmark_id).value_or(ShelfFolderSession {});
        auto bookmark_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString()));
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (bookmark_url.has_value()) {
            connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, url = *bookmark_url] {
                open_url_in_private_tab(url);
            });
            connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, url = *bookmark_url] {
                open_url_in_isolated_tab(url);
            });
        }
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(direct_session.mode == target_mode);
            connect(action, &QAction::triggered, this, [this, bookmark_id, target_mode] {
                set_shelf_item_mode(bookmark_id, target_mode, false);
            });
        };
        add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
        add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
        add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        if (direct_session.mode == BlujayTabTree::FolderMode::Isolated && direct_session.container_id.has_value() && !direct_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *direct_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared container cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove from Shelf")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::ShelfFolder: {
        auto folder_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto direct_session = m_shelf_folder_sessions.get(folder_id).value_or(ShelfFolderSession {});
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
        connect(menu->addAction(tr("Open All Tabs")), &QAction::triggered, this, [this, folder_id] {
            open_shelf_folder_all(folder_id);
        });
        connect(menu->addAction(is_collapsed ? tr("Expand Folder") : tr("Collapse Folder")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            m_inline_edit_desk_parent_folder_id.clear();
            m_inline_edit_parent_folder_id = folder_id;
            set_inline_edit_mode(BlujayTabTree::FolderMode::Default);
            m_inline_edit->setPlaceholderText(tr("Folder name (Tab to switch mode)"));
            start_inline_edit(InlineEditKind::NewShelfFolder, tr("New Shelf subfolder:"), {});
        });
        connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(direct_session.mode == target_mode);
            connect(action, &QAction::triggered, this, [this, folder_id, target_mode] {
                set_shelf_item_mode(folder_id, target_mode, true);
            });
        };
        add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
        add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
        add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        if (direct_session.mode == BlujayTabTree::FolderMode::Isolated && direct_session.container_id.has_value() && !direct_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *direct_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared container cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove Folder")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::History:
    case RowKind::SearchSuggestion:
    case RowKind::Go: {
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (kind == RowKind::History) {
            if (auto history_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString())); history_url.has_value()) {
                connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, url = *history_url] {
                    open_url_in_private_tab(url);
                });
                connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, url = *history_url] {
                    open_url_in_isolated_tab(url);
                });
            }
            menu->addSeparator();
            connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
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
        commit_inline_edit();

    set_active_pane(pane, false);
    auto* menu = create_overlay_menu();

    if (pane == Pane::Desk) {
        connect(menu->addAction(tr("New Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false);
        });
        connect(menu->addAction(tr("New Private Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Private);
        });
        if (!is_in_private_scope()) {
            connect(menu->addAction(tr("New Isolated Tab")), &QAction::triggered, this, [this] {
                set_active_pane(Pane::Desk, false);
                start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Isolated);
            });
        }
        connect(menu->addAction(m_task_scope_folder_id.has_value() ? tr("New Subfolder…") : tr("New Folder…")), &QAction::triggered, this, [this] {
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
        connect(menu->addAction(tr("Paste URL / Import Markdown")), &QAction::triggered, this, [this] {
            paste_into_address();
        });
        if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
            menu->addSeparator();
            connect(menu->addAction(tr("Step Out to Desk")), &QAction::triggered, this, [this] { step_out_of_task(); });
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
        connect(menu->addAction(tr("New Folder…")), &QAction::triggered, this, [this] {
            start_new_folder_edit(Pane::Shelf);
        });
        menu->addSeparator();
        connect(menu->addAction(tr("Export All as Markdown")), &QAction::triggered, this, [this] { export_markdown_to_clipboard(); });
        connect(menu->addAction(tr("Save Markdown to File…")), &QAction::triggered, this, [this] { save_markdown_to_file(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Open Bookmarks Library")), &QAction::triggered, this, [this] { open_page("about:bookmarks"sv); });
    }

    menu->popup(global_pos);
}

}
