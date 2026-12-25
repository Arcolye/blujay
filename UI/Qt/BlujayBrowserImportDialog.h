/*
 * Blujay: themed dialog for discovering other browsers and importing bookmarks & cookies.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibWebView/BrowserImporter.h>
#include <UI/Qt/BlujayTheme.h>

#include <QDialog>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;

namespace Ladybird {

class BlujayBrowserImportDialog final : public QDialog {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    BlujayBrowserImportDialog(
        Vector<WebView::ImportableBrowserProfile> profiles,
        BlujayOverlayColors const& colors,
        QWidget* parent = nullptr);

    Optional<WebView::BrowserImportRequest> selected_request() const;

private:
    void apply_theme(BlujayOverlayColors const& colors);
    void update_controls_for_selection();

    Vector<WebView::ImportableBrowserProfile> m_profiles;
    QListWidget* m_profile_list { nullptr };
    QCheckBox* m_bookmarks_checkbox { nullptr };
    QCheckBox* m_cookies_checkbox { nullptr };
    QLabel* m_note_label { nullptr };
    QPushButton* m_import_button { nullptr };
};

}
