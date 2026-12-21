// Fail-open Blujay settings filter.
//
// Rather than deleting upstream controls from settings.html (which causes recurring merge conflicts and risks breaking
// upstream JS modules), Blujay hides irrelevant Ladybird controls by explicit deny-list. Any new setting added by a
// future version of Ladybird appears automatically after a merge so it can be kept or added here deliberately.
//
// NOTE: Keep BLUJAY_HIDDEN_CONTROL_IDS and BLUJAY_HIDDEN_TAB_NAMES documented in BLUJAY.md and verified by
// Tests/UI/Qt/TestBlujaySettingsAndMenus.cpp.

export const BLUJAY_HIDDEN_CONTROL_IDS = [
    // Appearance: Ladybird tab strip, vertical sidebar, toolbar buttons, bookmarks bar, system menu bar, and CSD frame
    "tab-layout-group",
    "horizontal-tab-min-width-preset",
    "vertical-tabs-expand-on-hover",
    "vertical-tabs-position",
    "show-all-tabs-button",
    "show-home-button",
    "show-sidebar-button-group",
    "show-menu-bar-group",
    "window-decorations-group",
    "show-bookmarks-bar",

    // Privacy & security: Update checks disabled for Alpha until Blujay has its own update feed
    "update-checks",

    // Feedback: toolbar button (whole Feedback tab is also hidden below)
    "show-feedback-button-group",
];

export const BLUJAY_HIDDEN_TAB_NAMES = [
    // Feedback tab (toolbar feedback button + upstream Ladybird crash reporting) is hidden for Alpha
    "feedback",
];

const style = document.createElement("style");
style.textContent = ".blujay-hidden { display: none !important; }";
document.head.append(style);

for (const id of BLUJAY_HIDDEN_CONTROL_IDS) {
    const element = document.getElementById(id);
    if (!element) {
        console.warn(`[Blujay] Settings deny-list ID not found (upstream may have renamed or removed it): #${id}`);
        continue;
    }
    const row = element.closest(".card-group") ?? element;
    row.classList.add("blujay-hidden", "hidden");
}

for (const tabName of BLUJAY_HIDDEN_TAB_NAMES) {
    const button = document.getElementById(`tab-button-${tabName}`);
    const panel = document.getElementById(`tab-${tabName}`);
    if (!button || !panel) {
        console.warn(`[Blujay] Settings deny-list tab not found (upstream may have renamed or removed it): ${tabName}`);
        continue;
    }
    button.classList.add("blujay-hidden");
    panel.classList.add("blujay-hidden");
    panel.hidden = true;
}
