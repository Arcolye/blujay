// Fail-open Blujay settings customization.
//
// Rather than deleting upstream controls from settings.html (which causes recurring merge conflicts and risks breaking
// upstream JS modules), Blujay hides irrelevant Ladybird controls by explicit deny-list and injects Blujay-specific
// navigation links and rows from here. Any new setting added by a future version of Ladybird appears automatically after
// a merge so it can be kept or added here deliberately.
//
// NOTE: Keep BLUJAY_HIDDEN_CONTROL_IDS, BLUJAY_HIDDEN_TAB_NAMES, and BLUJAY_SETTINGS_ANCHOR_IDS documented in BLUJAY.md
// and verified by Tests/UI/Qt/TestBlujaySettingsAndMenus.cpp.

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

    // Feedback: toolbar button (whole Feedback tab is also hidden below)
    "show-feedback-button-group",
];

export const BLUJAY_HIDDEN_TAB_NAMES = [
    // Feedback tab (toolbar feedback button + upstream Ladybird crash reporting) is hidden for Alpha
    "feedback",
];

export const BLUJAY_SETTINGS_ANCHOR_IDS = [
    // Startup card in Startup and browsing (hosts Import from another browser)
    "new-tab-page-url",

    // Browsing card in Startup and browsing (hosts Keyboard shortcuts)
    "languages-settings",
];

const style = document.createElement("style");
style.textContent = `
.blujay-hidden { display: none !important; }

.blujay-sidebar-links {
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin-top: 12px;
    padding-top: 12px;
    border-top: 1px solid var(--separator-soft);
}

.blujay-sidebar-link {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
    min-height: 30px;
    padding: 5px 10px;
    box-sizing: border-box;
    border-radius: 6px;
    font-size: 13px;
    font-weight: 400;
    line-height: 1.3;
    color: inherit;
    text-decoration: none;
    cursor: pointer;
}

.blujay-sidebar-link:hover {
    background-color: var(--hover-faint);
}

.blujay-sidebar-link:active {
    background-color: var(--control-pressed);
}

.blujay-sidebar-link svg {
    flex-shrink: 0;
    width: 12px;
    height: 12px;
    color: var(--muted);
}

@media (max-width: 720px) {
    .blujay-sidebar-links {
        flex-direction: row;
        flex-wrap: wrap;
        margin-top: 8px;
        padding-top: 8px;
    }
}
`;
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

function createChevronIcon() {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("viewBox", "0 0 16 16");
    svg.setAttribute("fill", "none");
    svg.setAttribute("stroke", "currentColor");
    svg.setAttribute("stroke-width", "1.5");
    svg.setAttribute("stroke-linecap", "round");
    svg.setAttribute("stroke-linejoin", "round");
    svg.setAttribute("aria-hidden", "true");
    const path = document.createElementNS("http://www.w3.org/2000/svg", "path");
    path.setAttribute("d", "M6 3.5L10.5 8L6 12.5");
    svg.append(path);
    return svg;
}

function createSidebarLink({ id, href, label }) {
    const link = document.createElement("a");
    link.id = id;
    link.className = "blujay-sidebar-link";
    link.href = href;
    const text = document.createElement("span");
    text.textContent = label;
    link.append(text, createChevronIcon());
    return link;
}

function createPageRow({ groupId, buttonId, title, description, buttonLabel, href }) {
    const group = document.createElement("div");
    group.id = groupId;
    group.className = "card-group inline-container control-row";

    const label = document.createElement("label");
    label.htmlFor = buttonId;
    label.append(document.createTextNode(title));

    const desc = document.createElement("p");
    desc.className = "description";
    desc.textContent = description;
    label.append(desc);

    const button = document.createElement("button");
    button.id = buttonId;
    button.type = "button";
    button.className = "secondary-button";
    button.textContent = buttonLabel;
    button.addEventListener("click", () => {
        location.href = href;
    });

    group.append(label, button);
    return group;
}

const sidebar = document.querySelector(".settings-sidebar");
const tabBar = sidebar?.querySelector(".tab-bar");
if (sidebar && tabBar) {
    const links = document.createElement("div");
    links.className = "blujay-sidebar-links";
    links.setAttribute("aria-label", "Blujay pages");
    links.append(
        createSidebarLink({
            id: "blujay-sidebar-shortcuts",
            href: "about:shortcuts",
            label: "Keyboard shortcuts",
        }),
        createSidebarLink({
            id: "blujay-sidebar-import",
            href: "about:import",
            label: "Import from another browser",
        })
    );
    tabBar.after(links);
} else {
    console.warn("[Blujay] Settings sidebar or tab-bar not found (upstream may have restructured settings.html)");
}

const startupAnchor = document.getElementById("new-tab-page-url");
const startupCardBody = startupAnchor?.closest(".card-body");
if (startupCardBody) {
    startupCardBody.append(
        createPageRow({
            groupId: "blujay-import-group",
            buttonId: "blujay-import-open",
            title: "Import from another browser",
            description: "Bring your bookmarks into the Shelf and copy cookies from Chrome, Firefox, and other browsers.",
            buttonLabel: "Import…",
            href: "about:import",
        })
    );
} else {
    console.warn("[Blujay] Settings anchor #new-tab-page-url not found (upstream may have renamed or removed it)");
}

const browsingAnchor = document.getElementById("languages-settings");
const browsingRow = browsingAnchor?.closest(".card-group");
if (browsingRow) {
    browsingRow.after(
        createPageRow({
            groupId: "blujay-shortcuts-group",
            buttonId: "blujay-shortcuts-open",
            title: "Keyboard shortcuts",
            description: "View and customize Blujay’s keyboard shortcuts.",
            buttonLabel: "Open",
            href: "about:shortcuts",
        })
    );
} else {
    console.warn("[Blujay] Settings anchor #languages-settings not found (upstream may have renamed or removed it)");
}
