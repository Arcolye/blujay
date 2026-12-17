/*
 * Blujay: the keys the overlay answers, in one table that the overlay acts on and about:shortcuts lists.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/Platform.h>
#include <UI/Qt/BlujayKeymap.h>

#include <QKeyEvent>

namespace Ladybird {

// NB: In `keys`, the keys to press together are separated by spaces.
static constexpr auto s_command_bindings = to_array<BlujayBinding>({
    { Qt::Key_L, Qt::NoModifier, BlujayCommand::EditAddress, 0, "L"sv, "Edit the address of the selected page"sv },
    { Qt::Key_T, Qt::NoModifier, BlujayCommand::NewTabAddress, 0, "T"sv, "Jump to a tab or Shelf item, or open a new tab"sv },
    { Qt::Key_P, Qt::NoModifier, BlujayCommand::NewPrivateTab, 0, "P"sv, "Open a new private tab"sv },
    { Qt::Key_I, Qt::NoModifier, BlujayCommand::NewIsolatedTab, 0, "I"sv, "Open a new isolated tab"sv },
    { Qt::Key_Slash, Qt::NoModifier, BlujayCommand::NewTabAddress, 0, "/"sv, "Same as T: jump to a tab, Shelf item, or open a new tab"sv },
    { Qt::Key_Tab, Qt::NoModifier, BlujayCommand::SwitchPane, 0, "Tab"sv, "Switch focus between Desk and Shelf"sv },
    { Qt::Key_Backtab, Qt::ShiftModifier, BlujayCommand::SwitchPane, 0, {}, {} },
    { Qt::Key_Space, Qt::NoModifier, BlujayCommand::ToggleCollapse, 0, "Space"sv, "Fold or unfold the selected tab or folder"sv },
    { Qt::Key_Right, Qt::NoModifier, BlujayCommand::NavigateIn, 0, "→"sv, "Expand a collapsed row, or step into a Desk folder (promoting a tab if needed)"sv },
    { Qt::Key_Left, Qt::NoModifier, BlujayCommand::NavigateOut, 0, "←"sv, "Step out of a Desk folder, or fold / jump to parent"sv },
    { Qt::Key_Backspace, Qt::NoModifier, BlujayCommand::NavigateOut, 0, "Backspace"sv, "Step out of a Desk folder"sv },
    { Qt::Key_S, Qt::NoModifier, BlujayCommand::SaveToShelf, 0, "S"sv, "Save the selected Desk tab to the Shelf"sv },
    { Qt::Key_S, Qt::ShiftModifier, BlujayCommand::SaveBranchToShelf, 0, "Shift S"sv, "Save the selected tab and its children as a Shelf folder"sv },
    { Qt::Key_G, Qt::NoModifier, BlujayCommand::NewFolder, 0, "G"sv, "Create a new folder on the Desk or Shelf"sv },
    { Qt::Key_E, Qt::NoModifier, BlujayCommand::RenameItem, 0, "E"sv, "Rename the selected Desk task or Shelf item"sv },
    { Qt::Key_F2, Qt::NoModifier, BlujayCommand::RenameItem, 0, {}, {} },
    { Qt::Key_W, Qt::NoModifier, BlujayCommand::CloseTab, 0, "W"sv, "Dismiss the selected tab or folder, or remove the selected Shelf item"sv },
    { Qt::Key_W, Qt::ShiftModifier, BlujayCommand::CloseBranch, 0, "Shift W"sv, "Dismiss the selected tab and its forked children"sv },
    { Qt::Key_U, Qt::NoModifier, BlujayCommand::Undo, 0, "U"sv, "Undo the last close, Shelf removal, or rename"sv },
    { Qt::Key_T, Qt::ShiftModifier, BlujayCommand::ReopenClosedTab, 0, "Shift T"sv, "Bring back the last dismissed tab"sv },
    { Qt::Key_R, Qt::NoModifier, BlujayCommand::Reload, 0, "R"sv, "Reload the selected page"sv },
    { Qt::Key_R, Qt::ShiftModifier, BlujayCommand::HardReload, 0, "Shift R"sv, "Reload the selected page, bypassing the cache"sv },
    { Qt::Key_F5, Qt::NoModifier, BlujayCommand::Reload, 0, {}, {} },
    { Qt::Key_C, Qt::NoModifier, BlujayCommand::CopyUrl, 0, "C"sv, "Copy the address of the selected page"sv },
    { Qt::Key_C, Qt::ShiftModifier, BlujayCommand::CopyMarkdown, 0, "Shift C"sv, "Copy the selected tab, branch, or folder as Markdown"sv },
    { Qt::Key_X, Qt::NoModifier, BlujayCommand::ExportMarkdown, 0, "X"sv, "Export Desk and Shelf tabs and folders as Markdown"sv },
    { Qt::Key_X, Qt::ShiftModifier, BlujayCommand::SaveMarkdownFile, 0, "Shift X"sv, "Save Desk and Shelf tabs and folders to a Markdown file"sv },
    { Qt::Key_V, Qt::NoModifier, BlujayCommand::PasteAddress, 0, "V"sv, "Paste an address, or import Markdown / URLs onto the Desk"sv },
    { Qt::Key_F, Qt::NoModifier, BlujayCommand::FindInPage, 0, "F"sv, "Find in page"sv },
    { Qt::Key_D, Qt::NoModifier, BlujayCommand::ToggleBookmark, 0, "D"sv, "Toggle the selected page on the Shelf"sv },
    { Qt::Key_H, Qt::NoModifier, BlujayCommand::History, 0, "H"sv, "History"sv },
    { Qt::Key_J, Qt::NoModifier, BlujayCommand::Downloads, 0, "J"sv, "Downloads"sv },
    { Qt::Key_Comma, Qt::NoModifier, BlujayCommand::Settings, 0, ","sv, "Settings"sv },
    { Qt::Key_N, Qt::NoModifier, BlujayCommand::NewWindow, 0, "N"sv, "New window"sv },
    { Qt::Key_N, Qt::ShiftModifier, BlujayCommand::NewPrivateFolder, 0, "Shift N"sv, "New private folder"sv },
    { Qt::Key_Plus, Qt::NoModifier, BlujayCommand::ZoomIn, 0, "+"sv, "Zoom in"sv },
    { Qt::Key_Equal, Qt::NoModifier, BlujayCommand::ZoomIn, 0, {}, {} },
    { Qt::Key_Minus, Qt::NoModifier, BlujayCommand::ZoomOut, 0, "-"sv, "Zoom out"sv },
    { Qt::Key_0, Qt::NoModifier, BlujayCommand::ResetZoom, 0, "0"sv, "Reset zoom"sv },
#if !defined(AK_OS_MACOS)
    { Qt::Key_Left, Qt::AltModifier, BlujayCommand::Back, 0, "Alt ←"sv, "Page back"sv },
    { Qt::Key_Right, Qt::AltModifier, BlujayCommand::Forward, 0, "Alt →"sv, "Page forward"sv },
#endif
    { Qt::Key_Down, Qt::NoModifier, BlujayCommand::SelectNext, 0, "↓"sv, "Select the next row"sv },
    { Qt::Key_Up, Qt::NoModifier, BlujayCommand::SelectPrevious, 0, "↑"sv, "Select the previous row"sv },
    { Qt::Key_PageDown, Qt::NoModifier, BlujayCommand::SelectPageDown, 0, {}, {} },
    { Qt::Key_PageUp, Qt::NoModifier, BlujayCommand::SelectPageUp, 0, {}, {} },
    { Qt::Key_Return, Qt::NoModifier, BlujayCommand::Activate, 0, "Enter"sv, "Open the selected tab, favorite, or folder"sv },
    { Qt::Key_Enter, Qt::KeypadModifier, BlujayCommand::Activate, 0, {}, {} },
    { Qt::Key_1, Qt::NoModifier, BlujayCommand::GoToShelfItem, 1, "1–9"sv, "Jump to that item on the Shelf"sv },
    { Qt::Key_2, Qt::NoModifier, BlujayCommand::GoToShelfItem, 2, {}, {} },
    { Qt::Key_3, Qt::NoModifier, BlujayCommand::GoToShelfItem, 3, {}, {} },
    { Qt::Key_4, Qt::NoModifier, BlujayCommand::GoToShelfItem, 4, {}, {} },
    { Qt::Key_5, Qt::NoModifier, BlujayCommand::GoToShelfItem, 5, {}, {} },
    { Qt::Key_6, Qt::NoModifier, BlujayCommand::GoToShelfItem, 6, {}, {} },
    { Qt::Key_7, Qt::NoModifier, BlujayCommand::GoToShelfItem, 7, {}, {} },
    { Qt::Key_8, Qt::NoModifier, BlujayCommand::GoToShelfItem, 8, {}, {} },
    { Qt::Key_9, Qt::NoModifier, BlujayCommand::GoToShelfItem, 9, {}, {} },
    { Qt::Key_M, Qt::NoModifier, BlujayCommand::ToggleMute, 0, "M"sv, "Mute or unmute the selected tab"sv },
    { Qt::Key_Question, Qt::NoModifier, BlujayCommand::ShowShortcuts, 0, "?"sv, "This list of keyboard shortcuts"sv },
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

struct ListedShortcut {
    StringView keys;
    StringView description;
};

// Keys that work while looking at the page, outside the overlay.
static constexpr auto s_page_shortcuts = to_array<ListedShortcut>({
#if defined(AK_OS_MACOS)
    { "⌘"sv, "Tap Command to open or close the overlay"sv },
    { "⌘ L"sv, "Edit the address of this page"sv },
    { "⌘ T"sv, "Jump to a tab or Shelf item, or open a new tab"sv },
    { "⌘ /"sv, "Same as ⌘ T"sv },
    { "⌘ ←"sv, "Back (hold ⌘ to see the history trail; ignored while editing text)"sv },
    { "⌘ →"sv, "Forward (hold ⌘ to see the history trail; ignored while editing text)"sv },
    { "⌘ 1–9"sv, "Jump to that item on the Shelf"sv },
    { "⌃ Tab"sv, "Recent tabs: keep holding Ctrl and press Tab to move, let go to switch"sv },
    { "⌃ Shift Tab"sv, "Recent tabs, starting from the least recent"sv },
    { "⌘ Shift C"sv, "Copy the address of this page"sv },
    { "⌘ Shift N"sv, "New private folder"sv },
    { "⌘ Click"sv, "Open a link in a background tab (so does a middle click)"sv },
    { "⌘ Shift Click"sv, "Open a link in a new tab, and go to it"sv },
#else
    { "Ctrl"sv, "Tap left Ctrl to open or close the overlay"sv },
    { "Ctrl L"sv, "Edit the address of this page"sv },
    { "Ctrl T"sv, "Jump to a tab or Shelf item, or open a new tab"sv },
    { "Ctrl /"sv, "Same as Ctrl T"sv },
    { "Ctrl ←"sv, "Back (hold Ctrl to see the history trail; ignored while editing text)"sv },
    { "Ctrl →"sv, "Forward (hold Ctrl to see the history trail; ignored while editing text)"sv },
    { "Ctrl 1–9"sv, "Jump to that item on the Shelf"sv },
    { "Ctrl Tab"sv, "Recent tabs: keep holding Ctrl and press Tab to move, let go to switch"sv },
    { "Ctrl Shift Tab"sv, "Recent tabs, starting from the least recent"sv },
    { "Ctrl Shift C"sv, "Copy the address of this page"sv },
    { "Ctrl Shift N"sv, "New private folder"sv },
    { "Ctrl Click"sv, "Open a link in a background tab (so does a middle click)"sv },
    { "Ctrl Shift Click"sv, "Open a link in a new tab, and go to it"sv },
#endif
});

// Keys that work while typing in the overlay's address field.
static constexpr auto s_address_shortcuts = to_array<ListedShortcut>({
    { "Enter"sv, "Go to the selected row: the address, a tab, a bookmark or a page from history"sv },
#if defined(AK_OS_MACOS)
    { "⌘ Enter"sv, "The same, in a new tab"sv },
#else
    { "Ctrl Enter"sv, "The same, in a new tab"sv },
#endif
    { "↑ ↓"sv, "Select a row"sv },
    { "Esc"sv, "Stop typing, and use single keys again"sv },
});

static JsonArray keys_as_json(StringView keys)
{
    JsonArray array;
    keys.for_each_split_view(' ', SplitBehavior::Nothing, [&](StringView key) {
        array.must_append(MUST(String::from_utf8(key)));
    });
    return array;
}

static JsonObject section_as_json(StringView title, StringView description, JsonArray shortcuts)
{
    JsonObject section;
    section.set("title"sv, MUST(String::from_utf8(title)));
    section.set("description"sv, MUST(String::from_utf8(description)));
    section.set("shortcuts"sv, move(shortcuts));
    return section;
}

static JsonObject shortcut_as_json(StringView keys, StringView description)
{
    JsonObject shortcut;
    shortcut.set("keys"sv, keys_as_json(keys));
    shortcut.set("description"sv, MUST(String::from_utf8(description)));
    return shortcut;
}

JsonValue blujay_shortcuts_as_json()
{
    JsonArray command_shortcuts;
    for (auto const& binding : s_command_bindings) {
        if (!binding.keys.is_empty())
            command_shortcuts.must_append(shortcut_as_json(binding.keys, binding.description));
    }
    JsonArray page_shortcuts;
    for (auto const& shortcut : s_page_shortcuts)
        page_shortcuts.must_append(shortcut_as_json(shortcut.keys, shortcut.description));
    JsonArray address_shortcuts;
    for (auto const& shortcut : s_address_shortcuts)
        address_shortcuts.must_append(shortcut_as_json(shortcut.keys, shortcut.description));

    JsonArray sections;
#if defined(AK_OS_MACOS)
    sections.must_append(section_as_json("In the overlay"sv, "Tap ⌘, then one key. Most are the letter of the ⌘ shortcut that does the same: tap ⌘, then W, is ⌘W."sv, move(command_shortcuts)));
#else
    sections.must_append(section_as_json("In the overlay"sv, "Tap Ctrl, then one key. Most are the letter of the Ctrl shortcut that does the same: tap Ctrl, then W, is Ctrl+W."sv, move(command_shortcuts)));
#endif
    sections.must_append(section_as_json("On the page"sv, {}, move(page_shortcuts)));
    sections.must_append(section_as_json("Typing in the address field"sv, {}, move(address_shortcuts)));
    return sections;
}

}
