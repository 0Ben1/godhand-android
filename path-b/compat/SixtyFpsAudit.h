#pragma once

#include <cstdint>

namespace pcsx2gs
{
    using PfnPs2GuestFunc = void (*)(uint8_t *rdram, void *ctx, void *runtime);

    // Patch PS2Runtime's flat guest-function dispatch table (indexed by (ps2Addr - tableBase) >> 2)
    // to install zero-overhead audit wrappers around core God Hand timing/motion/physics subsystems.
    int SixtyFpsAuditInstallTableHooks(PfnPs2GuestFunc *table, uint32_t tableBase, uint32_t tableEnd, uint32_t tableCount);

    // Called from BridgePnachApplyContinuous every guest frame (works on title screen, menus, and gameplay).
    void SixtyFpsAuditOnPnachTick(const uint8_t *rdram);

    // Called from BridgeVK when 60 FPS mode or patch state changes, or on present.
    void SixtyFpsAuditNotifyModeChange(bool enabled, int speedPatchesApplied, bool pnachHooked);
    void SixtyFpsAuditNotifyPresent();

    // Returns how many audit hooks were installed into libgodhand.so's dispatch table.
    int SixtyFpsAuditHookCount();
} // namespace pcsx2gs
