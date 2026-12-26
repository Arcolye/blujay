/*
 * Blujay: about:import, which discovers other browsers and imports bookmarks & cookies.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

class BlujayImportPage final : public WebUIPage {
public:
    explicit BlujayImportPage(u64 web_ui_id)
        : WebUIPage(web_ui_id)
    {
    }

    virtual void received_message(String const& name, JsonValue const& data) override;
};

}
