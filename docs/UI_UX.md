# UI / UX

## Design language

Organisation follows BeamNG.drive's main menu (large primary tiles, a quiet row of secondary buttons, the
live world behind it all); the surface language is Windows 11 (rounded corners, 1 px translucent hairlines,
soft shadows, a restrained accent, fast ease-out hover motion). The existing **SINK logo and orange brand
palette are unchanged** (`ident::` colours in `src/ui/Ui.h`: Bg0 `#141619`-family concrete greys, Accent
orange `#E85D04`, AccentHi `#F48C06`). No BeamNG assets, artwork, fonts or layouts were copied; the
reference was the publicly visible screen *organisation* only.

| Token | Value |
|---|---|
| Typeface | Inter (proportional; Regular base 22 px, Bold base 40 px) replaces the old monospace pixel font for all UI text. The pixel font stays in the atlas for any legacy code that asks for it. |
| Corner radius | 6 u controls, 7 u menu buttons, 8 u panels, 10 u tiles / cards, 12 u dialogs |
| Strokes | `StrokeSoft` 10 % white, `StrokeStrong` 20 % white, 1 u wide |
| Fills | `FillRest/Hover/Press` 5 / 9 / 3 % white over the surface |
| Shadows | `softShadow`: six stacked, expanding translucent rounded rectangles |
| Motion | `Ui::animate(id, target, speed)` per widget (hover 14 /s, selection 12 /s); a widget that first appears starts at its state (no slide-in on open) |
| Unit | `Ui::unit() = scale * 0.5`, where `scale = round(height / 360)`; 1 u is one pixel at 720p, so every layout scales with resolution |

## Components (`src/ui/Ui.h`, implemented in `Ui.cpp`)

`tile` (large primary / secondary tile with icon, title, subtitle), `pill` (secondary button), `menuButton`
(list row; primary variant is filled orange), `button`, `cardButton` (selectable card), `card` / `panel` /
`identPanel` (surfaces), `toggle` (switch), `sliderInt` (inline label | track | value), `cycle` (chevron
selector, right-click goes back), `tab` (pivot underline), `keyBind` (keycap chip), the tooltip (rounded card,
word-wrapped, after 0.35 s hover), `icon` (12 vector glyphs), `softShadow`, `roundRect`, `roundFrame`, `disc`,
`gradientRect`, `type / typeCentered / typeRight`. The legacy `text()` calls used by the HUD are mapped onto
Inter, so every old screen picks up the new type; `UiShadowScope` gives HUD text a drop shadow over the scene.

## Screens

Main menu, map select, briefing, pause, options (tabs), loading, HUD, dialogs/notifications (restyled through
the same components). Reusable layout rule: all sizes are in `unit()` multiples and clamped to the window.

## Input: mouse, keyboard, controller

* Mouse: hover, press, release-to-activate, wheel on sliders, right-click back on `cycle`.
* Keyboard / controller share one **focus** system: every interactive widget registers itself during the
  frame; `Ui::end()` moves focus by direction (arrows, D-pad, left stick with 0.35 s / 0.12 s auto-repeat; the
  next widget in that direction wins by distance with a cross-axis penalty), Tab / Shift+Tab step in order,
  Enter / Space / pad A activate, left/right change sliders, toggles and selectors. Using the mouse turns
  keyboard focus off; using the keyboard shows the focus ring (a 1.5 px accent outline) and plays the
  navigation sound. Esc closes Options / resumes from Pause (unchanged).
* Screen readers and text input fields are not implemented.

## Localisation

All visible strings are ordinary C++ string literals (as before); there is **no** string table. Inter ships
the ASCII range only. Adding a language means introducing a string table and a glyph atlas with the extra
characters; this was not done.

## Preview tooling (no GPU needed)

`build/uipreview <world> <outDir> [width height [dev]]` runs the real `Game` headless and dumps, for each screen,
the exact triangle list and image quads that `Ui` produced, plus the shared font atlas (`atlas.r8`) and the logo
texture. `tools/uipreview/render2.py` + `raster.c` composite those with the same shader maths as `kUi`
(`color.rgb`, `color.a * atlas.r`; logo pass `tex * color`) into PNGs. Every PNG carries a caption: it is a
**software rasterization of the UI layer, not a GPU capture** - no 3D scene behind it (flat placeholder
gradient), no OOBE 3D images, no video background.
