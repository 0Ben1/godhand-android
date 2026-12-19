#pragma once

#include <cstdint>

namespace pcsx2gs
{
    using PfnPs2GuestFunc = void (*)(uint8_t *rdram, void *ctx, void *runtime);

    void StickmanModSetIsoPath(const char *path);
    void StickmanModSetMode(int mode);
    int StickmanModGetMode();

    void StickmanModSetMovesetEnabled(bool enabled);
    bool StickmanModGetMovesetEnabled();

    // Vex (Demon Summoner) allied demon control:
    //   action: 1=Green Demon (0x221), 2=Purple Demon (0x220), 3=Red Demon (0x222),
    //           0=Auto/Cycle current tier, -1=Dismiss all active allied demons.
    void StickmanModTriggerSummon(int action);
    // Packed live HUD status for Vex's Summon Command Dock:
    //   bits 0..3   = active ally count (0..2)
    //   bits 4..7   = max ally count (2)
    //   bits 8..15  = cooldown remaining in tenths of a second (0..255)
    //   bits 16..19 = last/selected tier (1=Green, 2=Purple, 3=Red)
    //   bit 20      = em20.dat async loading in progress
    //   bit 21      = Phantom Counter window armed (after Shadow-Phase Dodge)
    //   bit 22      = Soul Crit flash active
    //   bit 23      = Recent demon summon flash active
    uint32_t StickmanModGetSummonStatus();

    // CJ (GTA San Andreas) weapons, locomotion, gunplay & live HUD state:
    //   modeOrDelta: 0..6 = direct slot (0=Fists, 1=Bat, 2=Deagle, 3=Shotgun, 4=SMG, 5=AK-47, 6=RPG),
    //               -1 = previous weapon (wrap), -2 = next weapon (wrap).
    void StickmanModCjSwitchWeapon(int modeOrDelta);
    void StickmanModCjJump();
    void StickmanModCjFire(bool pressed);
    void StickmanModCjReload();
    // Fills outState[9]:
    //   [0]=weaponId(0..6), [1]=ammoInClip, [2]=clipSize, [3]=totalAmmo,
    //   [4]=jumpState(0..4), [5]=slideState(0..1), [6]=wantedStars(0..6),
    //   [7]=cash, [8]=bannerId(0=none,1=GROVE STREET!,2=HESOYAM!,3=RELOADING...,4=RESPECT+,5=WASTED)
    void StickmanModCjGetHudState(int outState[9]);

    // CJ (GTA San Andreas) Gun Aiming & Target Lock-On:
    void StickmanModCjAim(bool active);
    void StickmanModCjCycleTarget();
    // Fills outAim[5]:
    //   [0]=isAiming(0/1), [1]=hasLock(0/1), [2]=targetHpPct(0..100),
    //   [3]=screenX_x1000(0..1000), [4]=screenY_x1000(0..1000)
    void StickmanModCjGetAimState(int outAim[5]);

    // Registers libgodhand.so's ps2x::savestate::loadCount() getter so the DLC character
    // subsystem detects Quick Load / Slot Load in O(1) and immediately re-validates memory.
    using PfnSaveStateLoadCount = uint64_t (*)();
    void StickmanModSetSaveStateLoadCountFn(PfnSaveStateLoadCount fn);

    // Registers libgodhand.so's EE checkpoint counter pointers so synchronous CallGuestFn()
    // helpers (cModel_removeMesh, setupMesh, addMesh, etc.) run atomically without mid-call yields.
    void StickmanModSetEeCheckpointPtrs(uint64_t *deferredPtr, uint64_t *budgetPtr);

    // Legacy VU1/GS overlay is permanently disabled (all characters now render 100% natively
    // through PS2 VU1 & cModel_setupModel with zero GS VRAM clobbering or CGI overlay).
    inline bool StickmanModActive() { return false; }
    inline void StickmanModRecordVu1Matrix(const float[16]) {}

    // Installs native PS2 engine hooks (cModel_setupModel, cModel_calcParts, cModel_Trans,
    // cModel_setTextureExchange, ComboObj_startNext, func_002A8578, cCoreSave_getComboMax)
    // into libgodhand.so's flat dispatch table.
    int StickmanModInstallTableHooks(PfnPs2GuestFunc *table, uint32_t tableBase,
                                     uint32_t tableEnd, uint32_t tableCount);
} // namespace pcsx2gs
