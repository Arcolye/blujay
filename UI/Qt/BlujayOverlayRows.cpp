/*
 * Blujay: Desk & Shelf row construction, filtering, and autocomplete integration.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ByteString.h>
#include <AK/HashTable.h>
#include <AK/QuickSort.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/AutocompleteService.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayAutocomplete.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QDate>
#include <QIcon>
#include <QListWidgetItem>
#include <QPixmap>
#include <QSet>
#include <QTimer>

namespace Ladybird {

static constexpr int MAX_OVERLAY_SEARCH_SUGGESTIONS = 3;

static QIcon icon_from_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    QPixmap pixmap;
    if (!pixmap.loadFromData(png->data(), png->size(), "PNG"))
        return {};
    return QIcon { pixmap };
}

static bool matches(QString const& needle, QString const& title, QString const& url)
{
    if (needle.isEmpty())
        return true;
    for (auto const& word : needle.split(' ', Qt::SkipEmptyParts)) {
        if (!title.contains(word, Qt::CaseInsensitive) && !url.contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

static int first_selectable_row(QListWidget const* list)
{
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->flags() & Qt::ItemIsSelectable)
            return i;
    }
    return -1;
}

// Collects the favicons shown on a collapsed row, with one for each site, as more of the same say nothing new.
class ContentIcons {
public:
    bool is_full() const { return m_icons.size() >= MAX_CONTENT_ICONS; }

    template<typename GetIcon>
    void add(URL::URL const& url, GetIcon get_icon)
    {
        m_has_any_page = true;
        auto url_string = url.serialize();
        auto site = url.host().has_value() ? ByteString::formatted("{}", url.serialized_host()) : url_string.to_byte_string();
        if (site.is_empty())
            site = url_string.to_byte_string();
        else if (site.starts_with("www."sv))
            site = site.substring(4);
        if (is_full() || m_sites.contains(site))
            return;
        QIcon icon = get_icon();
        if (icon.isNull())
            return;
        m_sites.set(site);
        m_icons.append(icon);
    }

    QList<QIcon> take()
    {
        // Without a single favicon, one globe still tells that there's something inside.
        if (m_icons.isEmpty() && m_has_any_page)
            m_icons.append(QIcon {});
        return AK::move(m_icons);
    }

private:
    QList<QIcon> m_icons;
    HashTable<ByteString> m_sites;
    bool m_has_any_page { false };
};

static QString label_for_desk_age(BlujayOverlay::DeskAge age)
{
    switch (age) {
    case BlujayOverlay::DeskAge::Today:
        return BlujayOverlay::tr("Today");
    case BlujayOverlay::DeskAge::Yesterday:
        return BlujayOverlay::tr("Yesterday");
    case BlujayOverlay::DeskAge::PastWeek:
        return BlujayOverlay::tr("Past week");
    case BlujayOverlay::DeskAge::PastMonth:
        return BlujayOverlay::tr("Past month");
    case BlujayOverlay::DeskAge::Earlier:
        return BlujayOverlay::tr("Earlier");
    }
    VERIFY_NOT_REACHED();
}

Optional<UnixDateTime> BlujayOverlay::last_used_in_desk_entry(BlujayTabTree::DeskEntry const& entry, ReadonlySpan<void*> live_tabs) const
{
    auto tabs = entry.kind == BlujayTabTree::DeskEntry::Kind::Folder
        ? m_tab_tree.folder_tabs_preorder(entry.folder_id, live_tabs)
        : m_tab_tree.subtree_preorder(entry.tab, live_tabs);
    Optional<UnixDateTime> newest;
    for (auto* raw_tab : tabs) {
        auto last_used = effective_last_used(*static_cast<Tab*>(raw_tab));
        if (last_used.has_value() && (!newest.has_value() || *last_used > *newest))
            newest = last_used;
    }
    return newest;
}

void BlujayOverlay::query_history()
{
    auto text = m_location->text().trimmed();
    if (m_mode == Mode::Switcher || text.isEmpty()) {
        m_autocomplete->cancel_pending_query();
        m_private_autocomplete->cancel_pending_query();
        m_history.clear();
        m_search_suggestions.clear();
        m_history_query.clear();
        m_pending_history_query.clear();
        return;
    }
    m_autocomplete->cancel_pending_query();
    m_private_autocomplete->cancel_pending_query();
    m_pending_history_query = text;
    active_autocomplete().query_autocomplete_engine(++m_history_query_id, ak_string_from_qstring(text), WebView::default_autocomplete_suggestion_limit);
}

void BlujayOverlay::did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion> suggestions, bool include_search_suggestions)
{
    // NB: Matches for typing that has changed since are dropped; the ones for the newest typing are on their way.
    if (query_id != m_history_query_id)
        return;

    auto partition = partition_blujay_autocomplete_suggestions(
        ak_string_from_qstring(m_pending_history_query),
        suggestions.span(),
        include_search_suggestions);

    m_history.clear();
    m_history.ensure_capacity(partition.history.size());
    for (auto& match : partition.history) {
        m_history.append({
            .title = qstring_from_ak_string(match.title),
            .url = qstring_from_ak_string(match.url),
            .icon = icon_from_png(match.favicon_png),
            .can_be_automatically_selected = match.can_be_automatically_selected,
            .is_internal_page = match.is_internal_page,
        });
    }

    m_search_suggestions.clear();
    m_search_suggestions.ensure_capacity(partition.search_suggestions.size());
    for (auto const& suggestion : partition.search_suggestions)
        m_search_suggestions.append(qstring_from_ak_string(suggestion.query));

    m_history_query = m_pending_history_query;

    if (isVisible()) {
        if (m_is_editing && !m_selection_manually_moved_for_query)
            rebuild_rows();
        else
            rebuild_rows_keeping_current_item();
    }
}

void BlujayOverlay::record_overlay_engagement(QString const& typed_input, u8 pick_kind, StringView destination)
{
    if (!m_is_editing || m_mode == Mode::Switcher || is_private_context())
        return;
    auto trimmed = typed_input.trimmed();
    if (trimmed.isEmpty() || trimmed == m_filled_address)
        return;
    if (auto engagement = make_blujay_overlay_engagement(ak_string_from_qstring(trimmed), static_cast<BlujayPickKind>(pick_kind), destination); engagement.has_value())
        m_autocomplete->record_engagement(engagement.release_value());
}

BlujayOverlay::DeskRebuildResult BlujayOverlay::rebuild_desk_rows(bool is_switcher, bool is_filtering, bool looks_like_url, QString const& text, QString const& filter, QSet<QString>& listed_urls)
{
    DeskRebuildResult result;
    m_desk_rows->clear();
    m_desk_rows->set_drag_drop_enabled(!is_filtering && !is_switcher);

    auto add_header = [&](QString const& title) -> QListWidgetItem* {
        auto* item = new QListWidgetItem(title, m_desk_rows);
        item->setFlags(Qt::NoItemFlags);
        item->setData(ROW_IS_HEADER_ROLE, true);
        item->setData(ROW_HEADER_COUNT_ROLE, 0);
        return item;
    };

    if (is_filtering && looks_like_url) {
        auto display_target = text;
        if (m_pending_pasted_title.has_value() && !m_pending_pasted_title->is_empty()
            && m_pending_pasted_url.has_value()
            && text == qstring_from_ak_string(m_pending_pasted_url->serialize())) {
            display_target = qstring_from_ak_string(*m_pending_pasted_title);
        }
        auto label = tr("Go to “%1”").arg(display_target);
        auto* item = new QListWidgetItem(label, m_desk_rows);
        item->setToolTip(text);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Go));
        item->setData(ROW_URL_ROLE, text);
        item->setData(ROW_TITLE_ROLE, label);
        result.verbatim_row = m_desk_rows->count() - 1;
    }

    QListWidgetItem* tabs_header = nullptr;
    int tabs_count = 0;

    auto shows_tree = !is_filtering && !is_switcher;
    auto live_tabs = all_window_tabs();

    auto ensure_section_header = [&]() {
        if (is_switcher) {
            if (!tabs_header)
                tabs_header = add_header(tr("Recent tabs"));
            ++tabs_count;
            tabs_header->setData(ROW_HEADER_COUNT_ROLE, tabs_count);
        } else if (is_filtering) {
            if (!tabs_header)
                tabs_header = add_header(tr("On your Desk"));
            ++tabs_count;
            tabs_header->setData(ROW_HEADER_COUNT_ROLE, tabs_count);
        }
    };

    auto connect_tab_refresh_signals = [&](Tab* tab) {
        connect(tab, &Tab::title_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::favicon_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::audio_state_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::capture_in_use_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::loaded, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
    };

    HashMap<void*, size_t> recency_rank;
    auto tabs_by_rank = tabs_by_recency_raw();
    for (size_t i = 0; i < tabs_by_rank.size(); ++i)
        recency_rank.set(tabs_by_rank[i], i);

    auto favicons_of_tabs = [&](Vector<void*> tabs) {
        quick_sort(tabs, [&](void* a, void* b) {
            return recency_rank.get(a).value_or(NumericLimits<size_t>::max()) < recency_rank.get(b).value_or(NumericLimits<size_t>::max());
        });
        ContentIcons icons;
        for (auto* raw_tab : tabs) {
            if (icons.is_full())
                break;
            auto* tab = static_cast<Tab*>(raw_tab);
            icons.add(tab->url(), [&] { return tab->favicon(); });
        }
        return icons.take();
    };

    auto add_desk_folder_row = [&](BlujayTabTree::DeskFolderId folder_id, int depth, bool is_collapsed, bool show_effective_mode) -> int {
        auto folder_tabs = m_tab_tree.folder_tabs_preorder(folder_id, live_tabs);
        if (folder_tabs.is_empty())
            return -1;

        auto title = display_title_for_desk_folder(folder_id);

        bool contains_current = false;
        bool contains_other_window_current = false;
        int audio_state = AUDIO_STATE_NONE;
        bool mic_active = false;

        for (auto* raw_tab : folder_tabs) {
            auto* tab = static_cast<Tab*>(raw_tab);
            if (!tab)
                continue;
            connect_tab_refresh_signals(tab);

            if (tab == m_tab_under_overlay)
                contains_current = true;
            else if (is_tab_visible_in_other_window(tab))
                contains_other_window_current = true;
            if (tab->is_loaded()) {
                if (tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
                    audio_state = AUDIO_STATE_PLAYING;
                else if (audio_state == AUDIO_STATE_NONE && tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
                    audio_state = AUDIO_STATE_MUTED;
                if (tab->view().tab_indicator_visible(WebView::TabIndicator::UsingMicrophone))
                    mic_active = true;
            }
        }

        ensure_section_header();

        auto* item = new QListWidgetItem(title, m_desk_rows);
        if (is_collapsed)
            item->setData(ROW_CONTENT_ICONS_ROLE, QVariant::fromValue(favicons_of_tabs(folder_tabs)));
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::DeskFolder));
        item->setData(ROW_DESK_FOLDER_ID_ROLE, static_cast<qulonglong>(folder_id));
        item->setData(ROW_DEPTH_ROLE, depth);
        item->setData(ROW_TITLE_ROLE, title);
        if (show_effective_mode)
            item->setData(ROW_PARENT_PREFIX_ROLE, desk_folder_path_prefix(folder_id, false));
        item->setData(ROW_IS_COLLAPSED_ROLE, is_collapsed);
        item->setData(ROW_IS_CURRENT_ROLE, is_collapsed && contains_current);
        item->setData(ROW_IN_OTHER_WINDOW_ROLE, is_collapsed && !contains_current && contains_other_window_current);
        item->setData(ROW_AUDIO_ROLE, is_collapsed ? audio_state : AUDIO_STATE_NONE);
        item->setData(ROW_MIC_ACTIVE_ROLE, is_collapsed && mic_active);
        item->setData(ROW_SHARING_DISPLAY_ROLE, !tabs_sharing_display_in_row(*item).is_empty());
        auto display_mode = show_effective_mode ? m_tab_tree.folder_mode(folder_id) : m_tab_tree.own_folder_mode(folder_id);
        item->setData(ROW_SESSION_MODE_ROLE, to_underlying(display_mode));
        return m_desk_rows->count() - 1;
    };

    auto add_tab_row = [&](BlujayTabTree::DeskEntry const& entry) -> int {
        auto* tab = static_cast<Tab*>(entry.tab);
        connect_tab_refresh_signals(tab);

        auto display_title = display_title_for_tab(tab);
        auto url = qstring_from_ak_string(tab->url().serialize());
        listed_urls.insert(url);

        ensure_section_header();

        int audio_state = AUDIO_STATE_NONE;
        bool mic_active = false;
        if (tab->is_loaded()) {
            if (tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
                audio_state = AUDIO_STATE_MUTED;
            else if (tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
                audio_state = AUDIO_STATE_PLAYING;
            mic_active = tab->view().tab_indicator_visible(WebView::TabIndicator::UsingMicrophone);
        }

        bool in_other_window = is_tab_visible_in_other_window(tab);

        auto* item = new QListWidgetItem(tab->favicon(), display_title, m_desk_rows);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::OpenTab));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TAB_PTR_ROLE, static_cast<qulonglong>(reinterpret_cast<quintptr>(tab)));
        item->setData(ROW_DEPTH_ROLE, shows_tree ? static_cast<int>(entry.depth) : 0);
        item->setData(ROW_TITLE_ROLE, display_title);
        if (!shows_tree)
            item->setData(ROW_PARENT_PREFIX_ROLE, parent_prefix_for(tab));
        item->setData(ROW_IS_CURRENT_ROLE, tab == m_tab_under_overlay);
        item->setData(ROW_IN_OTHER_WINDOW_ROLE, in_other_window);
        item->setData(ROW_AUDIO_ROLE, audio_state);
        item->setData(ROW_MIC_ACTIVE_ROLE, mic_active);
        item->setData(ROW_DESCENDANT_COUNT_ROLE, shows_tree ? static_cast<int>(entry.descendant_count) : 0);
        item->setData(ROW_IS_COLLAPSED_ROLE, shows_tree && entry.is_collapsed);
        if (shows_tree && entry.is_collapsed && entry.descendant_count > 0) {
            auto branch = m_tab_tree.subtree_preorder(tab, live_tabs);
            branch.remove_all_matching([&](void* member) { return member == tab; });
            for (auto* member : branch)
                connect_tab_refresh_signals(static_cast<Tab*>(member));
            item->setData(ROW_CONTENT_ICONS_ROLE, QVariant::fromValue(favicons_of_tabs(branch)));
        }
        item->setData(ROW_SHARING_DISPLAY_ROLE, !tabs_sharing_display_in_row(*item).is_empty());
        auto tab_mode = mode_of_tab(tab);
        bool show_tab_mode_pill = false;
        if (tab_mode != BlujayTabTree::FolderMode::Default) {
            if (!shows_tree) {
                show_tab_mode_pill = true;
            } else if (auto* parent = parent_tab_of(tab)) {
                show_tab_mode_pill = mode_of_tab(parent) != tab_mode || parent->session_key() != tab->session_key();
            } else if (auto folder_id = m_tab_tree.folder_of(tab); folder_id.has_value()) {
                show_tab_mode_pill = m_tab_tree.folder_mode(*folder_id) != tab_mode || m_tab_tree.folder_session_key(*folder_id) != tab->session_key();
            } else {
                show_tab_mode_pill = true;
            }
        }
        item->setData(ROW_SESSION_MODE_ROLE, show_tab_mode_pill ? to_underlying(tab_mode) : to_underlying(BlujayTabTree::FolderMode::Default));
        return m_desk_rows->count() - 1;
    };

    if (is_filtering && !is_switcher) {
        struct FilteredDeskItem {
            bool is_folder { false };
            BlujayTabTree::DeskFolderId folder_id { 0 };
            BlujayTabTree::DeskEntry entry {};
            i32 score { 0 };
            size_t original_order { 0 };
        };

        auto filter_ak = ak_string_from_qstring(filter);
        Vector<FilteredDeskItem> matched_desk_items;
        size_t next_order = 0;

        for (auto const& entry : ordered_desk_entries(false, false)) {
            if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder)
                continue;
            auto* tab = static_cast<Tab*>(entry.tab);
            auto url = qstring_from_ak_string(tab->url().serialize());
            listed_urls.insert(url);
            auto title_ak = ak_string_from_qstring(display_title_for_tab(tab));
            auto url_ak = ak_string_from_qstring(url);
            auto score = score_blujay_filter_match(filter_ak, {
                                                                  .kind = BlujayMatchKind::DeskTab,
                                                                  .title = title_ak,
                                                                  .url = url_ak,
                                                              });
            if (score.has_value()) {
                matched_desk_items.append({
                    .is_folder = false,
                    .entry = entry,
                    .score = *score,
                    .original_order = next_order++,
                });
            }
        }

        for (auto folder_id : m_tab_tree.all_folder_ids()) {
            if (m_tab_tree.folder_tabs_preorder(folder_id, live_tabs).is_empty())
                continue;
            auto title_ak = ak_string_from_qstring(display_title_for_desk_folder(folder_id));
            auto score = score_blujay_filter_match(filter_ak, {
                                                                  .kind = BlujayMatchKind::DeskFolder,
                                                                  .title = title_ak,
                                                              });
            if (score.has_value()) {
                matched_desk_items.append({
                    .is_folder = true,
                    .folder_id = folder_id,
                    .score = *score,
                    .original_order = next_order++,
                });
            }
        }

        quick_sort(matched_desk_items, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.original_order < b.original_order;
        });

        for (auto const& matched : matched_desk_items) {
            int row = matched.is_folder
                ? add_desk_folder_row(matched.folder_id, 0, true, true)
                : add_tab_row(matched.entry);
            if (row >= 0 && result.best_match.row < 0) {
                result.best_match = { .row = row, .score = matched.score };
            }
        }
    } else {
        auto today = QDate::currentDate();
        auto age = DeskAge::Today;
        for (auto const& entry : ordered_desk_entries(shows_tree, shows_tree)) {
            // Date the top-level rows wherever they get older. Ages only ever go up, so no divider can show up twice.
            if (shows_tree && entry.depth == 0) {
                if (auto entry_age = desk_age_for(last_used_in_desk_entry(entry, live_tabs), today); entry_age > age) {
                    age = entry_age;
                    add_header(label_for_desk_age(age));
                }
            }
            if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder)
                add_desk_folder_row(entry.folder_id, static_cast<int>(entry.depth), entry.is_collapsed, false);
            else
                add_tab_row(entry);
        }
    }

    if (is_filtering && !is_switcher) {
        auto matches_are_current = m_history_query == filter;
        auto const& search_settings = Application::settings().search_engine_settings();
        auto filter_ak = ak_string_from_qstring(filter);

        auto add_history_section = [&]() {
            QListWidgetItem* pages_header = nullptr;
            int pages_count = 0;
            QListWidgetItem* history_header = nullptr;
            int history_count = 0;
            for (auto const& row : m_history) {
                if (listed_urls.contains(row.url))
                    continue;
                if (!matches_are_current && !matches(filter, row.title, row.url))
                    continue;
                if (row.is_internal_page) {
                    if (!pages_header)
                        pages_header = add_header(tr("Browser pages"));
                    ++pages_count;
                    pages_header->setData(ROW_HEADER_COUNT_ROLE, pages_count);
                } else {
                    if (!history_header)
                        history_header = add_header(tr("History"));
                    ++history_count;
                    history_header->setData(ROW_HEADER_COUNT_ROLE, history_count);
                }

                auto display_title = row.title.isEmpty() ? row.url : row.title;
                auto* item = new QListWidgetItem(row.icon, display_title, m_desk_rows);
                item->setToolTip(row.url);
                item->setData(ROW_KIND_ROLE, to_underlying(RowKind::History));
                item->setData(ROW_URL_ROLE, row.url);
                item->setData(ROW_TITLE_ROLE, display_title);
                int row_index = m_desk_rows->count() - 1;
                if (matches_are_current && row.can_be_automatically_selected) {
                    if (row.is_internal_page) {
                        if (result.auto_select_internal_page_row < 0 && row.url.compare(text, Qt::CaseInsensitive) != 0)
                            result.auto_select_internal_page_row = row_index;
                    } else if (result.auto_select_history_row < 0) {
                        result.auto_select_history_row = row_index;
                    }
                }
            }
        };

        auto add_verbatim_search_row = [&](QString const& engine_name) {
            auto label = tr("Search %1 for “%2”").arg(engine_name, text);
            auto* item = new QListWidgetItem(label, m_desk_rows);
            item->setToolTip(label);
            item->setData(ROW_KIND_ROLE, to_underlying(RowKind::SearchSuggestion));
            item->setData(ROW_URL_ROLE, text);
            item->setData(ROW_TITLE_ROLE, label);
            item->setData(ROW_IS_VERBATIM_SEARCH_ROLE, true);
            result.verbatim_row = m_desk_rows->count() - 1;
        };

        auto add_search_section = [&](bool include_verbatim_search, QString const& header_title) {
            if (!search_settings.engine.has_value())
                return;
            auto engine_name = qstring_from_ak_string(search_settings.engine->name);
            QListWidgetItem* suggestions_header = nullptr;
            int suggestions_count = 0;

            auto ensure_search_header = [&]() {
                if (!suggestions_header)
                    suggestions_header = add_header(header_title);
                ++suggestions_count;
                suggestions_header->setData(ROW_HEADER_COUNT_ROLE, suggestions_count);
            };

            if (include_verbatim_search) {
                ensure_search_header();
                add_verbatim_search_row(engine_name);
            }

            if (search_settings.suggestions) {
                int remote_count = 0;
                for (auto const& query : m_search_suggestions) {
                    if (remote_count >= MAX_OVERLAY_SEARCH_SUGGESTIONS)
                        break;
                    auto query_ak = ak_string_from_qstring(query);
                    if (query_ak.bytes_as_string_view().equals_ignoring_ascii_case(filter_ak))
                        continue;
                    if (!matches_are_current && !WebView::remote_autocomplete_suggestion_matches_input(query_ak, filter_ak))
                        continue;
                    ensure_search_header();
                    auto* item = new QListWidgetItem(query, m_desk_rows);
                    item->setToolTip(tr("Search %1 for “%2”").arg(engine_name, query));
                    item->setData(ROW_KIND_ROLE, to_underlying(RowKind::SearchSuggestion));
                    item->setData(ROW_URL_ROLE, query);
                    item->setData(ROW_TITLE_ROLE, query);
                    ++remote_count;
                }
            }
        };

        auto engine_name = search_settings.engine.has_value()
            ? qstring_from_ak_string(search_settings.engine->name)
            : QString {};

        auto has_auto_select_history = matches_are_current && any_of(m_history, [&](auto const& row) {
            return !row.is_internal_page && row.can_be_automatically_selected && !listed_urls.contains(row.url);
        });

        if (looks_like_url) {
            add_history_section();
            add_search_section(false, tr("Search suggestions"));
        } else if (tabs_count == 0 && has_auto_select_history) {
            // High-confidence history/adaptive site match (e.g. "gith" -> github.com) takes top spot over verbatim search.
            add_history_section();
            add_search_section(true, tr("Search with %1").arg(engine_name));
        } else if (tabs_count == 0) {
            // With no Desk matches, keep only the single verbatim search action at the top so History sits right underneath.
            if (search_settings.engine.has_value())
                add_verbatim_search_row(engine_name);
            add_history_section();
            add_search_section(false, tr("Search suggestions"));
        } else {
            // History always takes precedence over external search suggestions.
            add_history_section();
            add_search_section(true, tr("Search with %1").arg(engine_name));
        }
    }

    if (m_desk_rows->count() == 0 && is_filtering) {
        auto* empty = new QListWidgetItem(tr("No matching Desk tabs or history"), m_desk_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    } else if (m_desk_rows->count() == 0 && !is_switcher && m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
        auto* empty = new QListWidgetItem(tr("Type an address or search above to open the first tab in this folder"), m_desk_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    }

    return result;
}

BlujayOverlay::BestFilterMatch BlujayOverlay::rebuild_shelf_rows(bool is_switcher, bool is_filtering, QString const& filter, QSet<QString> const& open_urls, QSet<QString>& listed_urls)
{
    BestFilterMatch best_match;
    m_shelf_rows->clear();
    m_shelf_rows->set_drag_drop_enabled(!is_filtering && !is_switcher);
    if (is_switcher)
        return best_match;

    auto& store = Application::bookmark_store();
    auto const& root_items = store.root_items();

    auto favicon_for_bookmark = [&](BookmarkItem::Bookmark const& bookmark) -> QIcon {
        if (bookmark.favicon_hash.has_value())
            return icon_from_png(store.favicon_png(*bookmark.favicon_hash));
        return {};
    };

    auto favicons_in_folder = [&](Vector<BookmarkItem> const& children) {
        ContentIcons icons;
        auto collect = [&](auto& self, Vector<BookmarkItem> const& items) -> void {
            for (auto const& item : items) {
                if (item.is_folder())
                    self(self, item.folder().children);
                else
                    icons.add(item.bookmark().url, [&] { return favicon_for_bookmark(item.bookmark()); });
            }
        };
        collect(collect, children);
        return icons.take();
    };

    auto is_bookmark_live_on_desk = [&](BookmarkItem::Bookmark const& bookmark, ShelfItemSession const& session, QString const& serialized_url) -> bool {
        if (session.mode == BlujayTabTree::FolderMode::Private)
            return false;
        if (session.mode == BlujayTabTree::FolderMode::Isolated) {
            if (!session.container_id.has_value() || session.container_id->is_empty())
                return false;
            return find_open_tab_with_url(bookmark.url, WebView::IsPrivate::No, session.container_id) != nullptr;
        }
        if (!open_urls.contains(serialized_url))
            return false;
        return find_open_tab_with_url(bookmark.url, WebView::IsPrivate::No, Optional<String> {}) != nullptr;
    };

    if (is_filtering) {
        struct FilteredShelfItem {
            bool is_folder { false };
            QString title {};
            QString url {};
            QString parent_prefix {};
            QString shelf_id {};
            QString parent_id {};
            int sibling_index { 0 };
            QList<QIcon> content_icons {};
            bool is_collapsed { false };
            bool is_live_on_desk { false };
            BlujayTabTree::FolderMode session_mode { BlujayTabTree::FolderMode::Default };
            QIcon icon {};
            i32 score { 0 };
            size_t original_order { 0 };
        };

        auto filter_ak = ak_string_from_qstring(filter);
        Vector<FilteredShelfItem> matched_items;
        size_t next_order = 0;

        auto walk_filter = [&](auto& self, Vector<BookmarkItem> const& items, QString const& folder_path, QString const& parent_id) -> void {
            for (size_t i = 0; i < items.size(); ++i) {
                auto const& entry = items[i];
                if (entry.is_folder()) {
                    auto const& folder = entry.folder();
                    auto name = folder.title.has_value() && !folder.title->is_empty() ? qstring_from_ak_string(*folder.title) : tr("Untitled");
                    auto next_path = folder_path.isEmpty() ? name : folder_path + QStringLiteral(" › ") + name;
                    auto name_ak = ak_string_from_qstring(name);
                    auto folder_path_ak = ak_string_from_qstring(folder_path);
                    auto score = score_blujay_filter_match(filter_ak, {
                                                                          .kind = BlujayMatchKind::ShelfFolder,
                                                                          .title = name_ak,
                                                                          .folder_path = folder_path_ak,
                                                                      });
                    if (score.has_value()) {
                        matched_items.append({
                            .is_folder = true,
                            .title = name,
                            .parent_prefix = folder_path.isEmpty() ? QString {} : folder_path + QStringLiteral(" › "),
                            .shelf_id = qstring_from_ak_string(entry.id),
                            .parent_id = parent_id,
                            .sibling_index = static_cast<int>(i),
                            .content_icons = favicons_in_folder(folder.children),
                            .is_collapsed = m_collapsed_shelf_folders.contains(entry.id),
                            .session_mode = shelf_item_session(entry.id).mode,
                            .score = *score,
                            .original_order = next_order++,
                        });
                    }
                    self(self, folder.children, next_path, qstring_from_ak_string(entry.id));
                } else {
                    auto const& bookmark = entry.bookmark();
                    auto url = qstring_from_ak_string(bookmark.url.serialize());
                    listed_urls.insert(url);
                    auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;
                    auto title_ak = ak_string_from_qstring(title);
                    auto url_ak = ak_string_from_qstring(url);
                    auto folder_path_ak = ak_string_from_qstring(folder_path);
                    auto score = score_blujay_filter_match(filter_ak, {
                                                                          .kind = BlujayMatchKind::ShelfBookmark,
                                                                          .title = title_ak,
                                                                          .url = url_ak,
                                                                          .folder_path = folder_path_ak,
                                                                      });
                    if (!score.has_value())
                        continue;
                    auto effective_session = shelf_item_session(entry.id);
                    matched_items.append({
                        .is_folder = false,
                        .title = title,
                        .url = url,
                        .parent_prefix = folder_path.isEmpty() ? QString {} : folder_path + QStringLiteral(" › "),
                        .shelf_id = qstring_from_ak_string(entry.id),
                        .parent_id = parent_id,
                        .sibling_index = static_cast<int>(i),
                        .is_live_on_desk = is_bookmark_live_on_desk(bookmark, effective_session, url),
                        .session_mode = effective_session.mode,
                        .icon = favicon_for_bookmark(bookmark),
                        .score = *score,
                        .original_order = next_order++,
                    });
                }
            }
        };
        walk_filter(walk_filter, root_items, {}, {});

        quick_sort(matched_items, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.original_order < b.original_order;
        });

        for (auto const& matched : matched_items) {
            QListWidgetItem* row_item = nullptr;
            if (matched.is_folder) {
                row_item = new QListWidgetItem(matched.title, m_shelf_rows);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::ShelfFolder));
                row_item->setData(ROW_TITLE_ROLE, matched.title);
                row_item->setData(ROW_PARENT_PREFIX_ROLE, matched.parent_prefix);
                row_item->setData(ROW_SHELF_ID_ROLE, matched.shelf_id);
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, matched.parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, matched.sibling_index);
                row_item->setData(ROW_CONTENT_ICONS_ROLE, QVariant::fromValue(matched.content_icons));
                row_item->setData(ROW_IS_COLLAPSED_ROLE, matched.is_collapsed);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(matched.session_mode));
            } else {
                row_item = new QListWidgetItem(matched.icon, matched.title, m_shelf_rows);
                row_item->setToolTip(matched.url);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
                row_item->setData(ROW_URL_ROLE, matched.url);
                row_item->setData(ROW_TITLE_ROLE, matched.title);
                row_item->setData(ROW_PARENT_PREFIX_ROLE, matched.parent_prefix);
                row_item->setData(ROW_SHELF_ID_ROLE, matched.shelf_id);
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, matched.parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, matched.sibling_index);
                row_item->setData(ROW_IS_LIVE_ON_DESK_ROLE, matched.is_live_on_desk);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(matched.session_mode));
            }
            int row = m_shelf_rows->count() - 1;
            if (best_match.row < 0)
                best_match = { .row = row, .score = matched.score };
        }

        if (matched_items.is_empty()) {
            auto* empty = new QListWidgetItem(tr("No matching Shelf items"), m_shelf_rows);
            empty->setFlags(Qt::NoItemFlags);
            empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
        }
        return best_match;
    }

    auto shows_numbers = !is_filtering && !is_switcher && !m_is_editing;
    HashMap<String, int> shelf_numbers_by_id;
    bool numbers_are_scoped = false;
    if (shows_numbers) {
        if (m_shelf_number_scope.is_active() && numbered_shelf_items(root_items, m_shelf_number_scope.active_folder_id).is_empty())
            reset_shelf_number_scope_state(m_shelf_number_scope, m_collapsed_shelf_folders);
        numbers_are_scoped = m_shelf_number_scope.is_active();
        auto numbered = numbered_shelf_items(root_items, m_shelf_number_scope.active_folder_id);
        for (size_t i = 0; i < numbered.size(); ++i)
            shelf_numbers_by_id.set(numbered[i]->id, static_cast<int>(i + 1));
    }

    auto walk_tree = [&](auto& self, Vector<BookmarkItem> const& items, int depth, QString const& parent_id, BlujayTabTree::FolderMode parent_effective_mode) -> void {
        for (size_t i = 0; i < items.size(); ++i) {
            auto const& entry = items[i];
            auto direct_session = m_shelf_item_sessions.get(entry.id).value_or(ShelfItemSession {});
            auto display_own_mode = clamp_child_folder_mode(parent_effective_mode, direct_session.mode);
            int number = shelf_numbers_by_id.get(entry.id).value_or(0);
            if (entry.is_folder()) {
                auto const& folder = entry.folder();
                auto name = folder.title.has_value() && !folder.title->is_empty() ? qstring_from_ak_string(*folder.title) : tr("Untitled");
                bool collapsed = m_collapsed_shelf_folders.contains(entry.id);
                auto effective_mode = display_own_mode != BlujayTabTree::FolderMode::Default ? display_own_mode : parent_effective_mode;
                bool is_active_number_folder = numbers_are_scoped && *m_shelf_number_scope.active_folder_id == entry.id;

                auto* row_item = new QListWidgetItem(name, m_shelf_rows);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::ShelfFolder));
                row_item->setData(ROW_TITLE_ROLE, name);
                row_item->setData(ROW_DEPTH_ROLE, depth);
                row_item->setData(ROW_NUMBER_ROLE, number);
                row_item->setData(ROW_NUMBER_IS_SCOPED_ROLE, numbers_are_scoped && number > 0);
                row_item->setData(ROW_IS_ACTIVE_NUMBER_FOLDER_ROLE, is_active_number_folder);
                row_item->setData(ROW_SHELF_ID_ROLE, qstring_from_ak_string(entry.id));
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, static_cast<int>(i));
                if (collapsed)
                    row_item->setData(ROW_CONTENT_ICONS_ROLE, QVariant::fromValue(favicons_in_folder(folder.children)));
                row_item->setData(ROW_IS_COLLAPSED_ROLE, collapsed);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(display_own_mode));

                if (!collapsed)
                    self(self, folder.children, depth + 1, qstring_from_ak_string(entry.id), effective_mode);
            } else {
                auto const& bookmark = entry.bookmark();
                auto url = qstring_from_ak_string(bookmark.url.serialize());
                listed_urls.insert(url);
                auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;

                auto effective_session = shelf_item_session(entry.id);
                auto* row_item = new QListWidgetItem(favicon_for_bookmark(bookmark), title, m_shelf_rows);
                row_item->setToolTip(url);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
                row_item->setData(ROW_URL_ROLE, url);
                row_item->setData(ROW_TITLE_ROLE, title);
                row_item->setData(ROW_DEPTH_ROLE, depth);
                row_item->setData(ROW_NUMBER_ROLE, number);
                row_item->setData(ROW_NUMBER_IS_SCOPED_ROLE, numbers_are_scoped && number > 0);
                row_item->setData(ROW_SHELF_ID_ROLE, qstring_from_ak_string(entry.id));
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, static_cast<int>(i));
                row_item->setData(ROW_IS_LIVE_ON_DESK_ROLE, is_bookmark_live_on_desk(bookmark, effective_session, url));
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(display_own_mode));
            }
        }
    };
    walk_tree(walk_tree, root_items, 0, {}, BlujayTabTree::FolderMode::Default);

    if (m_shelf_rows->count() == 0) {
        auto* empty = new QListWidgetItem(tr("Your Shelf is empty.\nDrag a tab here, press S to save, or G for a folder."), m_shelf_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    }
    return best_match;
}

void BlujayOverlay::rebuild_rows()
{
    ++m_rows_refresh_generation;
    m_rows_refresh_is_pending = false;
    m_desk_rows->stop_animations();
    m_shelf_rows->stop_animations();
    m_desk_rows->clear_middle_press();
    m_shelf_rows->clear_middle_press();

    auto is_switcher = m_mode == Mode::Switcher;
    auto text = is_switcher ? QString {} : m_location->text().trimmed();
    auto is_filtering = m_is_editing && !text.isEmpty() && text != m_filled_address;
    auto filter = is_filtering ? text : QString {};
    auto has_pending_pasted_url = m_pending_pasted_url.has_value()
        && text == qstring_from_ak_string(m_pending_pasted_url->serialize());
    auto looks_like_url = is_filtering
        && (has_pending_pasted_url || should_prioritize_blujay_literal_url(ak_string_from_qstring(text)));

    m_desk_delegate->set_filtering(is_filtering);
    m_shelf_delegate->set_filtering(is_filtering);

    // Collect currently open URLs so Shelf items can display a subtle live dot.
    // Keep Private tabs out of normal live-dot indicators unless stepped into that Private folder.
    QSet<QString> open_urls;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i)) {
                if (tab->is_private() == WebView::IsPrivate::Yes
                    && (!is_in_private_scope() || m_tab_tree.folder_of(tab) != m_scoped_desk_folder_id)) {
                    continue;
                }
                open_urls.insert(qstring_from_ak_string(tab->url().serialize()));
            }
        }
    }

    // Build Shelf first so listed_urls includes Shelf URLs when deduplicating deeper History on the Desk.
    QSet<QString> listed_urls;
    auto shelf_best = rebuild_shelf_rows(is_switcher, is_filtering, filter, open_urls, listed_urls);
    auto desk_result = rebuild_desk_rows(is_switcher, is_filtering, looks_like_url, text, filter, listed_urls);

    if (is_filtering) {
        int desk_first = first_selectable_row(m_desk_rows);
        int shelf_first = first_selectable_row(m_shelf_rows);
        int desk_target = desk_first;
        int shelf_target = shelf_first;

        if (looks_like_url && desk_result.auto_select_internal_page_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.auto_select_internal_page_row;
        } else if (looks_like_url && desk_result.verbatim_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.verbatim_row;
        } else if (desk_result.best_match.row >= 0 || shelf_best.row >= 0) {
            bool shelf_wins = shelf_best.row >= 0
                && (desk_result.best_match.row < 0 || shelf_best.score > desk_result.best_match.score);
            if (shelf_wins) {
                m_active_pane = Pane::Shelf;
                shelf_target = shelf_best.row;
            } else {
                m_active_pane = Pane::Desk;
                desk_target = desk_result.best_match.row;
            }
        } else if (desk_result.auto_select_history_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.auto_select_history_row;
        } else if (desk_result.verbatim_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.verbatim_row;
        } else {
            if (m_active_pane == Pane::Desk && desk_first < 0 && shelf_first >= 0)
                m_active_pane = Pane::Shelf;
            else if (m_active_pane == Pane::Shelf && shelf_first < 0 && desk_first >= 0)
                m_active_pane = Pane::Desk;
        }

        m_desk_delegate->set_active_pane(m_active_pane == Pane::Desk);
        m_shelf_delegate->set_active_pane(m_active_pane == Pane::Shelf);
        update_pane_headers();

        if (desk_target >= 0)
            m_desk_rows->setCurrentRow(desk_target);
        if (shelf_target >= 0)
            m_shelf_rows->setCurrentRow(shelf_target);
        sync_location_to_selection();
    } else {
        update_pane_headers();
        m_desk_rows->setCurrentRow(-1);
        select_desk_tab(m_tab_under_overlay);
        // If the active page sits inside a collapsed Desk folder, highlight that Desk folder row.
        if (!m_desk_rows->currentItem() && m_tab_under_overlay) {
            if (auto folder_id = m_tab_tree.folder_of(m_tab_under_overlay.data()); folder_id.has_value())
                select_desk_folder(*folder_id);
        }
        if (!m_desk_rows->currentItem()) {
            if (int first = first_selectable_row(m_desk_rows); first >= 0)
                m_desk_rows->setCurrentRow(first);
        }
        if (int first = first_selectable_row(m_shelf_rows); first >= 0)
            m_shelf_rows->setCurrentRow(first);
        sync_location_to_selection();
    }
}

void BlujayOverlay::schedule_rows_refresh()
{
    if (!isVisible() || m_rows_refresh_is_pending)
        return;
    m_rows_refresh_is_pending = true;
    auto generation = m_rows_refresh_generation;
    QTimer::singleShot(0, this, [this, generation] {
        if (generation != m_rows_refresh_generation)
            return;
        m_rows_refresh_is_pending = false;
        if (isVisible())
            rebuild_rows_keeping_selection();
    });
}

void BlujayOverlay::rebuild_rows_keeping_current_item()
{
    auto saved_pane = m_active_pane;
    auto* list = list_for_pane(saved_pane);
    auto* item = list->currentItem();
    auto kind = item ? item->data(ROW_KIND_ROLE) : QVariant {};
    auto url = item ? item->data(ROW_URL_ROLE) : QVariant {};
    auto shelf_id = item ? item->data(ROW_SHELF_ID_ROLE) : QVariant {};
    auto desk_folder_id = item ? item->data(ROW_DESK_FOLDER_ID_ROLE) : QVariant {};
    auto tab_ptr = item ? item->data(ROW_TAB_PTR_ROLE) : QVariant {};
    auto is_verbatim_search = item ? item->data(ROW_IS_VERBATIM_SEARCH_ROLE) : QVariant {};
    rebuild_rows();
    if (!kind.isValid())
        return;

    list = list_for_pane(saved_pane);
    auto restore = [&](int row) {
        set_active_pane(saved_pane, false);
        select_row(list, row);
    };
    for (int row = 0; row < list->count(); ++row) {
        auto* candidate = list->item(row);
        if (candidate->data(ROW_KIND_ROLE) != kind)
            continue;
        if (is_verbatim_search.toBool() && candidate->data(ROW_IS_VERBATIM_SEARCH_ROLE).toBool()) {
            restore(row);
            return;
        }
        if (desk_folder_id.isValid() && desk_folder_id.toULongLong() != 0 && candidate->data(ROW_DESK_FOLDER_ID_ROLE) == desk_folder_id) {
            restore(row);
            return;
        }
        if (shelf_id.isValid() && !shelf_id.toString().isEmpty() && candidate->data(ROW_SHELF_ID_ROLE) == shelf_id) {
            restore(row);
            return;
        }
        if (tab_ptr.isValid() && candidate->data(ROW_TAB_PTR_ROLE) == tab_ptr) {
            restore(row);
            return;
        }
        if (url.isValid() && !url.toString().isEmpty() && candidate->data(ROW_URL_ROLE) == url) {
            restore(row);
            return;
        }
    }
}

void BlujayOverlay::rebuild_rows_keeping_selection()
{
    auto desk_row = m_desk_rows->currentRow();
    auto shelf_row = m_shelf_rows->currentRow();
    rebuild_rows();
    if (desk_row >= 0)
        select_nearest_row(m_desk_rows, desk_row);
    if (shelf_row >= 0)
        select_nearest_row(m_shelf_rows, shelf_row);
}

}
