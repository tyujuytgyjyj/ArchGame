# Contributing

* **Build and test before pushing.** `cmake --build build` then at least `labtest`, `devgatetest`, `audiotest`,
  `menuaudiotest <world>`, `structtest <world>` and `gametest <world>` (`docs/TESTING.md`). A change that touches
  destruction should be judged by `labtest`, not by eye.
* **One engine, two editions.** Never copy engine code into an edition. Edition differences are data (the dev
  content root) and UI visibility keyed on `Game::devEdition()`; see `docs/EDITIONS_AND_DEV_CONTENT.md`.
* **Dev-only content** lives in `dev_maps/` with `"dev_only": true`. Never put it in `maps/`.
* **UI**: build screens from the components in `src/ui/Ui.h` (`tile`, `pill`, `menuButton`, `cardButton`,
  `toggle`, `sliderInt`, `cycle`, `tab`); size everything with `Ui::unit()` multiples; register the widget id in
  `menuRects_` if a test needs to click it. Every interactive widget must work with the keyboard and a pad
  (the component does this for you - do not draw hit-tested rectangles by hand).
* **Audio**: new sounds declare a category (`SndCat`); the audio scene rules decide whether it is audible.
  Never "fix" a loud menu by lowering volumes - fix the scene rule.
* **Physics**: keep results independent of wall-clock time when `Simulation::setDeterministic(true)`. Any new
  threaded producer of events must be sorted into a canonical order there (see `Physics::takeContacts`).
* **Honesty in docs and commit messages**: say what was compiled, tested, and verified in the running app.
* Code style: C++17, `-Wall -Wextra` clean, no new third-party dependency without an entry in
  `docs/DEPENDENCIES_AND_LICENSES.md`.
