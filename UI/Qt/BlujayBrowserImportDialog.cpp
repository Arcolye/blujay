/*
 * Blujay: themed dialog for discovering other browsers and importing bookmarks & cookies.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/BlujayBrowserImportDialog.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/StringUtils.h>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace Ladybird {

BlujayBrowserImportDialog::BlujayBrowserImportDialog(
    Vector<WebView::ImportableBrowserProfile> profiles,
    BlujayOverlayColors const& colors,
    QWidget* parent)
    : QDialog(parent)
    , m_profiles(AK::move(profiles))
{
    setWindowTitle(tr("Import from Another Browser"));
    setModal(true);
    setMinimumWidth(440);
    setMaximumWidth(560);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 18);
    layout->setSpacing(12);

    auto* title_label = new QLabel(tr("Import from another browser"), this);
    title_label->setObjectName(QStringLiteral("BlujayImportTitle"));
    layout->addWidget(title_label);

    auto* subtitle = new QLabel(tr("Bring bookmarks into your Shelf and copy cookies to stay signed in."), this);
    subtitle->setObjectName(QStringLiteral("BlujayImportSubtitle"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    if (m_profiles.is_empty()) {
        auto* empty_label = new QLabel(
            tr("No Chrome, Chromium, Firefox, Brave, Zen, Arc, Vivaldi, or Edge profiles were found on this device.\n\nYou can still import a Bookmarks HTML or Markdown file from the Shelf menu."),
            this);
        empty_label->setObjectName(QStringLiteral("BlujayImportEmpty"));
        empty_label->setWordWrap(true);
        layout->addWidget(empty_label);
    } else {
        m_profile_list = new QListWidget(this);
        m_profile_list->setObjectName(QStringLiteral("BlujayImportProfileList"));
        m_profile_list->setSelectionMode(QAbstractItemView::SingleSelection);
        m_profile_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_profile_list->setMaximumHeight(220);

        for (auto const& profile : m_profiles) {
            QStringList available;
            if (profile.has_bookmarks)
                available << tr("Bookmarks");
            if (profile.has_cookies)
                available << tr("Cookies");

            auto browser = qstring_from_ak_string(profile.browser_name);
            auto prof = qstring_from_ak_string(profile.profile_name);
            auto label = prof.isEmpty() || prof.compare(browser, Qt::CaseInsensitive) == 0
                ? QStringLiteral("%1  (%2)").arg(browser, available.join(QStringLiteral(" · ")))
                : QStringLiteral("%1 — %2  (%3)").arg(browser, prof, available.join(QStringLiteral(" · ")));

            auto* item = new QListWidgetItem(label, m_profile_list);
            item->setToolTip(qstring_from_ak_string(profile.profile_path));
        }

        m_profile_list->setCurrentRow(0);
        layout->addWidget(m_profile_list);

        m_bookmarks_checkbox = new QCheckBox(tr("Bookmarks (saved into Shelf)"), this);
        m_cookies_checkbox = new QCheckBox(tr("Cookies (keep signed-in sessions)"), this);
        layout->addWidget(m_bookmarks_checkbox);
        layout->addWidget(m_cookies_checkbox);

        m_note_label = new QLabel(this);
        m_note_label->setObjectName(QStringLiteral("BlujayImportNote"));
        m_note_label->setWordWrap(true);
        m_note_label->hide();
        layout->addWidget(m_note_label);

        connect(m_profile_list, &QListWidget::currentRowChanged, this, [this](int) {
            update_controls_for_selection();
        });
        connect(m_bookmarks_checkbox, &QCheckBox::toggled, this, [this](bool) {
            if (m_import_button)
                m_import_button->setEnabled(m_bookmarks_checkbox->isChecked() || m_cookies_checkbox->isChecked());
        });
        connect(m_cookies_checkbox, &QCheckBox::toggled, this, [this](bool) {
            if (m_import_button)
                m_import_button->setEnabled(m_bookmarks_checkbox->isChecked() || m_cookies_checkbox->isChecked());
        });
    }

    auto* buttons_row = new QHBoxLayout();
    buttons_row->setContentsMargins(0, 6, 0, 0);
    buttons_row->addStretch(1);

    auto* cancel_button = new QPushButton(m_profiles.is_empty() ? tr("Close") : tr("Cancel"), this);
    cancel_button->setObjectName(QStringLiteral("BlujayImportCancel"));
    connect(cancel_button, &QPushButton::clicked, this, &QDialog::reject);
    buttons_row->addWidget(cancel_button);

    if (!m_profiles.is_empty()) {
        m_import_button = new QPushButton(tr("Import"), this);
        m_import_button->setObjectName(QStringLiteral("BlujayImportConfirm"));
        m_import_button->setDefault(true);
        connect(m_import_button, &QPushButton::clicked, this, &QDialog::accept);
        buttons_row->addWidget(m_import_button);
    }

    layout->addLayout(buttons_row);

    apply_theme(colors);
    if (!m_profiles.is_empty())
        update_controls_for_selection();
}

void BlujayBrowserImportDialog::apply_theme(BlujayOverlayColors const& colors)
{
    auto bg = colors.backdrop.isValid() ? colors.backdrop : palette().color(QPalette::Window);
    bg.setAlpha(255);
    auto surface = colors.field_background.isValid() ? colors.field_background : palette().color(QPalette::Base);
    surface.setAlpha(255);
    auto border = blujay_with_alpha(colors.field_border.isValid() ? colors.field_border : palette().color(QPalette::Mid), 0.9);
    auto text = colors.text.isValid() ? colors.text : palette().color(QPalette::WindowText);
    auto muted = colors.muted_text.isValid() ? colors.muted_text : palette().color(QPalette::PlaceholderText);
    auto accent = colors.accent.isValid() ? colors.accent : palette().color(QPalette::Highlight);
    auto sel = colors.selection.isValid() ? colors.selection : accent;
    auto sel_text = colors.selection_text.isValid() ? colors.selection_text : palette().color(QPalette::HighlightedText);
    auto btn_bg = blujay_with_alpha(text, colors.is_dark ? 0.09 : 0.07);
    auto btn_hover = blujay_with_alpha(text, colors.is_dark ? 0.16 : 0.12);

    setStyleSheet(QStringLiteral(R"(
        QDialog {
            background: %1;
            color: %2;
        }
        QLabel#BlujayImportTitle {
            font-size: 16px;
            font-weight: 700;
            color: %2;
        }
        QLabel#BlujayImportSubtitle, QLabel#BlujayImportEmpty, QLabel#BlujayImportNote {
            font-size: 12.5px;
            color: %3;
        }
        QListWidget#BlujayImportProfileList {
            background: %4;
            color: %2;
            border: 1px solid %5;
            border-radius: 8px;
            padding: 4px;
            outline: none;
        }
        QListWidget#BlujayImportProfileList::item {
            padding: 8px 10px;
            border-radius: 6px;
        }
        QListWidget#BlujayImportProfileList::item:selected {
            background: %6;
            color: %7;
        }
        QCheckBox {
            font-size: 13px;
            color: %2;
            spacing: 8px;
        }
        QCheckBox:disabled {
            color: %3;
        }
        QPushButton#BlujayImportCancel {
            background: %8;
            color: %2;
            border: 1px solid %5;
            border-radius: 8px;
            padding: 7px 16px;
            font-size: 13px;
            font-weight: 500;
        }
        QPushButton#BlujayImportCancel:hover {
            background: %9;
        }
        QPushButton#BlujayImportConfirm {
            background: %6;
            color: %7;
            border: none;
            border-radius: 8px;
            padding: 7px 18px;
            font-size: 13px;
            font-weight: 600;
        }
        QPushButton#BlujayImportConfirm:disabled {
            background: %8;
            color: %3;
        }
    )")
                      .arg(blujay_qss_color(bg), blujay_qss_color(text), blujay_qss_color(muted),
                          blujay_qss_color(surface), blujay_qss_color(border),
                          blujay_qss_color(sel), blujay_qss_color(sel_text),
                          blujay_qss_color(btn_bg), blujay_qss_color(btn_hover)));
}

void BlujayBrowserImportDialog::update_controls_for_selection()
{
    if (!m_profile_list)
        return;
    int row = m_profile_list->currentRow();
    if (row < 0 || static_cast<size_t>(row) >= m_profiles.size())
        return;

    auto const& profile = m_profiles[static_cast<size_t>(row)];
    m_bookmarks_checkbox->setEnabled(profile.has_bookmarks);
    m_bookmarks_checkbox->setChecked(profile.has_bookmarks);

    m_cookies_checkbox->setEnabled(profile.has_cookies);
    m_cookies_checkbox->setChecked(profile.has_cookies);

    if (profile.family == WebView::BrowserFamily::Chromium && profile.has_cookies) {
#if defined(AK_OS_MACOS)
        m_note_label->setText(tr("macOS may ask for Keychain access to decrypt %1 cookies.").arg(qstring_from_ak_string(profile.browser_name)));
        m_note_label->show();
#else
        m_note_label->setText(tr("Encrypted %1 cookies use your desktop keyring when unlocked.").arg(qstring_from_ak_string(profile.browser_name)));
        m_note_label->show();
#endif
    } else {
        m_note_label->hide();
    }

    if (m_import_button)
        m_import_button->setEnabled(m_bookmarks_checkbox->isChecked() || m_cookies_checkbox->isChecked());
}

Optional<WebView::BrowserImportRequest> BlujayBrowserImportDialog::selected_request() const
{
    if (!m_profile_list)
        return {};
    int row = m_profile_list->currentRow();
    if (row < 0 || static_cast<size_t>(row) >= m_profiles.size())
        return {};

    auto const& profile = m_profiles[static_cast<size_t>(row)];
    bool do_bookmarks = m_bookmarks_checkbox && m_bookmarks_checkbox->isEnabled() && m_bookmarks_checkbox->isChecked();
    bool do_cookies = m_cookies_checkbox && m_cookies_checkbox->isEnabled() && m_cookies_checkbox->isChecked();
    if (!do_bookmarks && !do_cookies)
        return {};

    return WebView::BrowserImportRequest {
        .profile_path = profile.profile_path,
        .family = profile.family,
        .browser_name = profile.browser_name,
        .storage_key_name = profile.storage_key_name,
        .import_bookmarks = do_bookmarks,
        .import_cookies = do_cookies,
    };
}

}
