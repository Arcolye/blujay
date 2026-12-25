# dmgbuild settings for the Blujay macOS installer DMG.
#
# Defines expected via `-D`:
#   app        - path to Blujay.app
#   background - path to Retina multi-res TIFF or PNG background image
#   icon       - optional path to app_icon.icns for the volume icon

import os

app_path = defines["app"]
app_name = os.path.basename(app_path)

format = "UDZO"
compression_level = 9
size = None

files = [app_path]
symlinks = {"Applications": "/Applications"}

if defines.get("icon") and os.path.isfile(defines["icon"]):
    icon = defines["icon"]

background = defines["background"]

# Window bounds: ((x, y), (width, height)) matching dmg-background.svg (600x400 @1x, 1200x800 @2x).
window_rect = ((200, 140), (600, 400))
default_view = "icon-view"

show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False
sidebar_width = 180

arrange_by = None
grid_offset = (0, 0)
grid_spacing = 100
scroll_position = (0, 0)
label_pos = "bottom"
text_size = 13
icon_size = 128

icon_locations = {
    app_name: (165, 186),
    "Applications": (435, 186),
}
