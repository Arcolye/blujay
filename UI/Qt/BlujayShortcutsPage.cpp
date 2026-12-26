/*
 * Blujay: about:shortcuts, which lists and lets you rebind the keys Blujay adds.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayShortcutsPage.h>

namespace Ladybird {

// NB: The page asks for the keys rather than listing them itself, so that it shows the keys the overlay answers.
void BlujayShortcutsPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "loadShortcuts"sv) {
        send_message("renderShortcuts"_string, blujay_shortcuts_as_json());
        return;
    }

    if (name == "rebindShortcut"sv) {
        if (!data.is_object())
            return;
        auto const& obj = data.as_object();
        auto command_id = obj.get_string("commandId"sv).value_or({});
        auto key = obj.get_string("key"sv).value_or({});
        auto code = obj.get_string("code"sv).value_or({});
        auto shift = obj.get_bool("shift"sv).value_or(false);
        auto alt = obj.get_bool("alt"sv).value_or(false);
        auto ctrl = obj.get_bool("ctrl"sv).value_or(false);
        auto meta = obj.get_bool("meta"sv).value_or(false);

        auto parsed = blujay_key_stroke_from_dom_event(key, code, shift, alt, ctrl, meta);
        if (!parsed.stroke.has_value()) {
            if (!parsed.error.is_empty()) {
                JsonObject reply;
                reply.set("ok"sv, false);
                reply.set("commandId"sv, command_id);
                reply.set("error"sv, parsed.error);
                send_message("rebindResult"_string, move(reply));
            }
            return;
        }

        auto result = set_blujay_command_binding(command_id, *parsed.stroke);
        JsonObject reply;
        reply.set("ok"sv, result.ok);
        reply.set("commandId"sv, command_id);
        if (result.ok)
            reply.set("shortcuts"sv, blujay_shortcuts_as_json());
        else
            reply.set("error"sv, result.error);
        send_message("rebindResult"_string, move(reply));
        return;
    }

    if (name == "resetShortcut"sv) {
        if (!data.is_object())
            return;
        auto command_id = data.as_object().get_string("commandId"sv).value_or({});
        (void)reset_blujay_command_binding(command_id);
        send_message("renderShortcuts"_string, blujay_shortcuts_as_json());
        return;
    }

    if (name == "resetAllShortcuts"sv) {
        reset_all_blujay_command_bindings();
        send_message("renderShortcuts"_string, blujay_shortcuts_as_json());
        return;
    }
}

}
