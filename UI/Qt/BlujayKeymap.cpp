/*
 * Blujay: the keys the overlay answers, in one table that the overlay acts on and about:shortcuts lists.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/Platform.h>
#include <AK/Vector.h>
#include <UI/Qt/BlujayKeymap.h>

#include <QKeyEvent>

namespace Ladybird {

// NB: In `keys`, the keys to press together are separated by spaces, and different ways to press it by |.
static constexpr auto s_command_bindings = to_array<BlujayBinding>({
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
    { Qt::Key_Question, Qt::NoModifier, BlujayCommand::ShowShortcuts, 0, "?"sv, "This page"sv },
    { Qt::Key_Escape, Qt::NoModifier, BlujayCommand::Close, 0, "Esc"sv, "Back to the page"sv },
});

ReadonlySpan<BlujayBinding> blujay_command_bindings()
{
    return s_command_bindings;
}

// Symbols such as ? and + take Shift on some layouts and not on others, so their Shift is not part of the key.
static bool is_letter_key(int key)
{
    return key >= Qt::Key_A && key <= Qt::Key_Z;
}

Optional<BlujayBinding const&> blujay_binding_for(QKeyEvent const& event)
{
    auto key = event.key();
    auto modifiers = event.modifiers() & (Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier | Qt::KeypadModifier);
    for (auto const& binding : s_command_bindings) {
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
    case BlujayCommand::ShowShortcuts:
        return ShortcutGroup::Browser;
    }
    VERIFY_NOT_REACHED();
}

struct ListedShortcut {
    ShortcutGroup group;
    StringView keys;
    StringView description;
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

struct StarterShortcut {
    BlujayCommand command;
    StringView title;
    StringView detail;
};

// The overlay keys to learn first, which the page shows above the full list.
static constexpr auto s_starter_shortcuts = to_array<StarterShortcut>({
    { BlujayCommand::NewTabAddress, "Go somewhere"sv, "Find a tab, or open a new one."sv },
    { BlujayCommand::CloseTab, "Close the tab"sv, "U brings it back."sv },
    { BlujayCommand::NavigateIn, "Step in"sv, "Focus on one tab or folder. ← steps out."sv },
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

static JsonObject shortcut_as_json(StringView keys, StringView description)
{
    JsonObject shortcut;
    shortcut.set("keys"sv, keys_as_json(keys));
    shortcut.set("description"sv, MUST(String::from_utf8(description)));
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
                group_shortcuts.must_append(shortcut_as_json(shortcut.keys, shortcut.description));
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
    Vector<ListedShortcut> overlay_shortcuts;
    for (auto const& binding : s_command_bindings) {
        if (!binding.keys.is_empty())
            overlay_shortcuts.append({ group_for(binding.command), binding.keys, binding.description });
    }
    overlay_shortcuts.append(s_address_shortcuts.data(), s_address_shortcuts.size());

    JsonArray starters;
    for (auto const& starter : s_starter_shortcuts) {
        // The first way to press the first key listed for the command.
        for (auto const& binding : s_command_bindings) {
            if (binding.command != starter.command || binding.keys.is_empty())
                continue;
            auto shortcut = shortcut_as_json(binding.keys.split_view('|').first(), starter.title);
            shortcut.set("group"sv, MUST(String::from_utf8(overlay_group_id(group_for(starter.command)))));
            shortcut.set("detail"sv, MUST(String::from_utf8(starter.detail)));
            starters.must_append(move(shortcut));
            break;
        }
    }

    JsonObject shortcuts;
    shortcuts.set("modifier"sv, BLUJAY_PRIMARY_MOD ""_string);
    shortcuts.set("starters"sv, move(starters));
    shortcuts.set("overlay"sv, groups_as_json(s_overlay_groups, overlay_shortcuts));
    shortcuts.set("page"sv, groups_as_json(s_page_groups, s_page_shortcuts));
    return shortcuts;

#undef BLUJAY_PRIMARY_MOD
#undef BLUJAY_CTRL_MOD
}

}
