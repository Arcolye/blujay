/*
 * Blujay: the keys the overlay answers, in one table that the overlay acts on and about:shortcuts lists.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/CharacterTypes.h>
#include <AK/HashMap.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/Platform.h>
#include <AK/StringBuilder.h>
#include <AK/Vector.h>
#include <LibWebView/Utilities.h>
#include <UI/Qt/BlujayKeymap.h>

#include <QKeyEvent>

namespace Ladybird {

// NB: In `keys`, the keys to press together are separated by spaces, and different ways to press it by |.
static constexpr auto s_default_command_bindings = to_array<BlujayBinding>({
    { Qt::Key_T, Qt::NoModifier, BlujayCommand::NewTabAddress, 0, "T|/"sv, "Find or open a tab"sv },
    { Qt::Key_L, Qt::NoModifier, BlujayCommand::EditAddress, 0, "L"sv, "Edit address"sv },
    { Qt::Key_P, Qt::NoModifier, BlujayCommand::NewPrivateTab, 0, "P"sv, "New Private tab"sv },
    { Qt::Key_I, Qt::NoModifier, BlujayCommand::NewIsolatedTab, 0, "I"sv, "New Isolated tab"sv },
    { Qt::Key_Slash, Qt::NoModifier, BlujayCommand::NewTabAddress, 0, {}, {} },
    { Qt::Key_Up, Qt::NoModifier, BlujayCommand::SelectPrevious, 0, "↑|↓"sv, "Previous or next row"sv },
    { Qt::Key_Down, Qt::NoModifier, BlujayCommand::SelectNext, 0, {}, {} },
    { Qt::Key_Tab, Qt::NoModifier, BlujayCommand::SwitchPane, 0, "Tab"sv, "Switch between Desk and Shelf"sv },
    { Qt::Key_Backtab, Qt::ShiftModifier, BlujayCommand::SwitchPane, 0, {}, {} },
    { Qt::Key_Space, Qt::NoModifier, BlujayCommand::ToggleCollapse, 0, "Space"sv, "Expand or collapse"sv },
    { Qt::Key_Right, Qt::NoModifier, BlujayCommand::NavigateIn, 0, "→"sv, "Expand, or step into a tab or folder"sv },
    { Qt::Key_Left, Qt::NoModifier, BlujayCommand::NavigateOut, 0, "←|Backspace"sv, "Collapse, or step out of a folder"sv },
    { Qt::Key_Backspace, Qt::NoModifier, BlujayCommand::NavigateOut, 0, {}, {} },
    { Qt::Key_S, Qt::NoModifier, BlujayCommand::SaveToShelf, 0, "S"sv, "Save to Shelf"sv },
    { Qt::Key_S, Qt::ShiftModifier, BlujayCommand::SaveBranchToShelf, 0, "Shift S"sv, "Save with child tabs, as a folder"sv },
    { Qt::Key_G, Qt::NoModifier, BlujayCommand::NewFolder, 0, "G"sv, "New folder"sv },
    { Qt::Key_E, Qt::NoModifier, BlujayCommand::RenameItem, 0, "E"sv, "Rename"sv },
    { Qt::Key_E, Qt::ShiftModifier, BlujayCommand::EditShelfAddress, 0, "Shift E"sv, "Edit Shelf item address"sv },
    { Qt::Key_F2, Qt::NoModifier, BlujayCommand::RenameItem, 0, {}, {} },
    { Qt::Key_W, Qt::NoModifier, BlujayCommand::CloseTab, 0, "W"sv, "Close, or remove from Shelf"sv },
    { Qt::Key_W, Qt::ShiftModifier, BlujayCommand::CloseBranch, 0, "Shift W"sv, "Close with child tabs"sv },
    { Qt::Key_U, Qt::NoModifier, BlujayCommand::Undo, 0, "U"sv, "Undo"sv },
    { Qt::Key_T, Qt::ShiftModifier, BlujayCommand::ReopenClosedTab, 0, "Shift T"sv, "Reopen closed tab"sv },
    { Qt::Key_R, Qt::NoModifier, BlujayCommand::Reload, 0, "R"sv, "Reload"sv },
    { Qt::Key_R, Qt::ShiftModifier, BlujayCommand::HardReload, 0, "Shift R"sv, "Reload without cache"sv },
    { Qt::Key_F5, Qt::NoModifier, BlujayCommand::Reload, 0, {}, {} },
    { Qt::Key_C, Qt::NoModifier, BlujayCommand::CopyUrl, 0, "C"sv, "Copy address"sv },
    { Qt::Key_C, Qt::ShiftModifier, BlujayCommand::CopyMarkdown, 0, "Shift C"sv, "Copy as Markdown"sv },
    { Qt::Key_X, Qt::NoModifier, BlujayCommand::ExportMarkdown, 0, "X"sv, "Copy everything as Markdown"sv },
    { Qt::Key_X, Qt::ShiftModifier, BlujayCommand::SaveMarkdownFile, 0, "Shift X"sv, "Save everything to a Markdown file"sv },
    { Qt::Key_V, Qt::NoModifier, BlujayCommand::PasteAddress, 0, "V"sv, "Paste an address, links, or Markdown"sv },
    { Qt::Key_F, Qt::NoModifier, BlujayCommand::FindInPage, 0, "F"sv, "Find in page"sv },
    { Qt::Key_H, Qt::NoModifier, BlujayCommand::History, 0, "H"sv, "History"sv },
    { Qt::Key_J, Qt::NoModifier, BlujayCommand::Downloads, 0, "J"sv, "Downloads"sv },
    { Qt::Key_Comma, Qt::NoModifier, BlujayCommand::Settings, 0, ","sv, "Settings"sv },
    { Qt::Key_N, Qt::NoModifier, BlujayCommand::NewWindow, 0, "N"sv, "New window"sv },
    { Qt::Key_N, Qt::ShiftModifier, BlujayCommand::NewPrivateFolder, 0, "Shift N"sv, "New Private folder"sv },
    { Qt::Key_Plus, Qt::NoModifier, BlujayCommand::ZoomIn, 0, "+|-|0"sv, "Zoom in, out, or reset"sv },
    { Qt::Key_Equal, Qt::NoModifier, BlujayCommand::ZoomIn, 0, {}, {} },
    { Qt::Key_Minus, Qt::NoModifier, BlujayCommand::ZoomOut, 0, {}, {} },
    { Qt::Key_0, Qt::NoModifier, BlujayCommand::ResetZoom, 0, {}, {} },
#if !defined(AK_OS_MACOS)
    { Qt::Key_Left, Qt::AltModifier, BlujayCommand::Back, 0, "Alt ←|Alt →"sv, "Back or forward"sv },
    { Qt::Key_Right, Qt::AltModifier, BlujayCommand::Forward, 0, {}, {} },
#endif
    { Qt::Key_PageDown, Qt::NoModifier, BlujayCommand::SelectPageDown, 0, {}, {} },
    { Qt::Key_PageUp, Qt::NoModifier, BlujayCommand::SelectPageUp, 0, {}, {} },
    { Qt::Key_Return, Qt::NoModifier, BlujayCommand::Activate, 0, "Enter"sv, "Open"sv },
    { Qt::Key_Enter, Qt::KeypadModifier, BlujayCommand::Activate, 0, {}, {} },
    { Qt::Key_1, Qt::NoModifier, BlujayCommand::GoToShelfItem, 1, "1–9"sv, "Open Shelf item"sv },
    { Qt::Key_2, Qt::NoModifier, BlujayCommand::GoToShelfItem, 2, {}, {} },
    { Qt::Key_3, Qt::NoModifier, BlujayCommand::GoToShelfItem, 3, {}, {} },
    { Qt::Key_4, Qt::NoModifier, BlujayCommand::GoToShelfItem, 4, {}, {} },
    { Qt::Key_5, Qt::NoModifier, BlujayCommand::GoToShelfItem, 5, {}, {} },
    { Qt::Key_6, Qt::NoModifier, BlujayCommand::GoToShelfItem, 6, {}, {} },
    { Qt::Key_7, Qt::NoModifier, BlujayCommand::GoToShelfItem, 7, {}, {} },
    { Qt::Key_8, Qt::NoModifier, BlujayCommand::GoToShelfItem, 8, {}, {} },
    { Qt::Key_9, Qt::NoModifier, BlujayCommand::GoToShelfItem, 9, {}, {} },
    { Qt::Key_M, Qt::NoModifier, BlujayCommand::ToggleMute, 0, "M"sv, "Mute or unmute"sv },
    { Qt::Key_K, Qt::NoModifier, BlujayCommand::ToggleCommandMode, 0, "K"sv, "Toggle Command Mode"sv },
    { Qt::Key_Question, Qt::NoModifier, BlujayCommand::ShowShortcuts, 0, "?"sv, "This page"sv },
    { Qt::Key_Escape, Qt::NoModifier, BlujayCommand::Close, 0, "Esc"sv, "Back to the page"sv },
});

struct RebindableCommandMeta {
    BlujayCommand command;
    StringView id;
};

static constexpr auto s_rebindable_commands = to_array<RebindableCommandMeta>({
    { BlujayCommand::NewTabAddress, "new_tab"sv },
    { BlujayCommand::EditAddress, "edit_address"sv },
    { BlujayCommand::NewPrivateTab, "new_private_tab"sv },
    { BlujayCommand::NewIsolatedTab, "new_isolated_tab"sv },
    { BlujayCommand::PasteAddress, "paste_address"sv },
    { BlujayCommand::SaveToShelf, "save_to_shelf"sv },
    { BlujayCommand::SaveBranchToShelf, "save_branch_to_shelf"sv },
    { BlujayCommand::NewFolder, "new_folder"sv },
    { BlujayCommand::RenameItem, "rename_item"sv },
    { BlujayCommand::EditShelfAddress, "edit_shelf_address"sv },
    { BlujayCommand::ToggleCollapse, "toggle_collapse"sv },
    { BlujayCommand::NavigateIn, "navigate_in"sv },
    { BlujayCommand::NavigateOut, "navigate_out"sv },
    { BlujayCommand::Reload, "reload"sv },
    { BlujayCommand::HardReload, "hard_reload"sv },
    { BlujayCommand::FindInPage, "find_in_page"sv },
    { BlujayCommand::ToggleMute, "toggle_mute"sv },
    { BlujayCommand::CloseTab, "close_tab"sv },
    { BlujayCommand::CloseBranch, "close_branch"sv },
    { BlujayCommand::Undo, "undo"sv },
    { BlujayCommand::ReopenClosedTab, "reopen_closed_tab"sv },
    { BlujayCommand::CopyUrl, "copy_url"sv },
    { BlujayCommand::CopyMarkdown, "copy_markdown"sv },
    { BlujayCommand::ExportMarkdown, "export_markdown"sv },
    { BlujayCommand::SaveMarkdownFile, "save_markdown_file"sv },
    { BlujayCommand::History, "history"sv },
    { BlujayCommand::Downloads, "downloads"sv },
    { BlujayCommand::Settings, "settings"sv },
    { BlujayCommand::NewWindow, "new_window"sv },
    { BlujayCommand::NewPrivateFolder, "new_private_folder"sv },
    { BlujayCommand::ToggleCommandMode, "toggle_command_mode"sv },
    { BlujayCommand::ShowShortcuts, "show_shortcuts"sv },
});

struct NamedKey {
    int qt_key;
    StringView token;
    StringView display;
    StringView dom_key;
};

static constexpr auto s_named_keys = to_array<NamedKey>({
    { Qt::Key_Space, "Space"sv, "Space"sv, " "sv },
    { Qt::Key_Left, "Left"sv, "←"sv, "ArrowLeft"sv },
    { Qt::Key_Right, "Right"sv, "→"sv, "ArrowRight"sv },
    { Qt::Key_Backspace, "Backspace"sv, "Backspace"sv, "Backspace"sv },
    { Qt::Key_Delete, "Delete"sv, "Del"sv, "Delete"sv },
    { Qt::Key_Home, "Home"sv, "Home"sv, "Home"sv },
    { Qt::Key_End, "End"sv, "End"sv, "End"sv },
    { Qt::Key_Insert, "Insert"sv, "Ins"sv, "Insert"sv },
    { Qt::Key_F1, "F1"sv, "F1"sv, "F1"sv },
    { Qt::Key_F2, "F2"sv, "F2"sv, "F2"sv },
    { Qt::Key_F3, "F3"sv, "F3"sv, "F3"sv },
    { Qt::Key_F4, "F4"sv, "F4"sv, "F4"sv },
    { Qt::Key_F5, "F5"sv, "F5"sv, "F5"sv },
    { Qt::Key_F6, "F6"sv, "F6"sv, "F6"sv },
    { Qt::Key_F7, "F7"sv, "F7"sv, "F7"sv },
    { Qt::Key_F8, "F8"sv, "F8"sv, "F8"sv },
    { Qt::Key_F9, "F9"sv, "F9"sv, "F9"sv },
    { Qt::Key_F10, "F10"sv, "F10"sv, "F10"sv },
    { Qt::Key_F11, "F11"sv, "F11"sv, "F11"sv },
    { Qt::Key_F12, "F12"sv, "F12"sv, "F12"sv },
    { Qt::Key_Slash, "/"sv, "/"sv, "/"sv },
    { Qt::Key_Question, "?"sv, "?"sv, "?"sv },
    { Qt::Key_Comma, ","sv, ","sv, ","sv },
    { Qt::Key_Period, "."sv, "."sv, "."sv },
    { Qt::Key_Semicolon, ";"sv, ";"sv, ";"sv },
    { Qt::Key_Colon, ":"sv, ":"sv, ":"sv },
    { Qt::Key_Apostrophe, "'"sv, "'"sv, "'"sv },
    { Qt::Key_QuoteDbl, "\""sv, "\""sv, "\""sv },
    { Qt::Key_BracketLeft, "["sv, "["sv, "["sv },
    { Qt::Key_BracketRight, "]"sv, "]"sv, "]"sv },
    { Qt::Key_BraceLeft, "{"sv, "{"sv, "{"sv },
    { Qt::Key_BraceRight, "}"sv, "}"sv, "}"sv },
    { Qt::Key_Backslash, "\\"sv, "\\"sv, "\\"sv },
    // NB: '|' separates alternative shortcuts in BlujayBinding::keys, so display it as "Pipe".
    { Qt::Key_Bar, "Pipe"sv, "Pipe"sv, "|"sv },
    { Qt::Key_QuoteLeft, "`"sv, "`"sv, "`"sv },
    { Qt::Key_AsciiTilde, "~"sv, "~"sv, "~"sv },
    { Qt::Key_Exclam, "!"sv, "!"sv, "!"sv },
    { Qt::Key_At, "@"sv, "@"sv, "@"sv },
    { Qt::Key_NumberSign, "#"sv, "#"sv, "#"sv },
    { Qt::Key_Dollar, "$"sv, "$"sv, "$"sv },
    { Qt::Key_Percent, "%"sv, "%"sv, "%"sv },
    { Qt::Key_AsciiCircum, "^"sv, "^"sv, "^"sv },
    { Qt::Key_Ampersand, "&"sv, "&"sv, "&"sv },
    { Qt::Key_Asterisk, "*"sv, "*"sv, "*"sv },
    { Qt::Key_ParenLeft, "("sv, "("sv, "("sv },
    { Qt::Key_ParenRight, ")"sv, ")"sv, ")"sv },
    { Qt::Key_Underscore, "_"sv, "_"sv, "_"sv },
    { Qt::Key_Less, "<"sv, "<"sv, "<"sv },
    { Qt::Key_Greater, ">"sv, ">"sv, ">"sv },
    { Qt::Key_Minus, "-"sv, "-"sv, "-"sv },
    { Qt::Key_Equal, "="sv, "="sv, "="sv },
    { Qt::Key_Plus, "+"sv, "+"sv, "+"sv },
});

// Symbols such as ? and + take Shift on some layouts and not on others, so their Shift is not part of the key.
static bool is_letter_key(int key)
{
    return key >= Qt::Key_A && key <= Qt::Key_Z;
}

static BlujayKeyStroke normalize_stroke(BlujayKeyStroke stroke)
{
    auto mods = stroke.modifiers & (Qt::ShiftModifier | Qt::AltModifier);
    if (!is_letter_key(stroke.key))
        mods &= ~Qt::ShiftModifier;
    return { stroke.key, mods };
}

static Optional<String> key_token_for_qt_key(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        char ch = static_cast<char>('A' + (key - Qt::Key_A));
        return MUST(String::from_utf8(StringView { &ch, 1 }));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        char ch = static_cast<char>('0' + (key - Qt::Key_0));
        return MUST(String::from_utf8(StringView { &ch, 1 }));
    }
    for (auto const& entry : s_named_keys) {
        if (entry.qt_key == key)
            return MUST(String::from_utf8(entry.token));
    }
    return {};
}

static Optional<int> qt_key_from_token(StringView token)
{
    if (token.length() == 1) {
        auto ch = token[0];
        if (ch >= 'A' && ch <= 'Z')
            return Qt::Key_A + (ch - 'A');
        if (ch >= 'a' && ch <= 'z')
            return Qt::Key_A + (ch - 'a');
        if (ch >= '0' && ch <= '9')
            return Qt::Key_0 + (ch - '0');
    }
    for (auto const& entry : s_named_keys) {
        if (entry.token == token)
            return entry.qt_key;
    }
    return {};
}

static Optional<String> display_key_for_qt_key(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        char ch = static_cast<char>('A' + (key - Qt::Key_A));
        return MUST(String::from_utf8(StringView { &ch, 1 }));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        char ch = static_cast<char>('0' + (key - Qt::Key_0));
        return MUST(String::from_utf8(StringView { &ch, 1 }));
    }
    for (auto const& entry : s_named_keys) {
        if (entry.qt_key == key)
            return MUST(String::from_utf8(entry.display));
    }
    return {};
}

static String format_stroke_keys(BlujayKeyStroke stroke)
{
    stroke = normalize_stroke(stroke);
    auto key_label = display_key_for_qt_key(stroke.key);
    if (!key_label.has_value())
        return {};
    StringBuilder builder;
    if (stroke.modifiers & Qt::AltModifier)
        builder.append("Alt "sv);
    if (stroke.modifiers & Qt::ShiftModifier)
        builder.append("Shift "sv);
    builder.append(*key_label);
    return MUST(builder.to_string());
}

static Optional<String> reserved_stroke_error(BlujayKeyStroke stroke)
{
    stroke = normalize_stroke(stroke);
    switch (stroke.key) {
    case Qt::Key_Escape:
        return "Esc is reserved for closing your tabs."_string;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return "Enter is reserved for opening the selected item."_string;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return "Tab is reserved for switching between Desk and Shelf."_string;
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        return "Arrow and page keys are reserved for moving through the list."_string;
    case Qt::Key_F18:
    case Qt::Key_Launch9:
        return "That key is reserved for toggling your tabs."_string;
    default:
        break;
    }

    if (stroke.modifiers == Qt::NoModifier) {
        if (stroke.key >= Qt::Key_1 && stroke.key <= Qt::Key_9)
            return "1–9 are reserved for Shelf shortcuts."_string;
        if (stroke.key == Qt::Key_0 || stroke.key == Qt::Key_Plus || stroke.key == Qt::Key_Equal || stroke.key == Qt::Key_Minus)
            return "Zoom keys (+, -, 0) are reserved."_string;
    }

#if !defined(AK_OS_MACOS)
    if (stroke.modifiers == Qt::AltModifier && (stroke.key == Qt::Key_Left || stroke.key == Qt::Key_Right))
        return "Alt ← and Alt → are reserved for Back and Forward."_string;
#endif

    if (!key_token_for_qt_key(stroke.key).has_value())
        return "That key cannot be assigned as a shortcut."_string;
    return {};
}

static Optional<BlujayBinding> default_primary_binding_for(BlujayCommand command)
{
    for (auto const& binding : s_default_command_bindings) {
        if (binding.command == command && !binding.keys.is_empty())
            return binding;
    }
    return {};
}

static StringView description_for_command(BlujayCommand command)
{
    if (auto primary = default_primary_binding_for(command); primary.has_value())
        return primary->description;
    return "another shortcut"sv;
}

struct KeymapState {
    ByteString persistence_path;
    HashMap<BlujayCommand, BlujayKeyStroke> overrides;
    Vector<String> owned_key_labels;
    Vector<BlujayBinding> active_bindings;
    bool initialized { false };

    void rebuild_active_bindings()
    {
        active_bindings.clear();
        owned_key_labels.clear();
        // Reserve upfront so StringView entries in active_bindings never dangle as owned_key_labels grows.
        owned_key_labels.ensure_capacity(overrides.size());
        active_bindings.ensure_capacity(s_default_command_bindings.size());

        for (auto const& default_binding : s_default_command_bindings) {
            auto custom = overrides.get(default_binding.command);
            if (!custom.has_value()) {
                active_bindings.append(default_binding);
                continue;
            }
            // A custom binding replaces all default keys for this command with the single chosen key stroke.
            if (default_binding.keys.is_empty())
                continue;
            auto normalized = normalize_stroke(*custom);
            owned_key_labels.append(format_stroke_keys(normalized));
            auto replaced = default_binding;
            replaced.key = normalized.key;
            replaced.modifiers = normalized.modifiers;
            replaced.keys = owned_key_labels.last().bytes_as_string_view();
            active_bindings.append(replaced);
        }
        initialized = true;
    }

    void ensure_initialized()
    {
        if (!initialized)
            rebuild_active_bindings();
    }
};

static KeymapState& keymap_state()
{
    static KeymapState* state = new KeymapState();
    state->ensure_initialized();
    return *state;
}

Optional<StringView> blujay_command_id(BlujayCommand command)
{
    for (auto const& meta : s_rebindable_commands) {
        if (meta.command == command)
            return meta.id;
    }
    return {};
}

Optional<BlujayCommand> blujay_command_from_id(StringView id)
{
    for (auto const& meta : s_rebindable_commands) {
        if (meta.id == id)
            return meta.command;
    }
    return {};
}

BlujayParsedKeyStroke blujay_key_stroke_from_dom_event(StringView key, StringView code, bool shift, bool alt, bool ctrl, bool meta)
{
    if (key.is_empty() || key == "Shift"sv || key == "Control"sv || key == "Alt"sv || key == "Meta"sv || key == "AltGraph"sv || key == "CapsLock"sv || key == "NumLock"sv || key == "ScrollLock"sv || key == "Dead"sv || key == "Unidentified"sv)
        return {};

    if (ctrl || meta) {
#if defined(AK_OS_MACOS)
        return { {}, "Press a single key (with Shift or Option if you like), without ⌘ or Ctrl."_string };
#else
        return { {}, "Press a single key (with Shift or Alt if you like), without Ctrl or Super."_string };
#endif
    }

    Optional<int> qt_key;

    // On macOS (and some Linux layouts), Option/Alt+letter produces a composed character in event.key,
    // so check physical event.code ("KeyA".."KeyZ", "Digit0".."Digit9") when Alt is held.
    if (alt && code.starts_with("Key"sv) && code.length() == 4) {
        auto ch = code[3];
        if (ch >= 'A' && ch <= 'Z')
            qt_key = Qt::Key_A + (ch - 'A');
    } else if (alt && code.starts_with("Digit"sv) && code.length() == 6) {
        auto ch = code[5];
        if (ch >= '0' && ch <= '9')
            qt_key = Qt::Key_0 + (ch - '0');
    }

    if (!qt_key.has_value()) {
        if (key == "Escape"sv)
            qt_key = Qt::Key_Escape;
        else if (key == "Enter"sv)
            qt_key = Qt::Key_Return;
        else if (key == "Tab"sv)
            qt_key = Qt::Key_Tab;
        else if (key == "ArrowUp"sv)
            qt_key = Qt::Key_Up;
        else if (key == "ArrowDown"sv)
            qt_key = Qt::Key_Down;
        else if (key == "PageUp"sv)
            qt_key = Qt::Key_PageUp;
        else if (key == "PageDown"sv)
            qt_key = Qt::Key_PageDown;
        else if (key == "F18"sv)
            qt_key = Qt::Key_F18;
    }

    if (!qt_key.has_value() && key.length() == 1) {
        auto ch = key[0];
        if (ch >= 'a' && ch <= 'z')
            qt_key = Qt::Key_A + (ch - 'a');
        else if (ch >= 'A' && ch <= 'Z')
            qt_key = Qt::Key_A + (ch - 'A');
        else if (ch >= '0' && ch <= '9')
            qt_key = Qt::Key_0 + (ch - '0');
    }

    if (!qt_key.has_value()) {
        for (auto const& entry : s_named_keys) {
            if (entry.dom_key == key) {
                qt_key = entry.qt_key;
                break;
            }
        }
    }

    if (!qt_key.has_value() && code == "Space"sv)
        qt_key = Qt::Key_Space;

    if (!qt_key.has_value())
        return { {}, "That key cannot be assigned as a shortcut."_string };

    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    if (shift && is_letter_key(*qt_key))
        modifiers |= Qt::ShiftModifier;
    if (alt)
        modifiers |= Qt::AltModifier;

    return { normalize_stroke({ *qt_key, modifiers }), {} };
}

static BlujayRebindResult apply_override_internal(BlujayCommand command, BlujayKeyStroke raw_stroke, bool persist)
{
    if (!blujay_command_id(command).has_value())
        return { false, "That shortcut cannot be changed."_string };

    auto stroke = normalize_stroke(raw_stroke);
    if (auto reserved = reserved_stroke_error(stroke); reserved.has_value())
        return { false, *reserved };

    auto& state = keymap_state();

    // Check for conflicts against all other commands currently active in the table.
    for (auto const& existing : state.active_bindings) {
        if (existing.command == command)
            continue;
        auto existing_stroke = normalize_stroke({ existing.key, existing.modifiers });
        if (existing_stroke == stroke) {
            auto label = format_stroke_keys(stroke);
            auto desc = description_for_command(existing.command);
            return { false, MUST(String::formatted("{} is already used by “{}”.", label, desc)) };
        }
    }

    // If the user picked this command's own default primary stroke, clear any override so it returns cleanly to default.
    if (auto primary = default_primary_binding_for(command); primary.has_value()) {
        if (normalize_stroke({ primary->key, primary->modifiers }) == stroke) {
            state.overrides.remove(command);
            state.rebuild_active_bindings();
            if (persist)
                save_blujay_keymap();
            return { true, {} };
        }
    }

    state.overrides.set(command, stroke);
    state.rebuild_active_bindings();
    if (persist)
        save_blujay_keymap();
    return { true, {} };
}

BlujayRebindResult set_blujay_command_binding(StringView command_id, BlujayKeyStroke stroke)
{
    auto command = blujay_command_from_id(command_id);
    if (!command.has_value())
        return { false, "Unknown shortcut."_string };
    return apply_override_internal(*command, stroke, true);
}

bool reset_blujay_command_binding(StringView command_id)
{
    auto command = blujay_command_from_id(command_id);
    if (!command.has_value())
        return false;
    auto& state = keymap_state();
    if (!state.overrides.remove(*command))
        return false;
    state.rebuild_active_bindings();
    save_blujay_keymap();
    return true;
}

void reset_all_blujay_command_bindings()
{
    auto& state = keymap_state();
    if (state.overrides.is_empty())
        return;
    state.overrides.clear();
    state.rebuild_active_bindings();
    save_blujay_keymap();
}

bool has_custom_blujay_bindings()
{
    return !keymap_state().overrides.is_empty();
}

void load_blujay_keymap(ByteString path)
{
    auto& state = keymap_state();
    state.persistence_path = move(path);
    state.overrides.clear();
    state.rebuild_active_bindings();

    if (state.persistence_path.is_empty())
        return;

    auto json = WebView::read_json_file(state.persistence_path);
    if (json.is_error())
        return;
    if (json.value().get_integer<i64>("version"sv) != 1)
        return;
    auto bindings = json.value().get_object("bindings"sv);
    if (!bindings.has_value())
        return;

    bindings->for_each_member([&](String const& id, JsonValue const& value) {
        if (!value.is_object())
            return;
        auto command = blujay_command_from_id(id);
        if (!command.has_value())
            return;
        auto const& obj = value.as_object();
        auto key_str = obj.get_string("key"sv);
        if (!key_str.has_value())
            return;
        auto qt_key = qt_key_from_token(*key_str);
        if (!qt_key.has_value())
            return;
        Qt::KeyboardModifiers modifiers = Qt::NoModifier;
        if (obj.get_bool("shift"sv).value_or(false))
            modifiers |= Qt::ShiftModifier;
        if (obj.get_bool("alt"sv).value_or(false))
            modifiers |= Qt::AltModifier;
        (void)apply_override_internal(*command, { *qt_key, modifiers }, false);
    });
}

void save_blujay_keymap()
{
    auto const& state = keymap_state();
    if (state.persistence_path.is_empty())
        return;

    JsonObject bindings;
    for (auto const& [command, stroke] : state.overrides) {
        auto id = blujay_command_id(command);
        auto token = key_token_for_qt_key(stroke.key);
        if (!id.has_value() || !token.has_value())
            continue;
        JsonObject entry;
        entry.set("key"sv, *token);
        if (stroke.modifiers & Qt::ShiftModifier)
            entry.set("shift"sv, true);
        if (stroke.modifiers & Qt::AltModifier)
            entry.set("alt"sv, true);
        bindings.set(MUST(String::from_utf8(*id)), move(entry));
    }

    JsonObject root;
    root.set("version"sv, 1);
    root.set("bindings"sv, move(bindings));
    if (auto result = WebView::write_json_file(state.persistence_path, root); result.is_error())
        dbgln("Unable to persist Blujay keymap: {}", result.error());
}

ReadonlySpan<BlujayBinding> blujay_command_bindings()
{
    return keymap_state().active_bindings.span();
}

String blujay_key_label_for(BlujayCommand command)
{
    for (auto const& binding : blujay_command_bindings()) {
        if (binding.command != command || binding.keys.is_empty())
            continue;
        auto first_alt = binding.keys.split_view('|').first();
        StringBuilder builder;
        bool first_token = true;
        first_alt.for_each_split_view(' ', SplitBehavior::Nothing, [&](StringView token) {
            if (!first_token)
                builder.append('+');
            builder.append(token);
            first_token = false;
        });
        return MUST(builder.to_string());
    }
    return {};
}

Optional<BlujayBinding const&> blujay_binding_for(QKeyEvent const& event)
{
    auto key = event.key();
    auto modifiers = event.modifiers() & (Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier | Qt::KeypadModifier);
    for (auto const& binding : blujay_command_bindings()) {
        if (binding.key != key)
            continue;
        auto wanted = binding.modifiers;
        auto pressed = modifiers;
        if (!is_letter_key(key) && key != Qt::Key_Backtab) {
            wanted &= ~Qt::ShiftModifier;
            pressed &= ~Qt::ShiftModifier;
        }
        // NB: Keys on the keypad, other than its Enter, mean the same as the ones on the main keyboard.
        if (!(wanted & Qt::KeypadModifier))
            pressed &= ~Qt::KeypadModifier;
        if (wanted == pressed)
            return binding;
    }
    return {};
}

BlujayCommandModeResolution blujay_command_mode_resolution_for(QKeyEvent const& event)
{
    // Keep explicit Ctrl/Cmd combos (e.g. Ctrl+C copy selection, Ctrl+Left hold-to-scrub history) passing through normally.
    if (event.modifiers() & Qt::ControlModifier)
        return {};

    auto mods = event.modifiers() & (Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    if (mods == Qt::NoModifier) {
        if (event.key() == Qt::Key_Left)
            return { BlujayCommandModeAction::HistoryBack, {} };
        if (event.key() == Qt::Key_Right)
            return { BlujayCommandModeAction::HistoryForward, {} };
    }

    auto binding = blujay_binding_for(event);
    if (!binding.has_value())
        return {};

    switch (binding->command) {
    case BlujayCommand::SelectPrevious:
    case BlujayCommand::SelectNext:
    case BlujayCommand::SelectPageUp:
    case BlujayCommand::SelectPageDown:
    case BlujayCommand::ToggleCollapse:
    case BlujayCommand::Activate:
    case BlujayCommand::SwitchPane:
    case BlujayCommand::NavigateIn:
    case BlujayCommand::NavigateOut:
    case BlujayCommand::EditShelfAddress:
    case BlujayCommand::Close:
        return {};
    case BlujayCommand::Back:
        return { BlujayCommandModeAction::HistoryBack, {} };
    case BlujayCommand::Forward:
        return { BlujayCommandModeAction::HistoryForward, {} };
    default:
        return { BlujayCommandModeAction::ExecuteBinding, *binding };
    }
}

#if !defined(AK_OS_MACOS)
// xkb names keys by their evdev code plus 8, so KEY_F18 (188) is 196, whatever the layout makes of it.
static constexpr quint32 XKB_KEYCODE_F18 = 196;
#endif

// On macOS, physical Ctrl (Qt::MetaModifier) stays held while cycling the switcher, so ⌘W still closes the selected tab.
static bool is_close_tab_modifiers(Qt::KeyboardModifiers modifiers)
{
#if defined(AK_OS_MACOS)
    return (modifiers & ~Qt::MetaModifier) == Qt::ControlModifier;
#else
    return modifiers == Qt::ControlModifier;
#endif
}

bool blujay_is_toggle_key(QKeyEvent const& event)
{
#if defined(AK_OS_MACOS)
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9;
#else
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9 || event.nativeScanCode() == XKB_KEYCODE_F18;
#endif
}

Optional<BlujayGlobalAction> blujay_global_action_for(QKeyEvent const& event)
{
    if (blujay_is_toggle_key(event))
        return BlujayGlobalAction::Toggle;

    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_L)
        return BlujayGlobalAction::OpenCurrent;
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_T)
        return BlujayGlobalAction::OpenNew;
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_P)
        return BlujayGlobalAction::OpenNewPrivate;
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_I)
        return BlujayGlobalAction::OpenNewIsolated;
    if ((modifiers & ~Qt::ShiftModifier) == Qt::ControlModifier && event.key() == Qt::Key_Slash)
        return BlujayGlobalAction::OpenNew;
#if !defined(AK_OS_MACOS)
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_Tab)
        return BlujayGlobalAction::RecentForward;
    if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && (event.key() == Qt::Key_Backtab || event.key() == Qt::Key_Tab))
        return BlujayGlobalAction::RecentBack;
#endif
    if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && event.key() == Qt::Key_C)
        return BlujayGlobalAction::CopyUrl;
    if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && event.key() == Qt::Key_N)
        return BlujayGlobalAction::NewPrivateFolder;
    if (modifiers == Qt::ControlModifier && event.key() == Qt::Key_K)
        return BlujayGlobalAction::ToggleCommandMode;
    return {};
}

Optional<BlujayCommand> blujay_editing_command_for(QKeyEvent const& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    switch (event.key()) {
    case Qt::Key_Escape:
        return BlujayCommand::Close;
    case Qt::Key_Down:
        return BlujayCommand::SelectNext;
    case Qt::Key_Up:
        return BlujayCommand::SelectPrevious;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return BlujayCommand::SwitchPane;
    case Qt::Key_PageDown:
        return BlujayCommand::SelectPageDown;
    case Qt::Key_PageUp:
        return BlujayCommand::SelectPageUp;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return BlujayCommand::Activate;
    case Qt::Key_F5:
        return BlujayCommand::Reload;
    case Qt::Key_W:
        if (is_close_tab_modifiers(modifiers))
            return BlujayCommand::CloseTab;
        return {};
    case Qt::Key_R:
        if (modifiers == Qt::ControlModifier)
            return BlujayCommand::Reload;
        return {};
#if defined(AK_OS_MACOS)
    case Qt::Key_BracketLeft:
        if (modifiers == Qt::ControlModifier)
            return BlujayCommand::Back;
        return {};
    case Qt::Key_BracketRight:
        if (modifiers == Qt::ControlModifier)
            return BlujayCommand::Forward;
        return {};
#else
    case Qt::Key_Left:
        if (modifiers == Qt::AltModifier)
            return BlujayCommand::Back;
        return {};
    case Qt::Key_Right:
        if (modifiers == Qt::AltModifier)
            return BlujayCommand::Forward;
        return {};
#endif
    default:
        return {};
    }
}

// What a key is for. about:shortcuts shows each group as a card, under the group's own color and icon.
enum class ShortcutGroup : u8 {
    Open,
    Organize,
    Move,
    Page,
    Close,
    Copy,
    Browser,
    Address,
    Recent,
};

struct ListedGroup {
    ShortcutGroup group;
    // How the page picks the group's color and icon.
    StringView id;
    StringView title;
};

// In the order the page lists them, two to a row, so neighbors are about as long as each other.
static constexpr auto s_overlay_groups = to_array<ListedGroup>({
    { ShortcutGroup::Open, "open"sv, "Open"sv },
    { ShortcutGroup::Organize, "organize"sv, "Organize"sv },
    { ShortcutGroup::Move, "move"sv, "Move around"sv },
    { ShortcutGroup::Page, "page"sv, "Page"sv },
    { ShortcutGroup::Close, "close"sv, "Close and undo"sv },
    { ShortcutGroup::Copy, "copy"sv, "Copy and export"sv },
    { ShortcutGroup::Browser, "browser"sv, "Browser"sv },
    { ShortcutGroup::Address, "address"sv, "Typing an address"sv },
});

static constexpr auto s_page_groups = to_array<ListedGroup>({
    { ShortcutGroup::Open, "open"sv, "Open"sv },
    { ShortcutGroup::Recent, "move"sv, "History, tabs and links"sv },
});

// NB: This has no default case, so that a new command does not compile until it has a group.
static ShortcutGroup group_for(BlujayCommand command)
{
    switch (command) {
    case BlujayCommand::NewTabAddress:
    case BlujayCommand::NewPrivateTab:
    case BlujayCommand::NewIsolatedTab:
    case BlujayCommand::EditAddress:
    case BlujayCommand::PasteAddress:
        return ShortcutGroup::Open;
    case BlujayCommand::SaveToShelf:
    case BlujayCommand::SaveBranchToShelf:
    case BlujayCommand::NewFolder:
    case BlujayCommand::RenameItem:
    case BlujayCommand::EditShelfAddress:
        return ShortcutGroup::Organize;
    case BlujayCommand::SelectNext:
    case BlujayCommand::SelectPrevious:
    case BlujayCommand::SelectPageDown:
    case BlujayCommand::SelectPageUp:
    case BlujayCommand::Activate:
    case BlujayCommand::GoToShelfItem:
    case BlujayCommand::SwitchPane:
    case BlujayCommand::ToggleCollapse:
    case BlujayCommand::NavigateIn:
    case BlujayCommand::NavigateOut:
    case BlujayCommand::Close:
        return ShortcutGroup::Move;
    case BlujayCommand::Reload:
    case BlujayCommand::HardReload:
    case BlujayCommand::FindInPage:
    case BlujayCommand::ZoomIn:
    case BlujayCommand::ZoomOut:
    case BlujayCommand::ResetZoom:
    case BlujayCommand::Back:
    case BlujayCommand::Forward:
    case BlujayCommand::ToggleMute:
        return ShortcutGroup::Page;
    case BlujayCommand::CloseTab:
    case BlujayCommand::CloseBranch:
    case BlujayCommand::Undo:
    case BlujayCommand::ReopenClosedTab:
        return ShortcutGroup::Close;
    case BlujayCommand::CopyUrl:
    case BlujayCommand::CopyMarkdown:
    case BlujayCommand::ExportMarkdown:
    case BlujayCommand::SaveMarkdownFile:
        return ShortcutGroup::Copy;
    case BlujayCommand::History:
    case BlujayCommand::Downloads:
    case BlujayCommand::Settings:
    case BlujayCommand::NewWindow:
    case BlujayCommand::NewPrivateFolder:
    case BlujayCommand::ToggleCommandMode:
    case BlujayCommand::ShowShortcuts:
        return ShortcutGroup::Browser;
    }
    VERIFY_NOT_REACHED();
}

struct ListedShortcut {
    ShortcutGroup group;
    StringView keys;
    StringView description;
    Optional<StringView> command_id {};
    bool is_custom { false };
    StringView default_keys {};
};

#if defined(AK_OS_MACOS)
#    define BLUJAY_PRIMARY_MOD "⌘"
#    define BLUJAY_CTRL_MOD "⌃"
#else
#    define BLUJAY_PRIMARY_MOD "Ctrl"
#    define BLUJAY_CTRL_MOD "Ctrl"
#endif

// Keys that work while looking at the page, outside the overlay. A no-break space joins the words of one key.
static constexpr auto s_page_shortcuts = to_array<ListedShortcut>({
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " L"sv, "Edit address"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " T|" BLUJAY_PRIMARY_MOD " /"sv, "Find or open a tab"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " P"sv, "New Private tab"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " I"sv, "New Isolated tab"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " Shift N"sv, "New Private folder"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " K"sv, "Toggle Command Mode"sv },
    { ShortcutGroup::Open, BLUJAY_PRIMARY_MOD " 1–9"sv, "Open Shelf item. Hold for folders"sv },
    { ShortcutGroup::Recent, BLUJAY_PRIMARY_MOD " ←|" BLUJAY_PRIMARY_MOD " →"sv, "Back or forward. Hold for history"sv },
    { ShortcutGroup::Recent, BLUJAY_CTRL_MOD " Tab"sv, "Recent tabs. Let go to switch"sv },
    { ShortcutGroup::Recent, BLUJAY_CTRL_MOD " Shift Tab"sv, "Recent tabs, in reverse"sv },
    { ShortcutGroup::Recent, BLUJAY_PRIMARY_MOD " Click|Middle click"sv, "Open link in background"sv },
    { ShortcutGroup::Recent, BLUJAY_PRIMARY_MOD " Shift Click"sv, "Open link and switch to it"sv },
    { ShortcutGroup::Recent, BLUJAY_PRIMARY_MOD " Shift C"sv, "Copy address"sv },
});

// Keys that work while typing in the overlay's address bar.
static constexpr auto s_address_shortcuts = to_array<ListedShortcut>({
    { ShortcutGroup::Address, "Enter"sv, "Go"sv },
    { ShortcutGroup::Address, BLUJAY_PRIMARY_MOD " Enter"sv, "Go, in a new tab"sv },
    { ShortcutGroup::Address, "↑|↓"sv, "Previous or next row"sv },
    { ShortcutGroup::Address, "Esc"sv, "Stop typing"sv },
});

// The ways to press a shortcut, each an array of the keys to press together.
static JsonArray keys_as_json(StringView keys)
{
    JsonArray alternatives;
    keys.for_each_split_view('|', SplitBehavior::Nothing, [&](StringView alternative) {
        JsonArray combination;
        alternative.for_each_split_view(' ', SplitBehavior::Nothing, [&](StringView key) {
            combination.must_append(MUST(String::from_utf8(key)));
        });
        alternatives.must_append(move(combination));
    });
    return alternatives;
}

static JsonObject shortcut_as_json(ListedShortcut const& listed)
{
    JsonObject shortcut;
    shortcut.set("keys"sv, keys_as_json(listed.keys));
    shortcut.set("description"sv, MUST(String::from_utf8(listed.description)));
    if (listed.command_id.has_value()) {
        shortcut.set("commandId"sv, MUST(String::from_utf8(*listed.command_id)));
        shortcut.set("rebindable"sv, true);
        shortcut.set("isCustom"sv, listed.is_custom);
        if (listed.is_custom && !listed.default_keys.is_empty())
            shortcut.set("defaultKeys"sv, keys_as_json(listed.default_keys));
    } else {
        shortcut.set("rebindable"sv, false);
        shortcut.set("isCustom"sv, false);
    }
    return shortcut;
}

static StringView overlay_group_id(ShortcutGroup group)
{
    for (auto const& overlay_group : s_overlay_groups) {
        if (overlay_group.group == group)
            return overlay_group.id;
    }
    VERIFY_NOT_REACHED();
}

static JsonArray groups_as_json(ReadonlySpan<ListedGroup> groups, ReadonlySpan<ListedShortcut> shortcuts)
{
    JsonArray array;
    for (auto const& group : groups) {
        JsonArray group_shortcuts;
        for (auto const& shortcut : shortcuts) {
            if (shortcut.group == group.group)
                group_shortcuts.must_append(shortcut_as_json(shortcut));
        }
        JsonObject object;
        object.set("id"sv, MUST(String::from_utf8(group.id)));
        object.set("title"sv, MUST(String::from_utf8(group.title)));
        object.set("shortcuts"sv, move(group_shortcuts));
        array.must_append(move(object));
    }
    return array;
}

JsonValue blujay_shortcuts_as_json()
{
    auto const& state = keymap_state();
    Vector<ListedShortcut> overlay_shortcuts;
    for (auto const& binding : state.active_bindings) {
        if (binding.keys.is_empty())
            continue;
        auto command_id = blujay_command_id(binding.command);
        bool is_custom = state.overrides.contains(binding.command);
        StringView default_keys;
        if (is_custom) {
            if (auto primary = default_primary_binding_for(binding.command); primary.has_value())
                default_keys = primary->keys;
        }
        overlay_shortcuts.append({
            .group = group_for(binding.command),
            .keys = binding.keys,
            .description = binding.description,
            .command_id = command_id,
            .is_custom = is_custom,
            .default_keys = default_keys,
        });
    }
    overlay_shortcuts.append(s_address_shortcuts.data(), s_address_shortcuts.size());

    auto undo_label = blujay_key_label_for(BlujayCommand::Undo);
    auto step_out_label = blujay_key_label_for(BlujayCommand::NavigateOut);
    struct DynamicStarter {
        BlujayCommand command;
        StringView title;
        String detail;
    };
    Array<DynamicStarter, 3> starters_spec { {
        { BlujayCommand::NewTabAddress, "Go somewhere"sv, "Find a tab, or open a new one."_string },
        { BlujayCommand::CloseTab, "Close the tab"sv, MUST(String::formatted("{} brings it back.", undo_label)) },
        { BlujayCommand::NavigateIn, "Step in"sv, MUST(String::formatted("Focus on one tab or folder. {} steps out.", step_out_label)) },
    } };

    JsonArray starters;
    for (auto const& starter : starters_spec) {
        for (auto const& binding : state.active_bindings) {
            if (binding.command != starter.command || binding.keys.is_empty())
                continue;
            JsonObject obj;
            obj.set("keys"sv, keys_as_json(binding.keys.split_view('|').first()));
            obj.set("description"sv, MUST(String::from_utf8(starter.title)));
            obj.set("group"sv, MUST(String::from_utf8(overlay_group_id(group_for(starter.command)))));
            obj.set("detail"sv, starter.detail);
            starters.must_append(move(obj));
            break;
        }
    }

    JsonObject shortcuts;
    shortcuts.set("modifier"sv, BLUJAY_PRIMARY_MOD ""_string);
    shortcuts.set("hasCustomBindings"sv, !state.overrides.is_empty());
    shortcuts.set("starters"sv, move(starters));
    shortcuts.set("overlay"sv, groups_as_json(s_overlay_groups, overlay_shortcuts));
    shortcuts.set("page"sv, groups_as_json(s_page_groups, s_page_shortcuts));
    return shortcuts;

#undef BLUJAY_PRIMARY_MOD
#undef BLUJAY_CTRL_MOD
}

}
