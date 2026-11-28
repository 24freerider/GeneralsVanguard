# DXVK pipeline seed (A2, 01/10/2026)

What a fresh macOS / iPadOS install warms its graphics pipelines from during its first load screen
(`SDL3Main.cpp` `gxSeedDxvkCache` copies both files into the player's DXVK folder when absent; the patched
DXVK in `references/fbraz3-dxvk` generates the recorded fixed-function shaders up front and its state cache
compiles every recorded pipeline; `LoadScreen::waitForPipelineWarmup` holds the load screen until done).

* `GeneralsXZH.dxvk-cache` - DXVK 2.6's own state cache (v18): every pipeline state seen.
* `GeneralsXZH.dxvk-ffkeys` - the fixed-function shader keys seen (`GXFF` v2: per-record FNV-1a checksum, `D3D9FFShaderModuleSet::GxLoad`; converted from v1 01/10).

Generated on the Mac Mini (M4, MoltenVK) from two 12-player Hard-AI matches that are NOT the A2 gate
workload: GXCircle12ZHv1 `-lanseed 5` (crashed at frame ~53266 in integration c9b3bfbc0's AI hunt-stop
code, so partial) and TwinRidgesZHv1 `-lanseed 7` (90000 frames), both at `GX_FAST_FORWARD=2`, the owner's
graphics keys at 1920x1080, one DXVK folder accumulating both (`modernize/a2/a2-drive.sh`, specs S1/S2).

Regenerate the same way after a DXVK change that moves the state-cache or key format (the files are then
ignored, never misread: both carry a version header). Apple GPUs only; other GPUs never read it.

## 04/10/2026: stealth looks added (fix/stealth-looks-in-seed)

Reason: a cold macOS Metal cache hitched 113-118 ms the first time USAF Comanches were drawn detected
(3/3 cold runs, 0/3 warm), because none of the stealth looks' pipelines were in the seed above.
The files now also hold the pipelines of a stealthed-translucent, a detected (heat-vision) and a
friendly-detected Comanche: the seed above plus `probe/comanche-stealth` arms D, G and F (24 stealth
Comanches + 4 Gattling-cannon detectors) accumulated in one DXVK folder on the Mac Mini
(`fixes/stealth-hitch2/tools/sh3-record.sh`, `SH_CARRY=1`). cache 103780 -> 114770 B, ffkeys 2033 -> 2321 B.

## 27/11/2026: refreshed from real matches (perf/smooth60-2-0992)

Reason: on latest integration a fresh install still compiled 282 pipelines mid-match in a 6v6 on the Mac Mini (11 freezes of
40-96 ms plus 522 ms at the start), because the render changes since 01/10 (water, lighting, effects) drew states this seed never
held. The files are now the seed above plus five Hard-AI matches on the Mac Mini (M4, MoltenVK, TI build of 8ee68f0bff in the
shipped 0.9.91 app), all accumulated in one DXVK folder: K1 TwinRidgesZHv2 6v6 with all 12 factions pinned (observer, whole map,
water on), K2 GXCauldron12ZHv1 the 12 factions in another order (water off), K3 Twilight Flame 4v4 at engine-default graphics,
K4 GXCircle12ZHv1 and K5 TwinRidgesZHv2 with the host as an idle PLAYER (shroud on, its own control bar), wh1ter0se's graphics
keys at 1920x1080 except K3, `GX_FAST_FORWARD=0:2`. New pipelines per run: 272, 135, 52, 360, 54. None is TwinRidgesZHv1 seed 11,
the proof workload. cache 114770 -> 315098 B (491 -> 1349 pipelines), ffkeys 2321 -> 3166 B (37/20 -> 57/25 FF VS/FS keys);
`scripts/render/dxvk-census/selftest.py` passes on it.
