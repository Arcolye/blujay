/*
 * Blujay: about:shortcuts, which lists the keys Blujay adds.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayShortcutsPage.h>

namespace Ladybird {

// NB: The page asks for the keys rather than listing them itself, so that it shows the keys the overlay answers.
void BlujayShortcutsPage::received_message(String const& name, JsonValue const&)
{
    if (name == "loadShortcuts"sv)
        send_message("renderShortcuts"_string, blujay_shortcuts_as_json());
}

}
