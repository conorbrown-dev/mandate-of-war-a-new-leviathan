# Recon aircraft model credits

These three models are used unchanged apart from scale and rotation, which are
set in `visuals/visual_definitions.json`. They are also listed on the in-game
Credits panel (`credits.json`). The other models in this folder came from a
user-provided reference pack whose licences are not recorded here.

| File | Model | Author | Source | Licence |
|---|---|---|---|---|
| `elite_strategic_recon_sr71.glb` | Sr-71 | Kiiba | [Sketchfab](https://sketchfab.com/3d-models/sr-71-79e6c14217ab417abe524a99ffbb472e) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `elite_recon_u2.glb` | U2 | manilov.ap | [Sketchfab](https://sketchfab.com/3d-models/u2-615c4462e86f4a27b057203acad3702d) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `mass_recon_mq9.glb` | MQ-9 Reaper Drone – Game Ready Military Asset | The Aesthetic Modeler (racingrevved) | [Sketchfab](https://sketchfab.com/3d-models/mq-9-reaper-drone-game-ready-military-asset-a02057e7401a4f4ea130cb75cc73d8cb) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `chinook_ch47.glb` | Boeing CH-47 Chinook Military Transport Aircraft (15.4k triangles) | Muhamad Mirza Arrafi (MirzaArrafiERV_45) | [Sketchfab](https://sketchfab.com/3d-models/boeing-ch-47-chinook-military-transport-aircraft-cdac73e931f6482e86960a326fef73bf) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `chinook_ch47_lowpoly.glb` | Helicopter Low Poly - Chinook CH-47 (1.6k triangles) | Machine Meza (maurib98) | [Sketchfab](https://sketchfab.com/3d-models/helicopter-low-poly-chinook-ch-47-72b5123bda964e9aa5343384734977e2) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `tactical_missile_scud.glb` | Desert SCUD Missile Launcher (449.9k triangles, reduced to about 17k for the game) | JacobGroneman | [Sketchfab](https://sketchfab.com/3d-models/desert-scud-missile-launcher-fe6d547e73694367ab47f663413dd5d1) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `elite_tactical_missile_himars.glb` | M142 HIMARS \| FREE MODEL (80.8k triangles, loose display rocket removed, reduced to about 16k) | Denys Cherkasov | [Sketchfab](https://sketchfab.com/3d-models/m142-himars-free-model-9335f45a54e74ffea9301acf17615630) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `mass_tactical_missile_grad.glb` | БМ-21 Град (BM-21 Grad) (114.8k triangles, reduced to about 16k) | Basic Hsu | [Sketchfab](https://sketchfab.com/3d-models/21-bm-21-grad-c90559a30e6a414d993a0d3bdf6c5ff8) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |

The three tactical missile launchers (issue #25) were downloaded 2026-11-24 the same way.
The recon models were downloaded 2026-11-17 and the two Chinook models 2026-11-23,
all as Sketchfab's glTF-binary conversion with 1k textures. `chinook_ch47.glb` is the
visual of the Skybridge Airlifter (`visual.elite.airlifter.prototype`), drawn at a
scale of 0.096 because the file is not in metres. `chinook_ch47_lowpoly.glb` is
stored for later and is not used by any visual definition yet. Both are credited
here and on the Credits panel.

## Infantry soldier model

| File | Model | Author | Source | Licence |
|---|---|---|---|---|
| `infantry_rts_soldier.glb` | Military RTS Character 1 (CC0) (10k triangles in three levels of detail: 6.3k, 2.7k and 1.0k) | britdawgmasterfunk | [Sketchfab](https://sketchfab.com/3d-models/military-rts-character-1-cc0-908065a7006443b29edca30276750a6d) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |

The title says CC0 and the description says "free to use in anything", but Sketchfab's licence field for this
model is CC Attribution 4.0, so it is credited as CC BY 4.0 here and on the Credits panel. Downloaded
2026-11-25 as Sketchfab's glTF-binary conversion with 1k textures (SHA-256
`43f1716e4dd40ed34ba4bffaf6f8b73ecbd96af97e5a634c06fe48ba279d07df`). It is the figure that every infantry
formation (company, brigade and division, all three factions) draws: see `infantry_formation.gd`.
