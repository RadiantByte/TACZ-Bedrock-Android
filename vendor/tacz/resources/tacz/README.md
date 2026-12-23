# TACZ internal assets

The animation files and default state-machine script here are unmodified copies from
the Java TACZ reference (`src/main/resources/assets/tacz/animations` and the default gun
pack's `assets/tacz/scripts`). They are covered by this project's GPL-3.0 licence.

`textures/` contains 31 unmodified, authorized TACZ jar-resource PNGs from
`src/main/resources/assets/tacz/textures`: 22 normal crosshairs, one hit marker,
four HUD images (three fire-mode icons and the heat base), and the four refit
screen images in `gui/` (`refit_slot`, `refit_slot_icons`, `refit_unload`,
`refit_turn_page`). Java TACZ assets are CC BY-NC-ND 4.0 (reference `readme.md`),
so these files stay byte-identical to the originals. No third-party gunpack assets
are copied here.
Tests compare these files with the reference and the binary-embedded bytes.

`tacz.builtin_assets` embeds them into both the mod and test executable. Gun packs
override these resources; a build or installation never needs the reference checkout.

`lang/{en_us,zh_cn}.json` (0.3.24) selects ten unchanged generic tooltip/category
values per locale from `TACZ/src/main/resources/assets/tacz/lang`, reference commit
`b482eff8c94a733ac8d0910193fca3893954027c`. These are TACZ's authorized mod-resource
strings, not third-party pack translations. No TACZ release jar was found locally:
this is **source-resource provenance**, not a claim of extraction/hash comparison
against the user's Java jar. Tests compare every selected key/value and embedded
JSON with that reference. Packs override these defaults per locale/key.
