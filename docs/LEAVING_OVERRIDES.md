# Overrides and the leaving rule (REVIEW_8 part 2)

An original called on the thread's own context through `tmb::original` may **leave** at a checkpoint:
it returns to the override before it has finished, and the runtime continues it later directly in
recompiled code, without the override (BozoEngine `docs/specs/kernel.md` 3b). Code after that call then
runs too early (and is not run again when the original really finishes). `ctx->leaving` is set when
this happens. A context of the override's own (`R5900Context copy = *ctx`, `callPrior`/`invokeAt` call
contexts) never leaves: the dispatcher lifts its limit and takes no event or stop there (kernel.md 3b).
`tmb::originalWhole` (`runtime/tmb_original.h`) runs a short, never-waiting original to its end on such a
copy and copies the context back; it must **not** be used for a routine that can wait for another
thread or an interrupt.

Repairs in this round:
- code after a leaving original that is only a diagnostic or cosmetic one-frame draw now returns when
  `ctx->leaving` is set (`if (ctx->leaving) return;`);
- essential state after a non-waiting original uses `tmb::originalWhole`;
- a value needed by resumed code (HUD text shifts, flare flags) stays set when the original leaves and
  is cleared by the frame end / next draw instead of being cleared early.

The regression test `tests/test_leaving_overrides.py` scans every function in `runtime/*.cpp` (except
the two files Ark's agent owns this round) for `tmb::original(...)` calls on a live context (ctx or an
alias; a local `R5900Context copy = *ctx` context is ignored) with code after the call that does not
return immediately. A function must then either be in the table below or check `ctx->leaving` after
the call. New overrides are therefore caught.

| Function (file) | Original | Can it leave? Why | What was done |
|---|---|---|---|
| `fontBuildPrimOverride` (`tmb_2d.cpp`) | `fontBuildPrim` `0x1c4918` | only called in the `!on()` branch, then returns | none: no live path has code after |
| `fontDmaFontDataOverride` (`tmb_2d.cpp`) | `fontDmaFontData` `0x1c3fb8` | only called in the `!on()` branch, then returns | none |
| `radarOverride` (`tmb_2d.cpp`) | `BuildRadarStuff` `0x13eb40` | yes: `RESUMES` + `WAITS` (loops, draw calls, waits) | native radar is drawn before; after the original `if (ctx->leaving) return;` (only `hud+4 = 1` is skipped; next frame sets it) |
| `healthBarOverride` (`tmb_2d.cpp`) | `BuildHealthBar` `0x141af0` | yes: `RESUMES` (checkpoints), no waits | `originalWhole` |
| `separatorOverride` (`tmb_2d.cpp`) | `BuildSeparator` `0x13e140` | yes: `RESUMES` + `WAITS` | after the original `if (ctx->leaving) return;` (this frame's line is skipped; the resumed original finishes) |
| `rearViewEdgeOverride` (`tmb_2d.cpp`) | `BuildRearViewEdge` `0x13e3e0` | yes: `RESUMES`, no waits | `originalWhole` |
| `laserOverride` (`tmb_2d.cpp`) | `BuildLaserStuff` `0x1425b8` | yes: `RESUMES`, no waits | `originalWhole` |
| `turbo4pOverride` (`tmb_2d.cpp`) | `build4PTurboBar` `0x141338` | yes: `RESUMES`, no waits | `originalWhole` |
| `energy4pOverride` (`tmb_2d.cpp`) | `build4PEnergyBar` `0x1418a8` | yes: `RESUMES`, no waits | `originalWhole` |
| `health4pOverride` (`tmb_2d.cpp`) | `build4PHealthBar` `0x1415a0` | yes: `RESUMES`, no waits | `originalWhole` |
| `chargeUpOverride` (`tmb_2d.cpp`) | `BuildChargeUpBar` `0x140aa8` | yes: `RESUMES`, no waits | `originalWhole` |
| `overheatOverride` (`tmb_2d.cpp`) | `BuildOverheatBar` `0x140df8` | yes: `RESUMES`, no waits | `originalWhole` |
| `separator4pOverride` (`tmb_2d.cpp`) | `Build4pSeparater` `0x13e838` | yes: `RESUMES`, no waits | `originalWhole` |
| `buildProgressBarOverride` (`tmb_2d.cpp`) | `buildProgressBar` `0x1fc2a8` | only called in the `!on()` branch, then returns | none |
| `informProgressBarOverride` (`tmb_2d.cpp`) | `informProgressBar` `0x1fc8d0` | yes: `RESUMES` + `WAITS` (load steps) | `if (ctx->leaving) return;` after it; the vblank bar callback draws the bar (the resumed original finishes) |
| `finishShellLoopOverride` (`tmb_2d.cpp`) | `finishShellLoop` `0x19f790` | only called in the `!on()` branch, then returns | none |
| `vblankHandlerOverride` (`tmb_2d.cpp`) | `vblankHandler` `0x1c1890` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` skips the diagnostic buffer-count release |
| `barVSyncOverride` (`tmb_2d.cpp`) | `updateBarVSyncCallback` `0x202238` | only called when `!on()` or no gp, then returns | none |
| `loadImageOverride` (`tmb_2d.cpp`) | `loadImage` `0x1df838` | returns immediately after the original | none |
| `aiUpdateInputsOverride` (`tmb_cheats.cpp`) | `aiUpdateFrozenInput` `0x1017e8` / `aiUpdateInputs` `0x1014a0` | frozen fallback returns; normal call is last statement | none |
| `decrementWeaponCountOverride` (`tmb_cheats.cpp`) | `DecrementWeaponCount` `0x1515a8` | last statement | none |
| `shellScreenOverride` (`tmb_cheats.cpp`) | `ui*` screens (`0x1976b0` etc.) | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;`; test-only `TMB_TEST_LEVEL` rewrite applies on the next call |
| `uiGetInputOverride` (`tmb_menu.cpp`) | `uiGetInput` `0x199880` | yes: `RESUMES` | already checked `ctx->leaving` (and return address) |
| `uiOptionsOverride` (`tmb_menu.cpp`) | `uiOptions` `0x1911f0` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` when the game's page was called; the PC line is drawn next call |
| `menuSelectionOverride` (`tmb_menu.cpp`) | `getCurrentMenuSelection` `0x167af8` | last statement | none |
| `pauseExitOverride` (`tmb_menu.cpp`) | `checkInputForPauseExit` `0x167670` | yes: `RESUMES` + `WAITS` | already checked `ctx->leaving` |
| `pauseOverlayOverride` (`tmb_menu.cpp`) | `pauseLevelOverlay` `0x166960` | yes: `RESUMES` + `WAITS` | already checked `ctx->leaving` |
| `pickupReadOverride` (`tmb_online_maps.cpp`) | `readPointsFromDisk` `0x1565d8` | only in fallback branches, each returns | none; its `Guest` calls use a context of their own |
| `attractInitOverride` (`tmb_online_maps.cpp`) | `attractInitAfterDbLoad` `0x108bb0` | last statement | none |
| `attractGetStartOverride` (`tmb_online_maps.cpp`) | `attractGetStartPoint` `0x109430` | only in fallback branches, each returns | none |
| `switchThreadOverride` (`tmb_overrides.cpp`) | `switchThread` `0x1df4c0` | fallback branches return after the call | none |
| `videoDecAbortOverride` (`tmb_overrides.cpp`) | `videoDecAbort` `0x1fe710` | no: leaf, no `RESUMES`/`WAITS` (cannot leave) | none |
| `audioDecSendToIopOverride` (`tmb_overrides.cpp`) | `audioDecSendToIOP` `0x200e80` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` skips the trace (half-updated fields) |
| `audioDecCreateOverride` / `audioDecResetOverride` (`tmb_overrides.cpp`) | `audioDecCreate` `0x200c08` / `audioDecReset` `0x200c80` | last statement | none |
| `theGameUpdateOverride` (`tmb_overrides.cpp`) | `Update` `0x12fe28` | offline branch returns; online substeps resume through `substepReturn` | none: the return is intentional (the resumer is `substepReturn`) |
| `runSubstep` (`tmb_overrides.cpp`) | `Update` `0x12fe28` | last statement; a leaving `Update` ends at `substepReturn` | none |
| `hierOverride` (`tmb_overrides.cpp`) | `hier__Fi` `0x1d2ea0` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` skips timeline/timing only |
| `fontDmaFontDataTrace` (`tmb_overrides.cpp`) | `fontDmaFontData` `0x1c3fb8` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` |
| `sndSendIopCommandAndWaitTrace` (`tmb_overrides.cpp`) | `snd_SendIOPCommandAndWait` `0x1bbfc0` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` |
| `hierDmaHandlerTrace` (`tmb_overrides.cpp`) | `hierDmaHandler` `0x1d5190` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` |
| `termAllTrace` (`tmb_overrides.cpp`) | `termAll` `0x1df738` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` |
| `timerEndOfRealTimeProcessingOverride` (`tmb_overrides.cpp`) | `timerEndOfRealTimeProcessing` `0x1f67f0` | yes: `RESUMES`, no waits | `originalWhole`, then the frame-tick cap runs after it to the end |
| `collisCheckHdResultsOverride` / `collisCheckHdResultsBlackbox` (`tmb_overrides.cpp`) | `collisCheckHdResults` `0x117d48` | last statement | none |
| `killEnemies` (`tmb_overrides.cpp`) | `vehicleTakeHit` `0x1ad208` | called on a copy (`&call`) | own context never leaves; table entry only |
| `particleMoveFxTest` / `fxTestReturn` (`tmb_overrides.cpp`) | `particleMove` / `particleCreateFx` | debug-only branches return or end | none |
| `videoDecFlushOverride` (`tmb_overrides.cpp`) | `videoDecFlush` `0x1fe7d0` | last statement | none |
| `postInitOverride` (`tmb_particles.cpp`) | `particlePostInitFx` `0x1e64a0` | yes: `RESUMES`, no waits | `originalWhole` (stripe state needs the finished original) |
| `particleDrawOverride` (`tmb_particles.cpp`) | `particleDraw` `0x1e9540` | yes: `RESUMES` + `WAITS` | `if (ctx->leaving) return;` keeps the flare flags for the resumed tail; the next draw sets them again |
| `stripeBuildOverride` / `texSpriteBuildOverride` / `arcBuildOverride` / `arcUpdateOverride` / `precipCreateOverride` (`tmb_particles.cpp`) | `stripePacketBuild` `0x1e2180`, `texSpritePacketBuild` `0x1e12d8`, `electricArcPacketBuild` `0x1e22f0`, `electricArcPacketUpdate` `0x1e2670`, `particlePrecipitationCreate` `0x1e8238` | original is the last call | none |
| `lensTestOverride` / `lensRenderOverride` (`tmb_particles.cpp`) | `particleLensFlareTestZbuffer` `0x1dfe00` / `particleLensFlareRender` `0x1e01c8` | yes: `RESUMES`; can leave in check mode | check mode compares only when `!ctx->leaving && ctx->pc == ra`; native path does not call the original |
| `gameParticleDraw` / `gameTexSpriteBuild` / `gamePostInit` / `gameStripeBuild` / `gamePrecipCreate` / `gameArcBuild` / `gameArcUpdate` / `gameLensTest` / `gameLensRender` (`tmb_particles.cpp`) | wrappers | original is the branch result or last statement | none |
| `vehicleInitDynamicsOverride` (`tmb_rules.cpp`) | `vehicleInitDynamics` `0x1a4238` | yes: `RESUMES`, no waits | `originalWhole`; online tuning and callback run after it finished |
| `texmInitOverride` (`tmb_textures.cpp`) | `texmInit` `0x1f8868` | yes: `RESUMES` + `WAITS` (loads) | `if (ctx->leaving) return;` skips the summary log only |
| `texmResInitOverride` (`tmb_textures.cpp`) | `texmResInit` `0x1f88f8` | yes: `RESUMES` + `WAITS` (loads) | `if (ctx->leaving) return;` skips the summary log only |
| `texmLoadResTextureOverride` (`tmb_textures.cpp`) | `texmLoadResTexture` `0x1f89b8` | yes: `RESUMES` + `WAITS` (loads) | `if (ctx->leaving) return;` skips the summary log only |
| `texmSetupTextureOverride` / `fontInitOverride` / file hooks (`tmb_textures.cpp`) | `texmSetupTexture` / `fontInit` / `file*` | original is the last call | none |
| `updateHudPositionOverride` (`tmb_widescreen.cpp`) | `HudUpdateHUDPosition` `0x15bd20` | live fallback returns; widescreen path uses a context of its own (`&copy`) | none: own context never leaves |
| `hudUpdateOverride` (`tmb_widescreen.cpp`) | `HudUpdate` `0x15bd40` | yes: `RESUMES` + `WAITS` | `g_inHudUpdate` stays true when the original leaves; `endFrameFlags()` clears it at the frame end (deferred finish) |
| `closestEnemyInfoOverride` (`tmb_widescreen.cpp`) | `updateClosestEnemyInfo` `0x140098` | yes: `RESUMES` + `WAITS` | `g_inTargetName` stays true on leave; `endFrameFlags()` clears it at the frame end |
| `charBlurbOverride` (`tmb_widescreen.cpp`) | `levelLoadCharBlurb` `0x19ded0` | yes: `RESUMES`, no waits | `originalWhole`; `g_blurbShift` is cleared only after the whole blurb was drawn |
| `displayDialogOverride` / `fontPrintXYOverride` / `fontPrintCenteredXYOverride` (`tmb_widescreen.cpp`) | `displayDialog` / `fontSpritePrint*` | original is the last call (or no code after) | none |
| `pktAddVu1ObjAsmOverride` (`tmb_meshes.cpp`) | `pktAddVu1ObjAsm` `0x1eaae8` | yes: `RESUMES`, no waits | `originalWhole`: the native draw and VIF marks run only after the packet is complete |
| `hierCacheForAsmOverride` (`tmb_meshes.cpp`) | `hierCacheForAsm` `0x2020e4` | no: leaf, no checkpoints/calls (the `WAITS` mark is the differential checker's) | none |
| `skidDrawOverride` / `pktAddVu1ObjOverride` / `pktLinkAlphaObjAsmOverride` / `hierCheckVifCompleteOverride` / `hier2pFlushDmaOverride` / file hooks (`tmb_meshes.cpp`) | `draw__9SkidMarks`, `pktAddVu1Obj`, `pktLinkAlphaObjAsm`, `hierCheckVifComplete`, `hier2pFlushDma` | original is the last call, or only in a branch that returns | none |
| `flushObjects` / `waitView` / `installHandler` (`tmb_graphics.cpp`) | `hierFlushObjQ` / `hierWaitForVif1` / `hierSetDmaIntHandler` | original only in the non-native branch (then return, `else`, or last) | none |
| `heightSphereOverride` / `inverseDirectionOverride` / `planeDistancesOverride` (`tmb_hierarchy_math.cpp`) | `hdHatSphereTestAsm` `0x1cf7c0` / `mathfMulVec` `0x1da1e8` / `bspPlaneTest2Vec` `0x201660` | live fallback branches return; check-mode calls use a context of their own (`&expected`, `&original`) | none |
| `invoke` / `direction` (`tmb_native_math.cpp`) | `mathfMulVec4x4` / `mathfMulTransVec` | live fallback branches return; check-mode calls use `&original` | none |
| `pointRows` / `weatherIdentity` / `compare` (`tmb_projection_math.cpp`) | `mathfMulVec4x4` `0x1da238` / `mathfUnitMatrixAsm` `0x1db0f0` | live fallback branches return; `compare` uses `&copied` | none |
| `submitTexture` (`tmb_texture_inputs.cpp`) | `pktAddVu1Tex` `0x1ea5c8` | fallback/overlap branches return | none |
| `drawOverlayOverride` (`tmb_motion_blur.cpp`) | `MotionBlur` overlay | last statement | none |
| `notInPass` (`tmb_own_pass.cpp`) | `snd_*` | `return tmb::original(...)` in the non-pass branch | none |
| `beforeHier` (`tmb_own_pass.cpp`) | `hier__Fi` `0x1d2ea0` | called on the pass's context of its own (`call`), which never leaves | none |

Not audited or changed this round (owned by Ark's agent, `REVIEW_8.md` "Before you start"):
`runtime/tmb_net_hooks.cpp` and `runtime/tmb_multiplayer.cpp` (everything in `net/` too). They are
excluded from the scan in `tests/test_leaving_overrides.py`. In `tmb_net_hooks.cpp`, calls made through
`invokeAt`/`callPrior` on `R5900Context call = *ctx` are contexts of their own and do not leave; any
remaining call on the thread's own `ctx` with code after it must be checked by that file's owner.
