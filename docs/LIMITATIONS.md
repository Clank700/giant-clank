# Giant Clank: what it cannot do, and why

The current limits, in plain words. For what the mod *does*, see [WHAT-IT-DOES.md](WHAT-IT-DOES.md).

## Limits that remain

1. **Prop budget.** OpenRAC allows 256 props for all mods together. Giant Clank uses one skinned model, plus Clank and
   Ratchet.
2. **Ledge steps** higher than his clearance rely on a lift and look like a small hop.
3. **Quartu.** The game's own camera script on the pad in Quartu can override the scene camera.
4. **Android.** Builds and packages cleanly and was verified on Android hardware (PAL 2.00) with an earlier build; the current
   build has not been run on a device yet. The cached scene poses (`baked_scenes = 3`) are off by default on Android to save memory.
5. **RAC2 is required** for the icons and HUD art. Without it the mod does not start.

## Why a mod cannot do better here

* The game's own menus are textures the mod cannot draw into, only over.
* The port limits what a mod can reach; the mod stays inside the SDK and the game's own routines so it installs from the
  launcher on every platform.
