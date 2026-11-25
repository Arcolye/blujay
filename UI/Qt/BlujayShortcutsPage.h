/*
 * Blujay: about:shortcuts, which lists the keys Blujay adds.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWebView/BrowsingSession.h>
#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

class BlujayShortcutsPage final : public WebUIPage {
public:
    explicit BlujayShortcutsPage(u64 web_ui_id)
        : WebUIPage(web_ui_id)
    {
    }

    virtual void received_message(String const& name, JsonValue const& data) override;
};

}
