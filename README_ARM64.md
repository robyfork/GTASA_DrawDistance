# GTA:SA Draw Distance - ARM64 port (work in progress)

Target: GTA SA 64-bit `libGTASA.so` (arm64-v8a, exports Rockstar symbol names) + AML 64-bit.

## Works (ported, symbol-based, no fixed offsets)
- Real Draw Distance (`RwCameraSetNear/FarClipPlane`, `CameraCreate` hooks)
- Streaming Distance Scale (`CCamera::Process` -> `LODDistMultiplier` @+244, `GenerationDistMultiplier` @+248)
- PreferredStreamingMemMB (`CStreaming::Update`, `ms_memoryAvailable`)
- WaterBlocksToRender (bigger arrays via GOT slots + `cmp #69` limit in `CWaterLevel::BlockHit`)

## Not ported yet (ARM32-only instruction patches, disabled on ARM64)
- MoreOftenPopulationUpdate
- DontRemoveVehicleBehindCamera / DontRemovePedBehindCamera
- SpawnVehiclesInFrontOfPlayer

## Build
- Termux on the phone: `sh build_termux.sh`
- Or NDK: `ndk-build NDK_PROJECT_PATH=. APP_BUILD_SCRIPT=Android.mk NDK_APPLICATION_MK=Application.mk`

Not tested in-game yet. Check `logcat | grep "GTASA Draw Distance"` for load messages.
