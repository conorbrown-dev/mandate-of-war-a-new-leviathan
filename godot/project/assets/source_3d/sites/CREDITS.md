# Site model sources

The Materials sites and fuel depots (`res://visuals/site_models.json`). Every source is a Sketchfab model whose
own page lists its licence as CC Attribution 4.0 (checked 2026-12-02 through the Sketchfab API). Each was
downloaded 2026-12-02 as Sketchfab's glTF-binary conversion (1k textures where offered); the SHA-256 of each
download is in the `.meta.json` of the file built from it. The files here were composed and reduced with
glTF-Transform and meshoptimizer: every part scaled to metres, merged by material, simplified to its budget
(structures 20k triangles, the semi tanker 4k, the barrel 300) with small loose parts pruned, textures resized
to 256 px WebP, the base on y = 0 at the site centre, -Z the front. All are credited here and on the Credits panel.

| File | Used as | Model | Author | Source | Licence |
|---|---|---|---|---|---|
| `steel_mill.glb` | Rare Metals steel mill | Low-Poly detailed factory | ajmason3D (ajmason46) | [Sketchfab](https://sketchfab.com/3d-models/low-poly-detailed-factory-8b752d3f2dd34ef3b507f5f6e5a83606) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `steel_mill.glb` | Rare Metals steel mill blast furnace | Blast Furnance | Arling (arling) | [Sketchfab](https://sketchfab.com/3d-models/blast-furnance-960fad8750b1493180b6cd9d38d7e480) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `chip_fab.glb` | Silicon microchip fab | Warehouse | Fabio Rinaldo Roloff (fabioroloff) | [Sketchfab](https://sketchfab.com/3d-models/warehouse-a427b4ee8afa457c97c8985d1a90b8e8) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `tire_factory.glb` | Polymer Feedstock tyre factory | Low Poly Factory | Fishboe (ministephen) | [Sketchfab](https://sketchfab.com/3d-models/low-poly-factory-a5e53371d0804162bd45cf05956da358) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `tire_factory.glb` | Polymer Feedstock tyre piles | pile of tires | Angerenage (ange_renage) | [Sketchfab](https://sketchfab.com/3d-models/pile-of-tires-ad237e62d688426b92425dd8ada4c7d3) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `ammo_bunkers.glb` | Composites ammunition bunkers | Quonset Hut | John (gold-experience) | [Sketchfab](https://sketchfab.com/3d-models/quonset-hut-5213606fbe334f64b929dfedffcf71af) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `refinery.glb` | Civilian fuel terminal refinery | Large industrial factory or refinery complex | Chenzoss (Chenzoss) | [Sketchfab](https://sketchfab.com/3d-models/large-industrial-factory-or-refinery-complex-599735133b5b4641907f72c55ef3c8bb) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `tank_farm.glb` | Civilian fuel terminal tank farm | Large Industrial Storage Tanks | Duane's Mind (duanesmind) | [Sketchfab](https://sketchfab.com/3d-models/large-industrial-storage-tanks-bd3ac97071104b64bc388a155b64f79e) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `fuel_yard.glb` | Military fuel yard shed | Locomotive Storage Building | CommonSpence (commonspence) | [Sketchfab](https://sketchfab.com/3d-models/locomotive-storage-building-c1c431c2ee324a1a9a130ad36ca5377d) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `semi_tanker.glb` | Fuel semi tanker | Frieghtliner Oil Tanker | ROGUE (ROGUEENGINEER) | [Sketchfab](https://sketchfab.com/3d-models/frieghtliner-oil-tanker-41ac5e159b5a49819206f196509c0427) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| `fuel_barrel.glb` | Fuel yard barrel | Korean Military drum barrel | Kwon_Hyuk (Kwon_Hyuk) | [Sketchfab](https://sketchfab.com/3d-models/korean-military-drum-barrel-77179440b070419a91890b0e3222dd86) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |

Two candidates were turned down: "SIONIS STEEL MILL" and "Ace Chemicals Model" carry DC Comics names and look
like game assets uploaded by someone other than their maker, so their CC BY label could not be relied on.
