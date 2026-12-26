/*
 * Blujay: the keys the overlay answers, in one table that the overlay acts on and about:shortcuts lists.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/JsonValue.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>

#include <Qt>

class QKeyEvent;

namespace Ladybird {

// What a single key does while the overlay is up and its address field is not being edited. Most follow the letter of
// the Ctrl shortcut that does the same thing, as the overlay is opened by tapping Ctrl: tap Ctrl, then W, is Ctrl+W.
enum class BlujayCommand : u8 {
    NewTabAddress,
    NewPrivateTab,
    NewIsolatedTab,
    EditAddress,
    CloseTab,
    CloseBranch,
    Undo,
    ReopenClosedTab,
    Reload,
    HardReload,
    CopyUrl,
    CopyMarkdown,
    ExportMarkdown,
    SaveMarkdownFile,
    PasteAddress,
    FindInPage,
    History,
    Downloads,
    Settings,
    NewWindow,
    NewPrivateFolder,
    ZoomIn,
    ZoomOut,
    ResetZoom,
    Back,
    Forward,
    SelectNext,
    SelectPrevious,
    SelectPageDown,
    SelectPageUp,
    Activate,
    GoToShelfItem,
    ToggleMute,
    SwitchPane,
    ToggleCollapse,
    NavigateIn,
    NavigateOut,
    SaveToShelf,
    SaveBranchToShelf,
    NewFolder,
    RenameItem,
    EditShelfAddress,
    ToggleCommandMode,
    ShowShortcuts,
    Close,
};

struct BlujayBinding {
    int key { 0 };
    // Exactly the modifiers the key is pressed with, other than Ctrl, which is ignored: Ctrl+W does what W does.
    Qt::KeyboardModifiers modifiers { Qt::NoModifier };
    BlujayCommand command;
    // Which Shelf item GoToShelfItem opens, counting from 1.
    int argument { 0 };
    // How about:shortcuts shows the key: the keys to press together separated by spaces, and other ways to press it, or
    // the keys of closely related commands, separated by |. Empty for a key that another binding lists, or that does the
    // same as a listed one, such as = for +.
    StringView keys;
    StringView description;
};

struct BlujayKeyStroke {
    int key { 0 };
    Qt::KeyboardModifiers modifiers { Qt::NoModifier };

    bool operator==(BlujayKeyStroke const&) const = default;
};

struct BlujayParsedKeyStroke {
    Optional<BlujayKeyStroke> stroke;
    String error;
};

struct BlujayRebindResult {
    bool ok { false };
    String error;
};

// Shortcuts intercepted at the window level whether the overlay is open or closed.
enum class BlujayGlobalAction : u8 {
    Toggle,
    OpenCurrent,
    OpenNew,
    OpenNewPrivate,
    OpenNewIsolated,
    RecentForward,
    RecentBack,
    CopyUrl,
    NewPrivateFolder,
    ToggleCommandMode,
};

enum class BlujayCommandModeAction : u8 {
    PassThrough,
    HistoryBack,
    HistoryForward,
    ExecuteBinding,
};

struct BlujayCommandModeResolution {
    BlujayCommandModeAction action { BlujayCommandModeAction::PassThrough };
    Optional<BlujayBinding> binding;
};

ReadonlySpan<BlujayBinding> blujay_command_bindings();
Optional<BlujayBinding const&> blujay_binding_for(QKeyEvent const&);
BlujayCommandModeResolution blujay_command_mode_resolution_for(QKeyEvent const&);
bool blujay_is_toggle_key(QKeyEvent const&);
Optional<BlujayGlobalAction> blujay_global_action_for(QKeyEvent const&);
// Commands handled while editing the address field or cycling the Switcher (shared by ShortcutOverride and KeyPress).
Optional<BlujayCommand> blujay_editing_command_for(QKeyEvent const&);

// Loads custom keymap overrides from disk (and remembers the path for saving). Pass empty path to detach persistence.
void load_blujay_keymap(ByteString path);
void save_blujay_keymap();

Optional<StringView> blujay_command_id(BlujayCommand);
Optional<BlujayCommand> blujay_command_from_id(StringView);
BlujayParsedKeyStroke blujay_key_stroke_from_dom_event(StringView key, StringView code, bool shift, bool alt, bool ctrl, bool meta);
BlujayRebindResult set_blujay_command_binding(StringView command_id, BlujayKeyStroke);
bool reset_blujay_command_binding(StringView command_id);
void reset_all_blujay_command_bindings();
bool has_custom_blujay_bindings();

// Short primary key label for a command (e.g. "T", "Shift+W", "→") used in overlay hints and tooltips.
String blujay_key_label_for(BlujayCommand);

// Every key Blujay adds, by where it works and what it is for, for about:shortcuts.
JsonValue blujay_shortcuts_as_json();

}
