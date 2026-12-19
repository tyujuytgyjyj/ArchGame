# Audio

All sound goes through `src/audio/Audio.*`, a software mixer (44.1 kHz, miniaudio device backend) with
three **source categories** (`SndCat`: Effects, Ambience, UI) plus a separate **music bus**.

## The wind-in-the-menu bug

The main menu runs a live showcase of the city behind the buttons. `Game::updateAmbience()` ran in every
game state, so the wind / ocean / city loops were created and mixed under the menu (measured at 3 world
voices and 0.016 RMS in the menu before the fix). Lowering master volume would have hidden it; the loops are
now **refused** in scenes that do not allow them.

## Audio scenes

Each game state maps to an `AudioScene` (`Game::audioSceneFor`). The rules are an explicit table
(`audioSceneRules` in `Audio.cpp`) and are enforced in two places: voices of a forbidden layer are refused
when requested, and the mix itself gates the layer (so a stale or late voice cannot leak).

| Scene | Game states | Effects | Ambience | UI sounds | Menu music | World voices |
|---|---|---|---|---|---|---|
| MainMenu | Oobe, MainMenu, MapSelect, Briefing | 0 | 0 | yes | yes | suspended |
| Loading | Loading, LoadFailed | 0 | 0 | yes | no (fades out) | suspended |
| Gameplay | Spawning, Playing, Dead | 1 | 1 | yes | no | live |
| Paused | Paused | 0 (held, resume on return) | 0.35 (ducked) | yes | no | gated, not killed |
| Silent | trailer recording | 0 | 0 | yes | no | suspended |

Gate changes glide linearly over 0.25 s (no clicks). Voices held by a gate are skipped by the mixer, so
a paused explosion tail resumes where it stopped.

## Settings (persisted in `settings.ini`, `[Audio]`)

| Key | Range | Meaning |
|---|---|---|
| `master`, `effects`, `ambience`, `ui` | 0-100 | existing category volumes |
| `music` | 0-100 | menu-music bus level (default 70) |
| `music_mute`, `ui_mute` | 0/1 | mute the music bus / the interface sounds |

Options > Audio exposes sliders for Music and Interface and mute toggles for both.

## Interface sounds

`Game::uiSounds()` (after `ui_.end()` each frame): a call-to-action press plays `SND_UI_CONFIRM`, any other
press `SND_UI_CLICK`, pointer hover onto a control `SND_UI_HOVER`, keyboard/controller focus movement
`SND_UI_NAV`; opening Options plays `SND_UI_OPEN`. They are generated procedurally (no sampled assets).

## Music

The menu music pack (`data/audio/...`, an external encrypted MBSIN3 pack) is **not in this repository**, and
no copyrighted music was added. Without it `Audio::hasMenuMusic()` is false and the menu is silent apart
from interface sounds. Tests install a synthetic loop (`debugInstallMusic`) to exercise the music bus.
See `docs/ASSETS.md`.

## Tests

* `audiotest` (mixer level): scene gating, music bus, mutes, held voices, no leaks, buffer safety.
* `menuaudiotest <world>` (integration): drives the **real `Game`** through Loading -> MainMenu -> Playing ->
  Pause -> MainMenu and measures the rendered audio RMS and voice counts in each state. The pristine
  engine fails this test (RMS 0.0163, 3 world voices in the menu); the new build passes (RMS 0.000000).
