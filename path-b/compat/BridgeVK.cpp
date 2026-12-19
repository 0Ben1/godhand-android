// libpcsx2gs.so (Android): the C interface of compat/pcsx2gs_api.h over PCSX2's GS,
// Vulkan renderer, surfaceless. Path B stage B1.
//
// This is compat/Bridge.cpp (the Windows/DX11 bridge of the same GS at the same
// upstream commit) with the platform parts replaced:
//   - WindowInfo::Type::Surfaceless instead of a Win32 child window; there is
//     no swap chain. The host (the game's GSPcsx2Backend) owns the Android
//     surface and presents pixels itself, so the composed frame is harvested
//     through the extra exports pcsx2gs_grab_frame()/pcsx2gs_grab_frame2()
//     below (GSRenderer::VSync merges DISPFB into the device's current
//     texture even without a swap chain). Since stage B3 the harvest is
//     pipelined: at each vsync the bridge records the snapshot (stretch +
//     download copy, the GPU steps of GSRenderer::SaveSnapshotToMemory)
//     into a ring of fence-tracked staging buffers and submits it without
//     waiting; a grab polls the fences and serves the freshest COMPLETED
//     capture, so the present path never blocks on a readback and lags the
//     GS by about one field. B1/B2 instead ran the synchronous snapshot per
//     grab (~6.6 ms of gs-fetch per present on the owner's POCO F5). The
//     API table and its version are unchanged; the grabs are separate
//     exports, the same pattern pcsx2gs_set_aspect already uses.
//   - GSRendererType::VK instead of DX11; GSDeviceVK feature paths are logged
//     after open (framebuffer fetch / texture barrier / ROV / stencil), which
//     is the B1 feature-negotiation evidence for the owner's driver.
//   - No DXGI present statistics, no Urban Reign game fixes (those were that
//     port's GameIndex entry; God Hand has none), no BMP snapshot file writer
//     (the grab export replaces it; Snapshot reports failure).
//   - Exports use default visibility instead of __declspec(dllexport).
//
// Threading, pre-pipeline (stages B1-B7): every entry point is called on the
// game's GS worker thread (the threaded backend serializes
// Open/Gif/Vsync/Present there), so the grab cache below needs no locking.
//
// Stage B8 (PATH-BRIDGE-PIPELINE.md): the base is first reconstructed to the
// stage-B3/B5 bridge the owner approved as pathb5 (pipelined capture ring,
// raw merged-texture serve; the stage-B6 canvas composition and the stage-B7
// open-time warm-up are removed again — they are later deltas, not part of
// that base). On top of it, the bridge gains its own GS thread, PCSX2's own
// MTGS arrangement: Gif/Vsync only enqueue into a bounded item queue
// (bounded in fields) and the bridge thread executes the GS in stream
// order, so the core's worker no longer executes the GS synchronously and
// the core's per-field queue drains stop serializing the game behind full
// GS execution of the backlog. Entry points whose result the caller
// consumes (readbacks, VRAM snapshots, resets) are fence items: executed in
// stream order on the bridge thread, waited on by the caller. The capture
// state is then written by the bridge thread and read by the grab caller,
// so it is guarded by g_captureMutex below. PS2X_GS_PIPELINE=0 restores the
// direct synchronous calls (the reconstructed base behaviour) in the same
// binary; PS2X_GS_PIPELINE_DEPTH=n sets the field bound (default 2).
//
// Harvest fastpath (PATH-PRESENT.md): with PS2X_GS_HARVEST_FASTPATH on
// (the default), the grab serves the freshest materialized capture
// directly from its ring slot — the serve cache keeps only metadata and
// the slot -> serve-cache copy is gone — and capture materialization
// (the staging -> slot copy) runs only on the bridge thread inside
// CaptureFrame; the grab path only checks fences. =0 restores the
// staged serve below verbatim.
#include "pcsx2gs_api.h"
#include "pcsx2gs_host.h"
#include "Vu1NeonOverrides.h"
#include "SixtyFpsAudit.h"
#include "StickmanMod.h"

#include "Config.h"
#include "GS/GS.h"
#include "GS/GSPerfMon.h"
#include "GS/Renderers/Common/GSRenderer.h"
#include "GS/Renderers/Vulkan/GSDeviceVK.h"
#include "GS/Renderers/Vulkan/GSTextureVK.h"
#include "GS/Renderers/Vulkan/VKShaderCache.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <jni.h>
#include <vulkan/vulkan_android.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <functional>
#include <initializer_list>
#include <link.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern Pcsx2Config EmuConfig;

namespace
{
    // The GS reads its privileged registers (PMODE, DISPFBn, CSR...) from this block, in the PS2 layout.
    alignas(16) u8 g_regs[0x2000] = {};
    // Atomic since stage B8: written by Open/Close (on the bridge thread when
    // the pipeline is on) and read by every entry point on its caller's thread.
    std::atomic<bool> g_open{false};
    WindowInfo g_window;

    // Guards m_mem access when ReadLocal bypasses PipeCall under NoReadbacks, vs CloseDirect/ResetDirect.
    std::mutex g_localMemMutex;

    // Forward declarations for helpers defined below.
    void EnsureSharedPresentHooks();
    void ApplyTensorG3ThreadAffinity();
    void ReportAdpfFrameDuration(int64_t durationNs);
    int ApplySixtyFpsSpeedPatches(bool enable);

    void ApplyEnvOverrides()
    {
        setenv("PS2X_VU1_PROF_RUNS", "0", 1);
        setenv("PS2X_VU1_SEQ", "0", 1);
        setenv("PS2X_IOP_THREAD_STATS", "0", 1);
        setenv("PS2X_VU1_TRACE", "0", 1);
        setenv("PS2X_DISABLE_MIP_CLAMP", "1", 1);
#ifdef PATHB_WAYDROID
        setenv("PS2X_EE_DEFER_CYCLES", "4096", 1);
        setenv("PS2X_EE_GS_POLL_CYCLES", "2048", 1);
#else
        setenv("PS2X_EE_DEFER_CYCLES", "1024", 1);
        setenv("PS2X_EE_GS_POLL_CYCLES", "1024", 1);
#endif
        const char *rawMtvu = std::getenv("PS2X_MTVU_RAW");
        const int overwriteMtvu = (rawMtvu && *rawMtvu == '1') ? 0 : 1;
        setenv("PS2X_MTVU_VBLANK_WAIT", "1", overwriteMtvu);
        setenv("PS2X_VU1_VBLANK_BOUND", "1", overwriteMtvu);
        setenv("PS2X_VU1_LIVE_REGS", "1", 0);
        setenv("PS2X_VU1_TRAINMERGE", "1", 0);
        setenv("PS2X_PRESENT_SYNC", "0", 0);
        setenv("PS2X_VIF_SIMD_UNPACK", "1", 0);
        setenv("PS2X_VU1_SIMD_CLIP", "1", 0);
        setenv("PS2X_SPU2_INTERP", "gauss", 1);
        setenv("PS2X_SPU2_REVERB", "1", 1);
        unsetenv("PS2X_VU1_CAPTURE");
        unsetenv("PS2X_VU0_CAPTURE");
        unsetenv("PS2X_GS_DUMP");
        unsetenv("PS2X_TRACE_DESC");
        unsetenv("PS2X_TEX_SWIZZLE_DIAG");

        if (FILE *envFile = std::fopen("/storage/emulated/0/Android/data/dev.ptraaa.godhand/files/bridge.env", "r"))
        {
            char line[512];
            while (std::fgets(line, sizeof(line), envFile))
            {
                char *p = line;
                while (*p == ' ' || *p == '\t')
                    ++p;
                if (*p == '\0' || *p == '#' || *p == '\r' || *p == '\n')
                    continue;
                char *eq = std::strchr(p, '=');
                if (!eq)
                    continue;
                *eq = '\0';
                char *val = eq + 1;
                size_t len = std::strlen(val);
                while (len > 0 && (val[len - 1] == '\n' || val[len - 1] == '\r' || val[len - 1] == ' '))
                    val[--len] = '\0';
                if (*p != '\0')
                    setenv(p, val, 1);
            }
            std::fclose(envFile);
        }
    }

    // ------------------------------------------------------------------
    // Gameplay Experience Hooks: Clean SPU2 Mixer, DS2 Haptics, Save States,
    // Action Prompt Indicator, and Live Vulkan Visual Settings
    // ------------------------------------------------------------------
    struct Spu2Stereo
    {
        int32_t l;
        int32_t r;
    };

    using PfnSpu2MixCore = Spu2Stereo (*)(void *self, uint32_t core, const int32_t *extIn);
    using PfnSpu2RunVoice = int32_t (*)(void *self, uint32_t core, uint32_t voice);
    using PfnSpu2AdmaSample = Spu2Stereo (*)(void *self, uint32_t core);
    using PfnSpu2ReverbFrame = Spu2Stereo (*)(void *self, uint32_t core, const int32_t *wetIn);
    using PfnSetVibration = void (*)(uint32_t port, uint32_t slot, uint8_t smallMotor, uint8_t largeMotor);
    using PfnPromptFunc = void (*)(uint8_t *rdram, void *ctx, void *runtime);
    using PfnPnachApplyContinuous = size_t (*)(uint8_t *rdram);
    using PfnVoid = void (*)();

    PfnSpu2MixCore g_origSpu2MixCore = nullptr;
    PfnSpu2RunVoice g_origSpu2RunVoice = nullptr;
    PfnSpu2AdmaSample g_origSpu2AdmaSample = nullptr;
    PfnSpu2ReverbFrame g_origSpu2ReverbFrame = nullptr;
    PfnSetVibration g_origSetVibration = nullptr;
    PfnPromptFunc g_origOfferActionPrompt = nullptr;
    PfnPromptFunc g_origStepSetGrabPrompt = nullptr;
    PfnPnachApplyContinuous g_origPnachApplyContinuous = nullptr;
    PfnVoid g_fnRequestQuickSave = nullptr;
    PfnVoid g_fnRequestQuickLoad = nullptr;

    std::atomic<uintptr_t> g_profLibBase{0};
    std::atomic<uintptr_t> g_profLibEnd{0};
    std::atomic<bool> g_spu2CleanMix{true};
    std::atomic<bool> g_spu2ReverbEnabled{true};
    std::atomic<bool> g_spu2MixHooked{false};
    std::atomic<bool> g_spu2GaussForced{false};
    std::atomic<bool> g_vibHooked{false};
    std::atomic<bool> g_promptHooked{false};
    std::atomic<bool> g_pnachHooked{false};
    std::atomic<bool> g_sixtyFpsEnabled{false};
    std::atomic<bool> g_sixtyFpsAppliedOnce{false};
    std::atomic<int> g_sixtyFpsSpeedPatchesApplied{0};
    std::atomic<uint64_t> g_dupCapturesSkipped{0};
    std::atomic<uint64_t> g_spu2MixCalls{0};
    std::atomic<uint64_t> g_spu2SoftLimited{0};
    std::atomic<int32_t> g_spu2PeakPreLimit{0};

    void EnsureSpu2GaussianInterp()
    {
        // libgodhand's main() defaults PS2X_SPU2_INTERP=nearest unless overridden in godhand.ini.
        // Force 4-tap Gaussian interpolation both in env and in IopSpu2::runVoice's cached static flag
        // (verified at libgodhand.so + 0x62e5398, guard at + 0x62e53a0: 0 = gauss, 1 = nearest).
        setenv("PS2X_SPU2_INTERP", "gauss", 1);
        const uintptr_t base = g_profLibBase.load(std::memory_order_acquire);
        const uintptr_t end = g_profLibEnd.load(std::memory_order_acquire);
        constexpr uintptr_t kOffUseNearest = 0x62e5398u;
        constexpr uintptr_t kOffGuard = 0x62e53a0u;
        if (base != 0 && base + kOffGuard + 8u <= end)
        {
            uint8_t *useNearest = reinterpret_cast<uint8_t *>(base + kOffUseNearest);
            uint8_t *guard = reinterpret_cast<uint8_t *>(base + kOffGuard);
            if (__atomic_load_n(guard, __ATOMIC_ACQUIRE) != 0)
            {
                __atomic_store_n(useNearest, 0u, __ATOMIC_RELEASE);
                g_spu2GaussForced.store(true, std::memory_order_release);
            }
        }
    }

    // Packed (largeMotor << 8) | smallMotor for port 0 + monotonic timestamp in ms.
    std::atomic<uint32_t> g_vibPacked{0};
    std::atomic<int64_t> g_vibLastMs{0};
    std::atomic<uint64_t> g_vibEvents{0};
    std::atomic<int64_t> g_promptLastMs{0};

    struct VisualOverrides
    {
        std::mutex mutex;
        bool configured = false;
        int anisotropy = 0;      // 0=OFF (matches NetherSX2 zero-overhead Mali default), 4, 8, 16
        int casMode = 0;         // 0=Off, 1=SharpenOnly, 2=SharpenAndResize
        int casSharpness = 48;   // 0..100
        bool fxaa = false;
        bool vibrant = false;    // ShadeBoost vibrant preset
        float scale = 0.0f;      // 0 = keep params->scale
    };
    VisualOverrides g_visuals;

    int64_t NowMonotonicMs()
    {
        struct timespec ts{};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<int64_t>(ts.tv_sec) * 1000LL + static_cast<int64_t>(ts.tv_nsec) / 1000000LL;
    }

    inline int32_t SoftClip16(int32_t x, bool *limited)
    {
        constexpr int32_t kKnee = 26500;
        constexpr int32_t kMax = 32760;
        constexpr int32_t kRange = kMax - kKnee;
        if (x > kKnee)
        {
            if (limited)
                *limited = true;
            const int32_t over = x - kKnee;
            return kKnee + static_cast<int32_t>((static_cast<int64_t>(kRange) * over) / (over + kRange));
        }
        if (x < -kKnee)
        {
            if (limited)
                *limited = true;
            const int32_t over = -x - kKnee;
            return -(kKnee + static_cast<int32_t>((static_cast<int64_t>(kRange) * over) / (over + kRange)));
        }
        return x;
    }

    Spu2Stereo BridgeSpu2MixCore(void *self, uint32_t core, const int32_t *extIn)
    {
        if (!g_spu2GaussForced.load(std::memory_order_relaxed))
            EnsureSpu2GaussianInterp();
        if (!g_spu2CleanMix.load(std::memory_order_relaxed) ||
            !g_origSpu2RunVoice || !g_origSpu2AdmaSample)
        {
            return g_origSpu2MixCore ? g_origSpu2MixCore(self, core, extIn) : Spu2Stereo{0, 0};
        }

        const uint16_t *regs = reinterpret_cast<const uint16_t *>(reinterpret_cast<const uint8_t *>(self) + 0xc60);
        const uint32_t coreBit = (core & 1u);
        const uint32_t coreBase = coreBit << 9;

        const uint32_t vmixL = static_cast<uint32_t>(regs[coreBase | 0xc4u]) |
                               (static_cast<uint32_t>(regs[coreBase | 0xc5u]) << 16);
        const uint32_t vmixeL = static_cast<uint32_t>(regs[coreBase | 0xc6u]) |
                                (static_cast<uint32_t>(regs[coreBase | 0xc7u]) << 16);
        const uint32_t vmixR = static_cast<uint32_t>(regs[coreBase | 0xc8u]) |
                               (static_cast<uint32_t>(regs[coreBase | 0xc9u]) << 16);
        const uint32_t vmixeR = static_cast<uint32_t>(regs[coreBase | 0xcau]) |
                                (static_cast<uint32_t>(regs[coreBase | 0xcbu]) << 16);

        int32_t dryVoiceL = 0;
        int32_t dryVoiceR = 0;
        int32_t wetVoiceL = 0;
        int32_t wetVoiceR = 0;

        for (uint32_t v = 0; v < 24u; ++v)
        {
            const int32_t sample = g_origSpu2RunVoice(self, core, v);
            if (sample == 0)
                continue;
            const uint32_t vOff = (coreBase + (v << 3)) & 0x2f8u;
            const int16_t rawL = static_cast<int16_t>(regs[vOff]);
            const int16_t rawR = static_cast<int16_t>(regs[vOff | 1u]);
            const int32_t volL = (rawL < 0) ? 0 : static_cast<int16_t>(rawL << 1);
            const int32_t volR = (rawR < 0) ? 0 : static_cast<int16_t>(rawR << 1);
            // -4.1 dB voice bus headroom (5/8) prevents multi-voice hits/screams from slamming rails.
            const int32_t sl = static_cast<int32_t>((static_cast<int64_t>(sample) * volL * 5) >> 18);
            const int32_t sr = static_cast<int32_t>((static_cast<int64_t>(sample) * volR * 5) >> 18);
            const uint32_t bit = 1u << v;
            if (vmixL & bit)
                dryVoiceL += sl;
            if (vmixR & bit)
                dryVoiceR += sr;
            if (vmixeL & bit)
                wetVoiceL += sl;
            if (vmixeR & bit)
                wetVoiceR += sr;
        }

        const uint16_t mmix = regs[coreBase | 0xccu];
        const Spu2Stereo adma = g_origSpu2AdmaSample(self, core);

        const uint32_t cOff = coreBit * 20u;
        const uint32_t mvolIdx = (0x3b0u + cOff) & 0x3fcu;
        const uint32_t evolIdx = (0x3b2u + cOff) & 0x3feu;
        const uint32_t avolIdx = (0x3b4u + cOff) & 0x3fcu;
        const uint32_t bvolIdx = (0x3b6u + cOff) & 0x3feu;

        const int32_t admaL = static_cast<int32_t>((static_cast<int64_t>(adma.l) * static_cast<int16_t>(regs[bvolIdx])) >> 15);
        const int32_t admaR = static_cast<int32_t>((static_cast<int64_t>(adma.r) * static_cast<int16_t>(regs[bvolIdx | 1u])) >> 15);
        const int32_t extL = static_cast<int32_t>((static_cast<int64_t>(extIn[0]) * static_cast<int16_t>(regs[avolIdx])) >> 15);
        const int32_t extR = static_cast<int32_t>((static_cast<int64_t>(extIn[1]) * static_cast<int16_t>(regs[avolIdx | 1u])) >> 15);

        const int32_t wetInL = ((mmix & (1u << 9)) ? wetVoiceL : 0) +
                               ((mmix & (1u << 5)) ? admaL : 0) +
                               ((mmix & (1u << 1)) ? extL : 0);
        const int32_t wetInR = ((mmix & (1u << 8)) ? wetVoiceR : 0) +
                               ((mmix & (1u << 4)) ? admaR : 0) +
                               ((mmix & (1u << 0)) ? extR : 0);

        Spu2Stereo rev{0, 0};
        if (g_spu2ReverbEnabled.load(std::memory_order_relaxed) && g_origSpu2ReverbFrame)
        {
            const int32_t wetClamped[2] = {SoftClip16(wetInL, nullptr), SoftClip16(wetInR, nullptr)};
            rev = g_origSpu2ReverbFrame(self, core, wetClamped);
        }

        const int32_t revL = static_cast<int32_t>((static_cast<int64_t>(rev.l) * static_cast<int16_t>(regs[evolIdx])) >> 15);
        const int32_t revR = static_cast<int32_t>((static_cast<int64_t>(rev.r) * static_cast<int16_t>(regs[evolIdx | 1u])) >> 15);

        const int32_t sumL = ((mmix & (1u << 11)) ? dryVoiceL : 0) +
                             ((mmix & (1u << 7)) ? admaL : 0) +
                             ((mmix & (1u << 3)) ? extL : 0) + revL;
        const int32_t sumR = ((mmix & (1u << 10)) ? dryVoiceR : 0) +
                             ((mmix & (1u << 6)) ? admaR : 0) +
                             ((mmix & (1u << 2)) ? extR : 0) + revR;

        if ((regs[coreBase | 0xcdu] & 0x4000u) == 0u)
            return Spu2Stereo{0, 0};

        const int16_t rawML = static_cast<int16_t>(regs[mvolIdx]);
        const int16_t rawMR = static_cast<int16_t>(regs[mvolIdx | 1u]);
        const int32_t mvolL = (rawML < 0) ? 0 : static_cast<int16_t>(rawML << 1);
        const int32_t mvolR = (rawMR < 0) ? 0 : static_cast<int16_t>(rawMR << 1);

        const int32_t outL = static_cast<int32_t>((static_cast<int64_t>(sumL) * mvolL) >> 15);
        const int32_t outR = static_cast<int32_t>((static_cast<int64_t>(sumR) * mvolR) >> 15);

        const int32_t absPeak = std::max(outL < 0 ? -outL : outL, outR < 0 ? -outR : outR);
        int32_t prevPeak = g_spu2PeakPreLimit.load(std::memory_order_relaxed);
        if (absPeak > prevPeak)
            g_spu2PeakPreLimit.store(absPeak, std::memory_order_relaxed);

        bool limited = false;
        const Spu2Stereo finalOut{SoftClip16(outL, &limited), SoftClip16(outR, &limited)};
        g_spu2MixCalls.fetch_add(1u, std::memory_order_relaxed);
        if (limited)
            g_spu2SoftLimited.fetch_add(1u, std::memory_order_relaxed);
        return finalOut;
    }

    void BridgeSetVibration(uint32_t port, uint32_t slot, uint8_t smallMotor, uint8_t largeMotor)
    {
        if (port == 0u && slot == 0u)
        {
            const uint32_t packed = (static_cast<uint32_t>(largeMotor) << 8) | static_cast<uint32_t>(smallMotor);
            g_vibPacked.store(packed, std::memory_order_release);
            g_vibLastMs.store(NowMonotonicMs(), std::memory_order_release);
            if (packed != 0u)
                g_vibEvents.fetch_add(1u, std::memory_order_relaxed);
        }
        if (g_origSetVibration)
            g_origSetVibration(port, slot, smallMotor, largeMotor);
    }

    void BridgeOfferActionPrompt(uint8_t *rdram, void *ctx, void *runtime)
    {
        g_promptLastMs.store(NowMonotonicMs(), std::memory_order_release);
        if (g_origOfferActionPrompt)
            g_origOfferActionPrompt(rdram, ctx, runtime);
    }

    void BridgeStepSetGrabPrompt(uint8_t *rdram, void *ctx, void *runtime)
    {
        g_promptLastMs.store(NowMonotonicMs(), std::memory_order_release);
        if (g_origStepSetGrabPrompt)
            g_origStepSetGrabPrompt(rdram, ctx, runtime);
    }

    constexpr int kSixtyFpsSpeedPatchCount = 8;
    std::atomic<int64_t> g_gameFieldCpuNs{0};
    std::atomic<int64_t> g_lastAdpfReportNs{0};
    std::atomic<long> g_lastPrimeMaxKhz{0};
    std::atomic<long> g_lastBackupMaxKhz{0};

    size_t BridgePnachApplyContinuous(uint8_t *rdram)
    {
        // Measure GameThread's actual CPU work per EE field so ADPF gets real EE load
        // instead of only PCSX2GSThread's ~0.8 ms active time.
        static int64_t s_prevGameCpuNs = 0;
        struct timespec cpuTs{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpuTs) == 0)
        {
            const int64_t nowCpuNs = static_cast<int64_t>(cpuTs.tv_sec) * 1000000000LL + cpuTs.tv_nsec;
            if (s_prevGameCpuNs != 0 && nowCpuNs > s_prevGameCpuNs)
            {
                const int64_t deltaNs = nowCpuNs - s_prevGameCpuNs;
                if (deltaNs < 50000000LL)
                    g_gameFieldCpuNs.store(deltaNs, std::memory_order_relaxed);
            }
            s_prevGameCpuNs = nowCpuNs;
        }

        size_t res = g_origPnachApplyContinuous ? g_origPnachApplyContinuous(rdram) : 0u;
        if (rdram)
        {
            // God Hand (SLUS-21503) frame-divider byte at EE RAM 0x00747A09:
            // 2 = stock 30 FPS, 1 = 60 FPS gameplay (from Seville's SLUS-21503 patch).
            // During Event.rel cutscenes (global gameFlags 0x00747A84 bit 0x20000000, verified in
            // cEvent_playStart_0x296458 / cEvent_endPlay_0x297128 / cEvent__isPlaying_0x297c20),
            // God Hand always steps cutscene logic at 30 Hz. Forcing div=1 during cutscenes halves
            // cutscene actor animations (moveMotion/Motion_seq_ctr -> 15 FPS) and effects while
            // desyncing cutscene audio/dialogue timing. Hold stock div=2 during cutscenes and
            // restore div=1 on the first post-cutscene gameplay vblank.
            constexpr uintptr_t kFrameDividerAddr = 0x00747A09u;
            constexpr uintptr_t kGameFlagsAddr = 0x00747A84u;
            uint32_t gameFlags = 0u;
            std::memcpy(&gameFlags, rdram + kGameFlagsAddr, sizeof(gameFlags));
            const bool inCutscene = (gameFlags & 0x20000000u) != 0u;
            if (g_sixtyFpsEnabled.load(std::memory_order_relaxed))
            {
                if (rdram[kFrameDividerAddr] != 0u)
                {
                    rdram[kFrameDividerAddr] = inCutscene ? 2u : 1u;
                    g_sixtyFpsAppliedOnce.store(true, std::memory_order_relaxed);
                }
            }
            else
            {
                g_sixtyFpsAppliedOnce.store(false, std::memory_order_relaxed);
                // Stock God Hand never sets frame-divider to 1; if 1 is present while 60 FPS is
                // OFF (e.g. after Quick Loading a save state captured in 60 FPS), restore 2 (30 FPS).
                if (rdram[kFrameDividerAddr] == 1u)
                    rdram[kFrameDividerAddr] = 2u;
            }
            pcsx2gs::SixtyFpsAuditOnPnachTick(rdram);
        }
        return res;
    }

    void ApplyVisualOverridesToGSOptions(Pcsx2Config::GSOptions &options)
    {
        std::lock_guard<std::mutex> lock(g_visuals.mutex);
        options.MaxAnisotropy = static_cast<u8>(std::clamp(g_visuals.anisotropy, 0, 16));
        options.CASMode = static_cast<GSCASMode>(std::clamp(g_visuals.casMode, 0, 2));
        options.CAS_Sharpness = static_cast<u8>(std::clamp(g_visuals.casSharpness, 0, 100));
        options.FXAA = g_visuals.fxaa;
        options.ShadeBoost = g_visuals.vibrant;
        if (g_visuals.vibrant)
        {
            options.ShadeBoost_Brightness = 52;
            options.ShadeBoost_Contrast = 56;
            options.ShadeBoost_Saturation = 62;
            options.ShadeBoost_Gamma = 48;
        }
        else
        {
            options.ShadeBoost_Brightness = 50;
            options.ShadeBoost_Contrast = 50;
            options.ShadeBoost_Saturation = 50;
            options.ShadeBoost_Gamma = 50;
        }
        if (g_visuals.scale >= 0.5f)
            options.UpscaleMultiplier = std::max(1.0f, g_visuals.scale);
    }

    // Shared-present layout matching libgodhand.so's GSSharedPresent::Frame.
    struct SharedPresentFrame
    {
        u32 glTexId;
        u32 width;
        u32 height;
        u8 reserved[36];
    };

    std::atomic<bool> g_sharedPresentActive{false};
    char g_sharedHookStatus[192] = "not initialized";
    char g_fastDispatchStatus[96] = "not initialized";
    std::atomic<int> g_pltDevirtCount{0};
    std::atomic<uint64_t> g_fastDispatchCycles{0};
    std::atomic<int> g_vu1HotpathPatchesApplied{0};
    constexpr int kVu1HotpathPatchTotal = 55;
    std::atomic<int> g_vu1HotpathPatchErrno{0};

    constexpr uint32_t kProfMaxFrames = 10;
    constexpr uint32_t kMaxPcSamples = 6000;
    constexpr int kProfSlots = 4;
    struct PcSample
    {
        uintptr_t frames[kProfMaxFrames];
        uint8_t depth;
    };
    struct ProfRwRange
    {
        uintptr_t start;
        uintptr_t end;
    };
    constexpr size_t kMaxProfRwRanges = 4096;
    ProfRwRange g_profRwRanges[kMaxProfRwRanges];
    std::atomic<size_t> g_profRwCount{0};

    std::atomic<pid_t> g_profTids[kProfSlots] = {0, 0, 0, 0};
    std::atomic<bool> g_profActive{false};
    std::atomic<bool> g_profThreadBusy{false};
    std::atomic<uint32_t> g_profCount[kProfSlots] = {0, 0, 0, 0};
    PcSample g_profSamples[kProfSlots][kMaxPcSamples];

    bool IsReadableStackAddr(uintptr_t addr, size_t len)
    {
        const size_t n = g_profRwCount.load(std::memory_order_acquire);
        size_t lo = 0, hi = n;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (g_profRwRanges[mid].end <= addr)
                lo = mid + 1;
            else if (g_profRwRanges[mid].start > addr)
                hi = mid;
            else
                return (addr + len <= g_profRwRanges[mid].end);
        }
        return false;
    }

    void PcSampleSignalHandler(int, siginfo_t *, void *uctx)
    {
        const int savedErrno = errno;
        if (uctx && g_profActive.load(std::memory_order_relaxed))
        {
            const pid_t tid = static_cast<pid_t>(syscall(__NR_gettid));
            int slot = -1;
            for (int s = 0; s < kProfSlots; ++s)
            {
                if (tid == g_profTids[s].load(std::memory_order_relaxed))
                {
                    slot = s;
                    break;
                }
            }
            if (slot >= 0)
            {
                const uint32_t idx = g_profCount[slot].fetch_add(1, std::memory_order_relaxed);
                if (idx < kMaxPcSamples)
                {
                    const ucontext_t *uc = static_cast<const ucontext_t *>(uctx);
                    constexpr uintptr_t kVaMask = 0x0000ffffffffffffULL;
                    PcSample &out = g_profSamples[slot][idx];
                    out.frames[0] = static_cast<uintptr_t>(uc->uc_mcontext.pc) & kVaMask;
                    out.frames[1] = static_cast<uintptr_t>(uc->uc_mcontext.regs[30]) & kVaMask;
                    uint8_t d = 2;
                    uintptr_t fp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]) & kVaMask;
                    const uintptr_t sp = static_cast<uintptr_t>(uc->uc_mcontext.sp) & kVaMask;
                    while (d < kProfMaxFrames && fp >= sp && (fp & 0x7u) == 0 && IsReadableStackAddr(fp, 16))
                    {
                        const uintptr_t nextFp = (*reinterpret_cast<const uintptr_t *>(fp)) & kVaMask;
                        const uintptr_t lr = (*reinterpret_cast<const uintptr_t *>(fp + sizeof(uintptr_t))) & kVaMask;
                        if (lr == 0)
                            break;
                        out.frames[d++] = lr;
                        if (nextFp <= fp || nextFp - fp > 0x200000u)
                            break;
                        fp = nextFp;
                    }
                    out.depth = d;
                }
            }
        }
        errno = savedErrno;
    }

    struct ProfModule
    {
        uintptr_t base;
        uintptr_t end;
        std::string name;
    };

    void FormatAddr(uintptr_t addr, const std::vector<ProfModule> &mods, char *buf, size_t bufLen)
    {
        for (const auto &m : mods)
        {
            if (addr >= m.base && addr < m.end)
            {
                const uintptr_t off = addr - m.base;
                if (m.name.find("libgodhand.so") != std::string::npos)
                {
                    std::snprintf(buf, bufLen, "gh+0x%lx", static_cast<unsigned long>(off));
                    return;
                }
                Dl_info info{};
                if (dladdr(reinterpret_cast<const void *>(addr), &info) && info.dli_sname)
                {
                    const char *baseName = std::strrchr(m.name.c_str(), '/');
                    baseName = baseName ? baseName + 1 : m.name.c_str();
                    std::snprintf(buf, bufLen, "%s!%s+0x%lx", baseName, info.dli_sname,
                                  static_cast<unsigned long>(addr - reinterpret_cast<uintptr_t>(info.dli_saddr)));
                    return;
                }
                const char *baseName = std::strrchr(m.name.c_str(), '/');
                baseName = baseName ? baseName + 1 : m.name.c_str();
                std::snprintf(buf, bufLen, "%s+0x%lx", baseName, static_cast<unsigned long>(off));
                return;
            }
        }
        std::snprintf(buf, bufLen, "0x%lx", static_cast<unsigned long>(addr));
    }

    void StartPcSampleWindowAsync()
    {
        if (g_profThreadBusy.exchange(true))
            return;
        std::thread([]() {
            struct sigaction oldSa{};
            if (sigaction(SIGWINCH, nullptr, &oldSa) != 0 ||
                (oldSa.sa_handler != SIG_DFL && oldSa.sa_handler != SIG_IGN &&
                 oldSa.sa_sigaction != PcSampleSignalHandler))
            {
                g_profThreadBusy.store(false);
                return;
            }

            // Snapshot readable rw-p ranges from /proc/self/maps for safe FP unwinding.
            size_t rwCount = 0;
            if (FILE *mf = std::fopen("/proc/self/maps", "r"))
            {
                char line[512];
                while (rwCount < kMaxProfRwRanges && std::fgets(line, sizeof(line), mf))
                {
                    unsigned long s = 0, e = 0;
                    char perms[8] = {};
                    if (std::sscanf(line, "%lx-%lx %7s", &s, &e, perms) == 3 && perms[0] == 'r' && (e - s) >= 0x4000u)
                    {
                        if (rwCount > 0 && g_profRwRanges[rwCount - 1].end == s)
                            g_profRwRanges[rwCount - 1].end = static_cast<uintptr_t>(e);
                        else
                            g_profRwRanges[rwCount++] = {static_cast<uintptr_t>(s), static_cast<uintptr_t>(e)};
                    }
                }
                std::fclose(mf);
            }
            g_profRwCount.store(rwCount, std::memory_order_release);

            struct sigaction sa{};
            sa.sa_sigaction = PcSampleSignalHandler;
            sa.sa_flags = SA_SIGINFO | SA_RESTART;
            sigemptyset(&sa.sa_mask);
            sigaction(SIGWINCH, &sa, nullptr);

            for (int s = 0; s < kProfSlots; ++s)
                g_profCount[s].store(0);
            g_profActive.store(true);

            // Create per-thread on-CPU timers (CPUCLOCK_VIRT | CPUCLOCK_PERTHREAD_MASK -> only fires while running user code, 1ms interval = 1000Hz).
            timer_t timers[kProfSlots] = {};
            bool timerActive[kProfSlots] = {false, false, false, false};
            bool anyTimer = false;
            for (int s = 0; s < kProfSlots; ++s)
            {
                const pid_t tid = g_profTids[s].load(std::memory_order_relaxed);
                if (tid <= 0)
                    continue;
                const clockid_t clk = static_cast<clockid_t>((~static_cast<uint32_t>(tid) << 3) | 6u);
                struct sigevent sev{};
                sev.sigev_notify = SIGEV_THREAD_ID;
                sev.sigev_signo = SIGWINCH;
                sev.sigev_notify_thread_id = tid;
                if (timer_create(clk, &sev, &timers[s]) == 0)
                {
                    struct itimerspec its{};
                    its.it_interval.tv_nsec = 1000000L; // 1 ms on-CPU
                    its.it_value.tv_nsec = 1000000L;
                    if (timer_settime(timers[s], 0, &its, nullptr) == 0)
                    {
                        timerActive[s] = true;
                        anyTimer = true;
                    }
                    else
                    {
                        timer_delete(timers[s]);
                    }
                }
            }

            if (anyTimer)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(5000));
                for (int s = 0; s < kProfSlots; ++s)
                {
                    if (timerActive[s])
                        timer_delete(timers[s]);
                }
            }
            else
            {
                const pid_t pid = getpid();
                for (int i = 0; i < 2000; ++i)
                {
                    for (int s = 0; s < kProfSlots; ++s)
                    {
                        const pid_t tid = g_profTids[s].load(std::memory_order_relaxed);
                        if (tid > 0)
                            syscall(__NR_tgkill, pid, tid, SIGWINCH);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }

            g_profActive.store(false);
            sigaction(SIGWINCH, &oldSa, nullptr);

            std::vector<ProfModule> mods;
            dl_iterate_phdr([](struct dl_phdr_info *info, size_t, void *data) -> int {
                if (!info || !info->dlpi_name || !info->dlpi_phdr)
                    return 0;
                uintptr_t lo = UINTPTR_MAX, hi = 0;
                for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
                {
                    if (info->dlpi_phdr[i].p_type == PT_LOAD)
                    {
                        const uintptr_t s = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
                        lo = std::min(lo, s);
                        hi = std::max(hi, static_cast<uintptr_t>(s + info->dlpi_phdr[i].p_memsz));
                    }
                }
                if (lo < hi)
                    static_cast<std::vector<ProfModule> *>(data)->push_back({info->dlpi_addr, hi, info->dlpi_name});
                return 0;
            }, &mods);

            const char *names[kProfSlots] = {"GameThread", "VUThread", "IOPThread", "PCSX2GSThread"};
            for (int s = 0; s < kProfSlots; ++s)
            {
                const uint32_t total = std::min(g_profCount[s].load(), kMaxPcSamples);
                std::unordered_map<uintptr_t, uint32_t> selfCounts;
                std::unordered_map<uintptr_t, uint32_t> inclBuckets;
                std::unordered_map<std::string, uint32_t> stackCounts;
                for (uint32_t i = 0; i < total; ++i)
                {
                    const PcSample &samp = g_profSamples[s][i];
                    if (samp.depth == 0)
                        continue;
                    selfCounts[samp.frames[0]]++;
                    std::string chain;
                    char buf[96];
                    for (uint8_t f = 0; f < samp.depth && f < 6; ++f)
                    {
                        FormatAddr(samp.frames[f], mods, buf, sizeof(buf));
                        if (f > 0)
                            chain += " <- ";
                        chain += buf;
                    }
                    stackCounts[chain]++;
                    for (uint8_t f = 0; f < samp.depth; ++f)
                    {
                        // Bucket by 256B for inclusive hotspots
                        inclBuckets[samp.frames[f] & ~uintptr_t(0xffu)]++;
                    }
                }
                std::vector<std::pair<uintptr_t, uint32_t>> selfSorted(selfCounts.begin(), selfCounts.end());
                std::sort(selfSorted.begin(), selfSorted.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
                std::vector<std::pair<std::string, uint32_t>> stackSorted(stackCounts.begin(), stackCounts.end());
                std::sort(stackSorted.begin(), stackSorted.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
                std::vector<std::pair<uintptr_t, uint32_t>> inclSorted(inclBuckets.begin(), inclBuckets.end());
                std::sort(inclSorted.begin(), inclSorted.end(), [](const auto &a, const auto &b) { return a.second > b.second; });

                std::fprintf(stderr, "[pcsx2-prof] %s on-cpu samples=%u (timer=%s):\n",
                             names[s], total, timerActive[s] ? "CPUCLOCK_SCHED" : "tgkill");
                char buf[96];
                const size_t sLimit = std::min<size_t>(selfSorted.size(), 20);
                for (size_t i = 0; i < sLimit; ++i)
                {
                    FormatAddr(selfSorted[i].first, mods, buf, sizeof(buf));
                    std::fprintf(stderr, "[pcsx2-prof]   self #%zu: %u (%.1f%%) %s\n",
                                 i + 1, selfSorted[i].second,
                                 total ? (100.0 * selfSorted[i].second / total) : 0.0, buf);
                }
                const size_t cLimit = std::min<size_t>(stackSorted.size(), 20);
                for (size_t i = 0; i < cLimit; ++i)
                {
                    std::fprintf(stderr, "[pcsx2-prof]   stack #%zu: %u (%.1f%%) %s\n",
                                 i + 1, stackSorted[i].second,
                                 total ? (100.0 * stackSorted[i].second / total) : 0.0,
                                 stackSorted[i].first.c_str());
                }
                const size_t iLimit = std::min<size_t>(inclSorted.size(), 20);
                for (size_t i = 0; i < iLimit; ++i)
                {
                    FormatAddr(inclSorted[i].first, mods, buf, sizeof(buf));
                    std::fprintf(stderr, "[pcsx2-prof]   incl256 #%zu: %u (%.1f%%) %s\n",
                                 i + 1, inclSorted[i].second,
                                 total ? (100.0 * inclSorted[i].second / total) : 0.0, buf);
                }
                std::fflush(stderr);
            }
            g_profThreadBusy.store(false);
        }).detach();
    }

    // Present harvest state (stage B3, pipelined). At every vsync,
    // CaptureFrame() records a snapshot of the just-composed frame into the
    // next ring slot and submits the command buffer without waiting, so the
    // download runs concurrently with the next field's rendering. A grab
    // polls the slots (PollCapturesLocked()) and serves the freshest capture whose
    // fence has completed, staged in the g_grab_* serve cache below.
    struct CaptureSlot
    {
        GSTexture *target = nullptr;                 // stretch target (device pool texture, recycled at teardown/resize)
        std::unique_ptr<GSDownloadTexture> download; // staging buffer receiving the copy (CPU fallback only)
        AHardwareBuffer *ahb = nullptr;
        VkImage ahbImage = VK_NULL_HANDLE;
        VkDeviceMemory ahbMem = VK_NULL_HANDLE;
        uint32_t ahbGen = 0;
        u32 width = 0;
        u32 height = 0;
        u64 fence = 0;        // device fence counter that completes the copy
        uint32_t vsync = 0;   // bridge vsync count this capture belongs to
        bool pending = false; // copy recorded, fence not yet observed complete
        bool fenceDone = false; // fence observed complete, pixels not yet copied out
        bool ready = false;   // mapped/ready for host read
        bool in_use = false;  // pinned by MainThread during glTexSubImage2D / EGLImage bind
        std::vector<u32> pixels;
    };
    constexpr size_t kCaptureSlotCount = 5;
    CaptureSlot g_captures[kCaptureSlotCount];
    size_t g_capture_next = 0;
    uint32_t g_capture_dropped = 0; // captures skipped because their ring slot was still in flight (counted, never waited on)

    // Stage B8: guards the whole capture state (ring + serve cache).
    std::mutex g_captureMutex;
    std::condition_variable g_captureCv;

    // AHB zero-copy Vulkan -> GLES shared-present state.
    bool g_ahbDisabled = false;
    bool g_ahbFailed = false;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID g_vkGetAhbProps = nullptr;
    size_t g_ahbDisplaySlot = kCaptureSlotCount;
    size_t g_ahbPrevDisplaySlot = kCaptureSlotCount;
    std::atomic<bool> g_ahbActive{false};
    std::atomic<bool> g_ahbSwizzleFailed{false};
    std::atomic<bool> g_ahbDirectCopyActive{false};
    char g_ahbStatus[128] = "uninitialized";
    uint64_t g_diagGifWallNs = 0;
    uint64_t g_diagGsVsyncWallNs = 0;
    uint64_t g_diagCapWallNs = 0;

    // MainThread-only GLES/EGL bindings for AHB zero-copy.
    EGLDisplay g_ahbEglDisplay = EGL_NO_DISPLAY;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC g_eglGetNativeClientBufferANDROID = nullptr;
    PFNEGLCREATEIMAGEKHRPROC g_eglCreateImageKHR = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC g_eglDestroyImageKHR = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC g_glEGLImageTargetTexture2DOES = nullptr;
    bool g_ahbEglResolved = false;
    bool g_ahbEglSupported = false;
    GLuint g_ahbSlotGlTex[kCaptureSlotCount] = {};
    EGLImageKHR g_ahbSlotEglImg[kCaptureSlotCount] = {};
    uint32_t g_ahbSlotBoundGen[kCaptureSlotCount] = {};
    std::vector<EGLImageKHR> g_staleEglImages;
    std::vector<GLuint> g_staleGlTextures;

    // The staged serve: the freshest completed capture, copied out once and
    // handed to every grab until a newer capture completes, so a grab's
    // size-then-copy call pair always sees the same frame.
    std::vector<u32> g_grab_pixels;
    u32 g_grab_width = 0;
    u32 g_grab_height = 0;
    uint32_t g_vsync_count = 0;
    uint32_t g_grab_vsync = 0;
    bool g_grab_valid = false;
    size_t g_grab_slot = 0; // fastpath only: the ring slot the g_grab_* metadata pins

    // Shared-present GL texture state (accessed on MainThread's GLES context + reset generation under g_captureMutex).
    GLuint g_sharedGlTex = 0;
    u32 g_sharedTexW = 0;
    u32 g_sharedTexH = 0;
    uint32_t g_sharedLastVsync = 0;
    uint32_t g_sharedResetGen = 0;
    uint32_t g_sharedLastResetGen = 0;

    bool AhbZeroCopyWanted()
    {
        if (g_ahbDisabled || g_ahbFailed)
            return false;
        static const bool envAllowed = []
        {
            const char *v = std::getenv("PS2X_GS_NO_AHB");
            return !v || *v != '1';
        }();
        if (!envAllowed || !g_sharedPresentActive.load(std::memory_order_relaxed))
            return false;
        GSDeviceVK *device = GSDeviceVK::GetInstance();
        if (!device)
            return false;
        return device->GetOptionalExtensions().vk_android_external_memory_android_hardware_buffer;
    }

    uint32_t FindVkMemoryType(VkPhysicalDevice physDev, uint32_t typeBits, VkMemoryPropertyFlags preferFlags)
    {
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(physDev, &props);
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
        {
            if ((typeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & preferFlags) == preferFlags)
                return i;
        }
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
        {
            if (typeBits & (1u << i))
                return i;
        }
        return UINT32_MAX;
    }

    void ReleaseSlotAhbLocked(CaptureSlot &slot, size_t slotIdx, GSDeviceVK *device)
    {
        if (slotIdx < kCaptureSlotCount)
        {
            if (g_ahbSlotEglImg[slotIdx] != EGL_NO_IMAGE_KHR)
            {
                g_staleEglImages.push_back(g_ahbSlotEglImg[slotIdx]);
                g_ahbSlotEglImg[slotIdx] = EGL_NO_IMAGE_KHR;
            }
            if (g_ahbSlotGlTex[slotIdx] != 0)
            {
                g_staleGlTextures.push_back(g_ahbSlotGlTex[slotIdx]);
                g_ahbSlotGlTex[slotIdx] = 0;
            }
            g_ahbSlotBoundGen[slotIdx] = 0;
        }
        VkDevice vkDev = device ? device->GetDevice() : VK_NULL_HANDLE;
        if (slot.ahbImage != VK_NULL_HANDLE && vkDev != VK_NULL_HANDLE)
        {
            vkDestroyImage(vkDev, slot.ahbImage, nullptr);
            slot.ahbImage = VK_NULL_HANDLE;
        }
        if (slot.ahbMem != VK_NULL_HANDLE && vkDev != VK_NULL_HANDLE)
        {
            vkFreeMemory(vkDev, slot.ahbMem, nullptr);
            slot.ahbMem = VK_NULL_HANDLE;
        }
        if (slot.ahb)
        {
            AHardwareBuffer_release(slot.ahb);
            slot.ahb = nullptr;
        }
    }

    bool CreateAhbBacking(GSDeviceVK *device, CaptureSlot &slot, u32 width, u32 height)
    {
        if (!device || !device->GetOptionalExtensions().vk_android_external_memory_android_hardware_buffer)
            return false;
        VkDevice vkDev = device->GetDevice();
        if (!g_vkGetAhbProps)
        {
            g_vkGetAhbProps = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
                vkGetDeviceProcAddr(vkDev, "vkGetAndroidHardwareBufferPropertiesANDROID"));
        }
        if (!g_vkGetAhbProps)
        {
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "missing vkGetAndroidHardwareBufferPropertiesANDROID");
            return false;
        }

        AHardwareBuffer_Desc desc{};
        desc.width = width;
        desc.height = height;
        desc.layers = 1;
        desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
        AHardwareBuffer *ahb = nullptr;
        if (AHardwareBuffer_allocate(&desc, &ahb) != 0 || !ahb)
        {
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "AHardwareBuffer_allocate(%ux%u) failed", width, height);
            return false;
        }

        VkAndroidHardwareBufferPropertiesANDROID ahbProps{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
        VkResult res = g_vkGetAhbProps(vkDev, ahb, &ahbProps);
        if (res != VK_SUCCESS)
        {
            AHardwareBuffer_release(ahb);
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "vkGetAndroidHardwareBufferPropertiesANDROID=%d", static_cast<int>(res));
            return false;
        }

        VkExternalMemoryImageCreateInfo extImageInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        extImageInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.pNext = &extImageInfo;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {width, height, 1u};
        ici.mipLevels = 1u;
        ici.arrayLayers = 1u;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImage image = VK_NULL_HANDLE;
        res = vkCreateImage(vkDev, &ici, nullptr, &image);
        if (res != VK_SUCCESS)
        {
            AHardwareBuffer_release(ahb);
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "vkCreateImage(AHB)=%d", static_cast<int>(res));
            return false;
        }

        const uint32_t memTypeIndex =
            FindVkMemoryType(device->GetPhysicalDevice(), ahbProps.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memTypeIndex == UINT32_MAX)
        {
            vkDestroyImage(vkDev, image, nullptr);
            AHardwareBuffer_release(ahb);
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "no matching memoryTypeBits=0x%x", ahbProps.memoryTypeBits);
            return false;
        }

        VkImportAndroidHardwareBufferInfoANDROID importInfo{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
        importInfo.buffer = ahb;

        VkMemoryDedicatedAllocateInfo dedicatedInfo{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicatedInfo.pNext = &importInfo;
        dedicatedInfo.image = image;

        VkMemoryAllocateInfo allocInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocInfo.pNext = &dedicatedInfo;
        allocInfo.allocationSize = ahbProps.allocationSize;
        allocInfo.memoryTypeIndex = memTypeIndex;

        VkDeviceMemory mem = VK_NULL_HANDLE;
        res = vkAllocateMemory(vkDev, &allocInfo, nullptr, &mem);
        if (res != VK_SUCCESS)
        {
            vkDestroyImage(vkDev, image, nullptr);
            AHardwareBuffer_release(ahb);
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "vkAllocateMemory(AHB)=%d", static_cast<int>(res));
            return false;
        }

        res = vkBindImageMemory(vkDev, image, mem, 0);
        if (res != VK_SUCCESS)
        {
            vkFreeMemory(vkDev, mem, nullptr);
            vkDestroyImage(vkDev, image, nullptr);
            AHardwareBuffer_release(ahb);
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "vkBindImageMemory(AHB)=%d", static_cast<int>(res));
            return false;
        }

        slot.ahb = ahb;
        slot.ahbImage = image;
        slot.ahbMem = mem;
        ++slot.ahbGen;
        if (slot.ahbGen == 0)
            slot.ahbGen = 1;
        std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "active (foreign=%d)",
                      device->GetOptionalExtensions().vk_ext_queue_family_foreign ? 1 : 0);
        g_ahbActive.store(true, std::memory_order_release);
        return true;
    }

    // Harvest fastpath gate (PATH-PRESENT.md §3): default on;
    // PS2X_GS_HARVEST_FASTPATH=0 restores the pre-fastpath serve verbatim
    // (serve-cache copy in RefreshServeLocked, grab-side materialization
    // through PollCapturesLocked).
    bool HarvestFastPathEnabled()
    {
        static const bool enabled = []
        {
            const char *value = std::getenv("PS2X_GS_HARVEST_FASTPATH");
            return !value || !*value || *value != '0';
        }();
        return enabled;
    }

    // Cheap fence check: marks every pending capture whose copy fence has
    // completed. No copies, no submits, no waits: the device's
    // command-buffer rotation keeps GetCompletedFenceCounter() current.
    // Any thread may run this under g_captureMutex; on the fastpath it is
    // all the grab path ever does about capture completion.
    void CheckCaptureFencesLocked()
    {
        GSDeviceVK *device = GSDeviceVK::GetInstance();
        if (!device)
            return;
        const u64 completed = device->PollLiveCompletedFenceCounter();
        for (CaptureSlot &slot : g_captures)
            if (slot.pending && completed >= slot.fence)
                slot.fenceDone = true;
    }

    // Materialization: Flush() + Map() (invalidates host cache of mapped Vulkan
    // staging buffer). When GSSharedPresent is active, MainThread uploads
    // directly from GetMapPointer() into the GLES texture via glTexSubImage2D,
    // skipping the CPU pixel copy completely. Caller holds g_captureMutex.
    void MaterializeCapturesLocked()
    {
        const bool sharedPresent = g_sharedPresentActive.load(std::memory_order_relaxed);
        for (CaptureSlot &slot : g_captures)
        {
            if (!slot.pending || !slot.fenceDone || slot.in_use)
                continue;
            slot.pending = false;
            slot.fenceDone = false;
            if (slot.ahb != nullptr)
            {
                slot.ready = true;
                continue;
            }
            if (!slot.download)
                continue;
            // The fence already completed, so Flush() takes its early return
            // (no submit, no wait); Map() then only invalidates the host cache.
            slot.download->Flush();
            const GSVector4i rc(0, 0, static_cast<int>(slot.width), static_cast<int>(slot.height));
            if (!slot.download->Map(rc))
                continue;
            if (!sharedPresent)
            {
                slot.pixels.resize(static_cast<size_t>(slot.width) * slot.height);
                const u8 *src = slot.download->GetMapPointer();
                const u32 pitch = slot.download->GetMapPitch();
                for (u32 y = 0; y < slot.height; ++y)
                    std::memcpy(&slot.pixels[y * slot.width], src + static_cast<size_t>(y) * pitch,
                                slot.width * sizeof(u32));
            }
            slot.ready = true;
        }
    }

    // Moves every capture whose copy fence has completed into its CPU pixel
    // buffer: the fence check and materialization composed, exactly the
    // pre-fastpath behaviour. Poll-only: this never submits and never
    // waits. Caller holds g_captureMutex.
    void PollCapturesLocked()
    {
        CheckCaptureFencesLocked();
        MaterializeCapturesLocked();
    }

    bool CaptureFrame()
    {
        GSDeviceVK *device = GSDeviceVK::GetInstance();
        if (!device)
            return false;
        GSTexture *current = device->GetCurrent();
        if (!current)
            return false;

        const u32 width = static_cast<u32>(current->GetWidth());
        const u32 height = static_cast<u32>(current->GetHeight());
        if (width == 0 || height == 0)
            return false;

        static const bool directAhbEnv = []
        {
            const char *value = std::getenv("PS2X_GS_AHB_DIRECT");
            return !value || !*value || *value != '0';
        }();
        const bool wantAhb = AhbZeroCopyWanted();
        const bool directAhbWanted = wantAhb && directAhbEnv &&
                                     (current->GetFormat() == GSTexture::Format::Color) &&
                                     !GSConfig.FXAA && !GSConfig.ShadeBoost;
        size_t chosen = kCaptureSlotCount;
        bool useDirectAhb = false;

        std::unique_lock<std::mutex> captureLock(g_captureMutex);
        {
            PollCapturesLocked();

            auto isAhbPinned = [](size_t idx) -> bool
            {
                return idx == g_ahbDisplaySlot || idx == g_ahbPrevDisplaySlot;
            };

            for (size_t offset = 0; offset < kCaptureSlotCount; ++offset)
            {
                const size_t idx = (g_capture_next + offset) % kCaptureSlotCount;
                const CaptureSlot &s = g_captures[idx];
                if (!s.pending && !s.in_use && !s.ready && !isAhbPinned(idx))
                {
                    chosen = idx;
                    break;
                }
            }
            if (chosen == kCaptureSlotCount)
            {
                uint32_t oldestVsync = 0;
                for (size_t offset = 0; offset < kCaptureSlotCount; ++offset)
                {
                    const size_t idx = (g_capture_next + offset) % kCaptureSlotCount;
                    const CaptureSlot &s = g_captures[idx];
                    if (!s.pending && !s.in_use && !isAhbPinned(idx) &&
                        (chosen == kCaptureSlotCount || s.vsync < oldestVsync))
                    {
                        chosen = idx;
                        oldestVsync = s.vsync;
                    }
                }
            }
            if (chosen == kCaptureSlotCount)
            {
                // The GPU or GL uploader is holding all ring slots.
                ++g_capture_dropped;
                return false;
            }

            CaptureSlot &slot = g_captures[chosen];
            slot.ready = false;
            slot.pending = false;
            slot.fenceDone = false;

            const bool hasBacking = (slot.ahb != nullptr || slot.download != nullptr || slot.target != nullptr);
            if (hasBacking && (slot.width != width || slot.height != height ||
                               (wantAhb && !slot.ahb) || (!wantAhb && slot.ahb)))
            {
                if (slot.ahbImage != VK_NULL_HANDLE && slot.fence > device->GetCompletedFenceCounter())
                    device->WaitForFenceCounter(slot.fence);
                ReleaseSlotAhbLocked(slot, chosen, device);
                if (slot.target)
                {
                    device->Recycle(slot.target);
                    slot.target = nullptr;
                }
                slot.download.reset();
                slot.width = 0;
                slot.height = 0;
            }
            if (!slot.ahb && !slot.download)
            {
                if (wantAhb)
                {
                    if (!CreateAhbBacking(device, slot, width, height))
                    {
                        g_ahbFailed = true;
                        g_ahbActive.store(false, std::memory_order_release);
                        g_ahbDisplaySlot = kCaptureSlotCount;
                        g_ahbPrevDisplaySlot = kCaptureSlotCount;
                        for (size_t i = 0; i < kCaptureSlotCount; ++i)
                        {
                            if (g_captures[i].ahbImage != VK_NULL_HANDLE &&
                                g_captures[i].fence > device->GetCompletedFenceCounter())
                                device->WaitForFenceCounter(g_captures[i].fence);
                            ReleaseSlotAhbLocked(g_captures[i], i, device);
                        }
                        slot.download = device->CreateDownloadTexture(width, height, GSTexture::Format::Color);
                    }
                }
                else
                {
                    slot.download = device->CreateDownloadTexture(width, height, GSTexture::Format::Color);
                }
                if (!slot.ahb && !slot.download)
                    return false;
                slot.width = width;
                slot.height = height;
            }

            useDirectAhb = directAhbWanted && slot.ahb && slot.ahbImage != VK_NULL_HANDLE;
            if (useDirectAhb)
            {
                if (slot.target)
                {
                    device->Recycle(slot.target);
                    slot.target = nullptr;
                }
            }
            else if (!slot.target)
            {
                slot.target = device->CreateRenderTarget(static_cast<int>(width), static_cast<int>(height),
                                                         GSTexture::Format::Color, false);
                if (!slot.target)
                    return false;
            }
        }
        captureLock.unlock();

        CaptureSlot &slot = g_captures[chosen];
        if (slot.ahb && slot.ahbImage != VK_NULL_HANDLE)
        {
            GSTextureVK *srcVk = nullptr;
            if (useDirectAhb)
            {
                device->EndRenderPass();
                srcVk = static_cast<GSTextureVK *>(current);
                g_ahbDirectCopyActive.store(true, std::memory_order_relaxed);
            }
            else
            {
                const GSVector4i rc(0, 0, static_cast<int>(width), static_cast<int>(height));
                device->StretchRect(current, GSVector4(0.0f, 0.0f, 1.0f, 1.0f), slot.target, GSVector4(rc),
                                    ShaderConvert::TRANSPARENCY_FILTER, Biln);
                device->EndRenderPass();
                srcVk = static_cast<GSTextureVK *>(slot.target);
                g_ahbDirectCopyActive.store(false, std::memory_order_relaxed);
            }

            srcVk->CommitClear();
            VkCommandBuffer cmd = device->GetCurrentCommandBuffer();
            if (useDirectAhb && srcVk->GetLayout() != GSTextureVK::Layout::ColorAttachment)
            {
                VkMemoryBarrier flushColor{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                flushColor.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                flushColor.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &flushColor, 0, nullptr, 0, nullptr);
            }
            srcVk->TransitionToLayout(cmd, GSTextureVK::Layout::CopySrc);
            srcVk->SetUseFenceCounter(device->GetCurrentFenceCounter());

            VkImageMemoryBarrier toDst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            toDst.srcAccessMask = 0;
            toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toDst.image = slot.ahbImage;
            toDst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, nullptr, 0, nullptr, 1, &toDst);

            VkImageCopy region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.extent = {width, height, 1u};
            vkCmdCopyImage(cmd, srcVk->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           slot.ahbImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

            const u32 dstQueue = device->GetOptionalExtensions().vk_ext_queue_family_foreign
                                     ? VK_QUEUE_FAMILY_FOREIGN_EXT
                                     : VK_QUEUE_FAMILY_EXTERNAL;
            VkImageMemoryBarrier toExt{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            toExt.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            toExt.dstAccessMask = 0;
            toExt.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toExt.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toExt.srcQueueFamilyIndex = device->GetGraphicsQueueFamilyIndex();
            toExt.dstQueueFamilyIndex = dstQueue;
            toExt.image = slot.ahbImage;
            toExt.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                 0, 0, nullptr, 0, nullptr, 1, &toExt);
        }
        else
        {
            const GSVector4i rc(0, 0, static_cast<int>(width), static_cast<int>(height));
            device->StretchRect(current, GSVector4(0.0f, 0.0f, 1.0f, 1.0f), slot.target, GSVector4(rc),
                                ShaderConvert::TRANSPARENCY_FILTER, Biln);
            slot.download->CopyFromTexture(rc, slot.target, rc, 0);
            g_ahbDirectCopyActive.store(false, std::memory_order_relaxed);
        }

        const u64 submitFence = device->GetCurrentFenceCounter();
        captureLock.lock();
        slot.fence = submitFence;
        slot.vsync = g_vsync_count;
        slot.pending = true;
        slot.fenceDone = false;
        slot.ready = false;
        g_capture_next = (chosen + 1) % kCaptureSlotCount;
        captureLock.unlock();
        // Submit once per field with g_captureMutex UNLOCKED so a GPU fence wait
        // inside MoveToNextCommandBuffer() never blocks MainThread's gs-fetch.
        device->ExecuteCommandBuffer(false);
        return true;
    }

    // Frees the ring's device resources. Must run while the device is alive
    // (before GSclose): waits for any active MainThread GL upload to finish first.
    void DestroyCaptures()
    {
        std::unique_lock<std::mutex> lock(g_captureMutex);
        g_captureCv.wait(lock, [] {
            for (const CaptureSlot &slot : g_captures)
                if (slot.in_use)
                    return false;
            return true;
        });
        GSDeviceVK *device = GSDeviceVK::GetInstance();
        if (device)
        {
            for (const CaptureSlot &slot : g_captures)
            {
                if (slot.ahbImage != VK_NULL_HANDLE)
                {
                    device->WaitForGPUIdle();
                    break;
                }
            }
        }
        for (size_t i = 0; i < kCaptureSlotCount; ++i)
        {
            CaptureSlot &slot = g_captures[i];
            ReleaseSlotAhbLocked(slot, i, device);
            slot.download.reset();
            if (slot.target && device)
                device->Recycle(slot.target);
            slot.target = nullptr;
            slot.width = 0;
            slot.height = 0;
            slot.pending = false;
            slot.fenceDone = false;
            slot.ready = false;
            slot.pixels.clear();
        }
        g_ahbDisplaySlot = kCaptureSlotCount;
        g_ahbPrevDisplaySlot = kCaptureSlotCount;
        g_ahbActive.store(false, std::memory_order_release);
        g_capture_next = 0;
        ++g_sharedResetGen;
    }

    void InvalidateCaptures()
    {
        std::lock_guard<std::mutex> lock(g_captureMutex);
        for (CaptureSlot &slot : g_captures)
        {
            slot.pending = false;
            slot.fenceDone = false;
            slot.ready = false;
        }
        g_ahbDisplaySlot = kCaptureSlotCount;
        g_ahbPrevDisplaySlot = kCaptureSlotCount;
        g_grab_valid = false;
        g_grab_vsync = 0;
        ++g_sharedResetGen;
    }

    bool BridgeSharedPresentActive()
    {
        return g_sharedPresentActive.load(std::memory_order_relaxed);
    }

    bool EnsureAhbEglProcs()
    {
        if (g_ahbEglResolved)
            return g_ahbEglSupported;
        g_ahbEglResolved = true;
        g_ahbEglDisplay = eglGetCurrentDisplay();
        g_eglGetNativeClientBufferANDROID = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
            eglGetProcAddress("eglGetNativeClientBufferANDROID"));
        g_eglCreateImageKHR = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
            eglGetProcAddress("eglCreateImageKHR"));
        g_eglDestroyImageKHR = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
            eglGetProcAddress("eglDestroyImageKHR"));
        g_glEGLImageTargetTexture2DOES = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
            eglGetProcAddress("glEGLImageTargetTexture2DOES"));
        g_ahbEglSupported = (g_ahbEglDisplay != EGL_NO_DISPLAY &&
                             g_eglGetNativeClientBufferANDROID != nullptr &&
                             g_eglCreateImageKHR != nullptr &&
                             g_eglDestroyImageKHR != nullptr &&
                             g_glEGLImageTargetTexture2DOES != nullptr);
        if (!g_ahbEglSupported)
            std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "missing EGL/GLES AHB procs");
        return g_ahbEglSupported;
    }

    void CleanupStaleAhbGl(std::vector<EGLImageKHR> &eglStale, std::vector<GLuint> &glStale)
    {
        if (!glStale.empty())
        {
            glDeleteTextures(static_cast<GLsizei>(glStale.size()), glStale.data());
            glStale.clear();
        }
        if (!eglStale.empty())
        {
            if (g_ahbEglDisplay != EGL_NO_DISPLAY && g_eglDestroyImageKHR)
            {
                for (EGLImageKHR img : eglStale)
                    if (img != EGL_NO_IMAGE_KHR)
                        g_eglDestroyImageKHR(g_ahbEglDisplay, img);
            }
            eglStale.clear();
        }
    }

    bool BridgeSharedPresentAcquire(SharedPresentFrame *out)
    {
        if (!out || !g_open.load(std::memory_order_relaxed) || !g_sharedPresentActive.load(std::memory_order_relaxed))
            return false;
        pcsx2gs::SixtyFpsAuditNotifyPresent();

        std::vector<EGLImageKHR> staleEgl;
        std::vector<GLuint> staleGl;
        const u8 *mapPtr = nullptr;
        u32 pitch = 0;
        u32 w = 0;
        u32 h = 0;
        uint32_t vs = 0;
        uint32_t resetGen = 0;
        size_t acquiredSlot = kCaptureSlotCount;
        bool needUpload = false;
        AHardwareBuffer *ahbToBind = nullptr;
        uint32_t ahbGenToBind = 0;

        {
            std::lock_guard<std::mutex> lock(g_captureMutex);
            if (!g_staleEglImages.empty())
                staleEgl.swap(g_staleEglImages);
            if (!g_staleGlTextures.empty())
                staleGl.swap(g_staleGlTextures);

            CheckCaptureFencesLocked();
            MaterializeCapturesLocked();

            resetGen = g_sharedResetGen;
            CaptureSlot *best = nullptr;
            size_t bestIdx = kCaptureSlotCount;
            for (size_t i = 0; i < kCaptureSlotCount; ++i)
            {
                CaptureSlot &slot = g_captures[i];
                if (slot.ready && (!best || slot.vsync > best->vsync))
                {
                    best = &slot;
                    bestIdx = i;
                }
            }

            if (!best)
            {
                if (!staleEgl.empty() || !staleGl.empty())
                {
                    // Clean up stale EGL/GL objects outside lock below before returning.
                }
                else
                {
                    return false;
                }
            }
            else if (best->ahb != nullptr)
            {
                if (bestIdx != g_ahbDisplaySlot)
                {
                    g_ahbPrevDisplaySlot = g_ahbDisplaySlot;
                    g_ahbDisplaySlot = bestIdx;
                }
                if (g_ahbSlotBoundGen[bestIdx] == best->ahbGen && g_ahbSlotGlTex[bestIdx] != 0)
                {
                    w = best->width;
                    h = best->height;
                    vs = best->vsync;
                    g_sharedLastVsync = vs;
                    g_sharedLastResetGen = resetGen;
                    out->glTexId = g_ahbSlotGlTex[bestIdx];
                    out->width = w;
                    out->height = h;
                    if (staleEgl.empty() && staleGl.empty())
                        return (out->glTexId != 0 && w > 0 && h > 0);
                }
                else
                {
                    best->in_use = true;
                    acquiredSlot = bestIdx;
                    ahbToBind = best->ahb;
                    ahbGenToBind = best->ahbGen;
                    AHardwareBuffer_acquire(ahbToBind);
                    w = best->width;
                    h = best->height;
                    vs = best->vsync;
                }
            }
            else if (g_sharedGlTex == 0 || resetGen != g_sharedLastResetGen || best->vsync != g_sharedLastVsync)
            {
                best->in_use = true;
                acquiredSlot = bestIdx;
                mapPtr = best->download ? best->download->GetMapPointer() : nullptr;
                pitch = best->download ? best->download->GetMapPitch() : 0;
                w = best->width;
                h = best->height;
                vs = best->vsync;
                needUpload = (mapPtr != nullptr && w > 0 && h > 0);
            }
            else if (staleEgl.empty() && staleGl.empty())
            {
                out->glTexId = g_sharedGlTex;
                out->width = g_sharedTexW;
                out->height = g_sharedTexH;
                return (g_sharedGlTex != 0 && g_sharedTexW > 0 && g_sharedTexH > 0);
            }
            else
            {
                w = g_sharedTexW;
                h = g_sharedTexH;
            }
        }

        if (!staleEgl.empty() || !staleGl.empty())
            CleanupStaleAhbGl(staleEgl, staleGl);

        if (acquiredSlot == kCaptureSlotCount && ahbToBind == nullptr && !needUpload)
        {
            if (g_ahbDisplaySlot < kCaptureSlotCount && g_ahbSlotGlTex[g_ahbDisplaySlot] != 0 && w > 0 && h > 0)
            {
                out->glTexId = g_ahbSlotGlTex[g_ahbDisplaySlot];
                out->width = w;
                out->height = h;
                return true;
            }
            if (g_sharedGlTex != 0 && g_sharedTexW > 0 && g_sharedTexH > 0)
            {
                out->glTexId = g_sharedGlTex;
                out->width = g_sharedTexW;
                out->height = g_sharedTexH;
                return true;
            }
            return false;
        }

        if (ahbToBind != nullptr)
        {
            GLuint newTex = 0;
            EGLImageKHR newImg = EGL_NO_IMAGE_KHR;
            bool boundOk = false;
            if (EnsureAhbEglProcs())
            {
                EGLClientBuffer nativeBuf = g_eglGetNativeClientBufferANDROID(ahbToBind);
                if (nativeBuf)
                {
                    const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
                    newImg = g_eglCreateImageKHR(g_ahbEglDisplay, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                                 nativeBuf, attrs);
                }
                if (newImg != EGL_NO_IMAGE_KHR)
                {
                    GLint prevActiveTex = GL_TEXTURE0;
                    GLint prevTex2D = 0;
                    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
                    glActiveTexture(GL_TEXTURE0);
                    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex2D);

                    glGenTextures(1, &newTex);
                    glBindTexture(GL_TEXTURE_2D, newTex);
                    while (glGetError() != GL_NO_ERROR)
                    {
                    }
                    g_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, static_cast<GLeglImageOES>(newImg));
                    const GLenum bindErr = glGetError();
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

                    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex2D));
                    glActiveTexture(static_cast<GLenum>(prevActiveTex));
                    boundOk = (newTex != 0 && bindErr == GL_NO_ERROR);
                }
                else
                {
                    std::snprintf(g_ahbStatus, sizeof(g_ahbStatus), "eglCreateImageKHR err=0x%x",
                                  static_cast<unsigned>(eglGetError()));
                }
            }
            AHardwareBuffer_release(ahbToBind);

            std::lock_guard<std::mutex> lock(g_captureMutex);
            CaptureSlot &slot = g_captures[acquiredSlot];
            slot.in_use = false;
            g_captureCv.notify_all();
            if (boundOk && slot.ahbGen == ahbGenToBind)
            {
                if (g_ahbSlotGlTex[acquiredSlot] != 0)
                    glDeleteTextures(1, &g_ahbSlotGlTex[acquiredSlot]);
                if (g_ahbSlotEglImg[acquiredSlot] != EGL_NO_IMAGE_KHR && g_eglDestroyImageKHR)
                    g_eglDestroyImageKHR(g_ahbEglDisplay, g_ahbSlotEglImg[acquiredSlot]);
                g_ahbSlotGlTex[acquiredSlot] = newTex;
                g_ahbSlotEglImg[acquiredSlot] = newImg;
                g_ahbSlotBoundGen[acquiredSlot] = ahbGenToBind;
                g_sharedLastVsync = vs;
                g_sharedLastResetGen = resetGen;
                out->glTexId = newTex;
                out->width = w;
                out->height = h;
                return (newTex != 0 && w > 0 && h > 0);
            }
            if (newTex != 0)
                glDeleteTextures(1, &newTex);
            if (newImg != EGL_NO_IMAGE_KHR && g_eglDestroyImageKHR)
                g_eglDestroyImageKHR(g_ahbEglDisplay, newImg);
            if (!boundOk)
            {
                g_ahbFailed = true;
                g_ahbActive.store(false, std::memory_order_release);
                g_ahbDisplaySlot = kCaptureSlotCount;
                g_ahbPrevDisplaySlot = kCaptureSlotCount;
                for (CaptureSlot &s : g_captures)
                    s.ready = false;
            }
            return false;
        }

        if (needUpload)
        {
            GLint prevActiveTex = GL_TEXTURE0;
            GLint prevTex2D = 0;
            GLint prevRowLen = 0;
            GLint prevAlign = 4;
            GLint prevUnpackBuf = 0;
            glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
            glActiveTexture(GL_TEXTURE0);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex2D);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevRowLen);
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &prevUnpackBuf);
            if (prevUnpackBuf != 0)
                glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

            if (g_sharedGlTex != 0 && !glIsTexture(g_sharedGlTex))
            {
                g_sharedGlTex = 0;
                g_sharedTexW = 0;
                g_sharedTexH = 0;
            }
            if (g_sharedGlTex == 0)
            {
                glGenTextures(1, &g_sharedGlTex);
                glBindTexture(GL_TEXTURE_2D, g_sharedGlTex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
            else
            {
                glBindTexture(GL_TEXTURE_2D, g_sharedGlTex);
            }

            const bool sizeChanged = (g_sharedTexW != w || g_sharedTexH != h);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            if ((pitch % 4u) == 0u)
            {
                glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(pitch / 4u));
                if (sizeChanged)
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, mapPtr);
                else
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, mapPtr);
            }
            else
            {
                static std::vector<u8> s_tightScratch;
                const size_t rowBytes = static_cast<size_t>(w) * 4u;
                s_tightScratch.resize(rowBytes * h);
                for (u32 y = 0; y < h; ++y)
                    std::memcpy(s_tightScratch.data() + static_cast<size_t>(y) * rowBytes, mapPtr + static_cast<size_t>(y) * pitch, rowBytes);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                if (sizeChanged)
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, s_tightScratch.data());
                else
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, s_tightScratch.data());
            }

            glPixelStorei(GL_UNPACK_ROW_LENGTH, prevRowLen);
            glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
            if (prevUnpackBuf != 0)
                glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(prevUnpackBuf));
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex2D));
            glActiveTexture(static_cast<GLenum>(prevActiveTex));
        }

        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(g_captureMutex);
            if (acquiredSlot < kCaptureSlotCount)
            {
                g_captures[acquiredSlot].in_use = false;
                g_captureCv.notify_all();
            }
            if (needUpload && g_sharedGlTex != 0)
            {
                g_sharedLastVsync = vs;
                g_sharedLastResetGen = resetGen;
                g_sharedTexW = w;
                g_sharedTexH = h;
            }
            out->glTexId = g_sharedGlTex;
            out->width = g_sharedTexW;
            out->height = g_sharedTexH;
            ok = (g_sharedGlTex != 0 && g_sharedTexW > 0 && g_sharedTexH > 0);
        }
        return ok;
    }

    // Stages the freshest completed capture into the serve cache, if newer
    // than what is staged. Returns the staged frame's vsync counter, or 0
    // when no capture has completed yet. Caller holds g_captureMutex.
    uint32_t RefreshServeLocked()
    {
        PollCapturesLocked();
        const CaptureSlot *best = nullptr;
        for (const CaptureSlot &slot : g_captures)
            if (slot.ready && (!best || slot.vsync > best->vsync))
                best = &slot;
        if (best && (!g_grab_valid || best->vsync != g_grab_vsync))
        {
            g_grab_pixels = best->pixels;
            g_grab_width = best->width;
            g_grab_height = best->height;
            g_grab_vsync = best->vsync;
            g_grab_valid = true;
        }
        return g_grab_valid ? g_grab_vsync : 0;
    }

    // Fastpath serve staging: pins the freshest materialized capture by
    // ring index and keeps only its metadata in the g_grab_* state — the
    // pixels stay in the slot and the copy call reads them there, so the
    // slot -> serve-cache copy above is skipped. Only a strictly newer
    // capture re-pins; when nothing newer has materialized, the previous
    // pin keeps serving (the fastpath twin of the staged cache serving
    // the previous frame), and when nothing has materialized at all the
    // not-ready case is RefreshServeLocked's: 0. Caller holds
    // g_captureMutex.
    uint32_t RefreshServeFastLocked()
    {
        CheckCaptureFencesLocked();
        const CaptureSlot *best = nullptr;
        size_t bestIndex = 0;
        for (size_t i = 0; i < kCaptureSlotCount; ++i)
        {
            const CaptureSlot &slot = g_captures[i];
            if (slot.ready && (!best || slot.vsync > best->vsync))
            {
                best = &slot;
                bestIndex = i;
            }
        }
        if (best && (!g_grab_valid || best->vsync > g_grab_vsync))
        {
            g_grab_slot = bestIndex;
            g_grab_width = best->width;
            g_grab_height = best->height;
            g_grab_vsync = best->vsync;
            g_grab_valid = true;
        }
        return g_grab_valid ? g_grab_vsync : 0;
    }

    // Pcsx2GsOpenParams::options: "key=value;key=value". Same keys as the DX bridge.
    void ApplyOptions(Pcsx2Config::GSOptions &options, const char *text)
    {
        if (!text)
            return;
        std::string_view rest(text);
        while (!rest.empty())
        {
            const size_t end = rest.find(';');
            const std::string_view item = rest.substr(0, end);
            rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
            const size_t eq = item.find('=');
            if (eq == std::string_view::npos)
                continue;
            const std::string_view key = item.substr(0, eq);
            const std::string text = std::string(item.substr(eq + 1));
            const int value = std::atoi(text.c_str());
            if (key == "texture_dir")
            {
                // Replacement textures (PNG/DDS in <dir>/replacements), loaded as the game uses them.
                // Path B has no PNG/DDS loaders compiled in, so this stays inert on Android; kept for
                // parity with the DX bridge's option surface.
                pcsx2gs::SetTextureFolder(text);
                options.LoadTextureReplacements = !text.empty();
                options.LoadTextureReplacementsAsync = true;
                continue;
            }
            const auto clampU8 = [](int v, int lo, int hi) { return static_cast<u8>(std::clamp(v, lo, hi)); };
            if (key == "fxaa")
                options.FXAA = value != 0;
            else if (key == "texture_filtering")
                options.TextureFiltering = static_cast<BiFiltering>(std::clamp(value, 0, 3));
            else if (key == "trilinear")
                options.TriFilter = static_cast<TriFiltering>(std::clamp(value, -1, 2));
            else if (key == "anisotropy")
                options.MaxAnisotropy = clampU8(value, 0, 16);
            else if (key == "cas")
                options.CASMode = static_cast<GSCASMode>(std::clamp(value, 0, 2));
            else if (key == "cas_sharpness")
                options.CAS_Sharpness = clampU8(value, 0, 100);
            else if (key == "shadeboost")
                options.ShadeBoost = value != 0;
            else if (key == "brightness")
                options.ShadeBoost_Brightness = clampU8(value, 1, 100);
            else if (key == "contrast")
                options.ShadeBoost_Contrast = clampU8(value, 1, 100);
            else if (key == "saturation")
                options.ShadeBoost_Saturation = clampU8(value, 1, 100);
            else if (key == "gamma")
                options.ShadeBoost_Gamma = clampU8(value, 1, 100);
            else if (key == "tv_shader")
                options.TVShader = clampU8(value, 0, 7);
            else if (key == "present_filter")
                options.LinearPresent = static_cast<GSPostBilinearMode>(std::clamp(value, 0, 2));
            else if (key == "dithering")
                options.Dithering = clampU8(value, 0, 3);
            else if (key == "texture_precache")
                options.PrecacheTextureReplacements = value != 0;
            else if (key == "blending")
                options.AccurateBlendingUnit = static_cast<AccBlendLevel>(std::clamp(value, 0, 5));
            // M39 (godhand docs/M39-CORE-REPORT.md): the hardware download mode, previously
            // unreachable from the port (GSOptions kept its Enabled/accurate default, so every
            // renderer-internal framebuffer download stayed synchronous). Values are
            // GSHardwareDownloadMode: 0 Enabled, 1 EnabledForceFull, 2 NoReadbacks,
            // 3 Unsynchronized, 4 Disabled. The port ships 2 (NoReadbacks).
            else if (key == "hw_download")
                options.HWDownloadMode = static_cast<GSHardwareDownloadMode>(std::clamp(value, 0, 4));
            // M39: texture preloading level (0 Off, 1 Partial, 2 Full). GSOptions already
            // defaults to Full; the key exists so the resolved value is explicit in the
            // open line's options string.
            else if (key == "texture_preloading")
                options.TexturePreloading = static_cast<TexturePreloadingLevel>(std::clamp(value, 0, 2));
        }
    }

    bool EnsureWritableDir(const std::string &path)
    {
        if (path.empty())
            return false;
        std::string cur;
        cur.reserve(path.size());
        for (size_t i = 0; i < path.size(); ++i)
        {
            const char c = path[i];
            cur.push_back(c);
            if ((c == '/' && i > 0) || i + 1 == path.size())
                ::mkdir(cur.c_str(), 0755);
        }
        return ::access(path.c_str(), W_OK | X_OK) == 0;
    }

    std::string ReadSelfPackageName()
    {
        FILE *f = std::fopen("/proc/self/cmdline", "rb");
        if (!f)
            return "dev.ptraaa.godhand";
        char buf[256] = {};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        if (n == 0)
            return "dev.ptraaa.godhand";
        std::string pkg(buf);
        const size_t colon = pkg.find(':');
        if (colon != std::string::npos)
            pkg.resize(colon);
        return pkg.empty() ? std::string("dev.ptraaa.godhand") : pkg;
    }

    std::string ResolveWritableCacheDir(const char *paramCache)
    {
        if (paramCache && *paramCache && std::strcmp(paramCache, "/") != 0)
        {
            std::string sub(paramCache);
            if (sub.back() != '/')
                sub.push_back('/');
            sub += "vk_cache";
            if (EnsureWritableDir(sub))
                return sub;
        }
        const std::string pkg = ReadSelfPackageName();
        const std::string internalFiles = "/data/user/0/" + pkg + "/files/vk_cache";
        if (EnsureWritableDir(internalFiles))
            return internalFiles;
        const std::string internalCache = "/data/user/0/" + pkg + "/cache/vk_cache";
        if (EnsureWritableDir(internalCache))
            return internalCache;
        const std::string extFiles = "/sdcard/Android/data/" + pkg + "/files/vk_cache";
        if (EnsureWritableDir(extFiles))
            return extFiles;
        return paramCache ? std::string(paramCache) : std::string();
    }

    int OpenDirect(const Pcsx2GsOpenParams *params)
    {
        if (g_open || !params)
            return 0;

        ApplyEnvOverrides();
        EnsureSharedPresentHooks();
        pcsx2gs::InitVu1NeonOverrides();
        // Override main()'s unbuffered (_IONBF) FUSE log setting with a 64 KB buffer
        // so emulation threads do not stall on per-line synchronous write() syscalls.
        std::setvbuf(stdout, nullptr, _IOFBF, 65536);
        std::setvbuf(stderr, nullptr, _IOFBF, 65536);

        g_window = {};
        g_window.type = WindowInfo::Type::Surfaceless;
        g_window.surface_width = std::max(1u, params->width);
        g_window.surface_height = std::max(1u, params->height);
        pcsx2gs::SetRenderWindow(g_window);
        const std::string resolvedCacheDir = ResolveWritableCacheDir(params->cache);
        pcsx2gs::SetFolders(params->resources ? params->resources : "", resolvedCacheDir.c_str());

        Pcsx2Config::GSOptions options;
        options.Renderer = GSRendererType::VK;
        options.UpscaleMultiplier = std::max(1.0f, params->scale);
        options.AspectRatio = params->stretch ? AspectRatioType::Stretch : AspectRatioType::R4_3;
        options.HWMipmap = false;
        options.GPUPaletteConversion = true;
        options.Dithering = 0;
        options.SkipDuplicateFrames = true;
        options.LinearPresent = GSPostBilinearMode::BilinearSmooth;
        ApplyOptions(options, params->options);
        ApplyVisualOverridesToGSOptions(options);
        if (const char *v = std::getenv("PS2X_GS_BLENDING"); v && *v)
            options.AccurateBlendingUnit = static_cast<AccBlendLevel>(std::clamp(std::atoi(v), 0, 5));
        if (const char *v = std::getenv("PS2X_GS_NO_FBFETCH"); v && *v)
            options.DisableFramebufferFetch = (std::atoi(v) != 0);
        if (const char *v = std::getenv("PS2X_GS_NO_TEX_BARRIER"); v && *v)
            options.OverrideTextureBarriers = (std::atoi(v) != 0) ? 0 : -1;
        if (const char *v = std::getenv("PS2X_GS_MERGE_PP"); v && *v)
            options.UserHacks_MergePPSprite = (std::atoi(v) != 0);
        if (const char *v = std::getenv("PS2X_GS_SCALE"); v && *v)
            options.UpscaleMultiplier = std::max(1.0f, static_cast<float>(std::atof(v)));
        options.DisableShaderCache = false;
        EmuConfig.GS = options;
        // The presentation reads the current aspect ratio (PCSX2's VMManager copies it from GS.AspectRatio at boot).
        EmuConfig.CurrentAspectRatio = options.AspectRatio;

        const GSVSyncMode vsync = params->vsync == 1u ? GSVSyncMode::FIFO
                                  : params->vsync == 2u ? GSVSyncMode::Mailbox
                                                        : GSVSyncMode::Disabled;
        if (!GSopen(options, GSRendererType::VK, g_regs, vsync, false))
        {
            std::fprintf(stderr, "[pcsx2-gs] GSopen failed\n");
            std::fflush(stderr);
            return 0;
        }
        g_open = true;
        g_grab_valid = false;
        g_grab_vsync = 0;
        g_vsync_count = 0;
        g_capture_dropped = 0;
        g_fastDispatchCycles.store(0, std::memory_order_relaxed);
        InvalidateCaptures();
        int w = 0, h = 0;
        GSgetInternalResolution(&w, &h);
        std::fprintf(stderr, "[pcsx2-gs] Vulkan surfaceless, scale %.0f (%dx%d), surface %ux%u, options: %s\n", options.UpscaleMultiplier, w, h,
                     g_window.surface_width, g_window.surface_height, params->options ? params->options : "");
        std::fprintf(stderr, "[pcsx2-gs] vk cache dir: %s\n", resolvedCacheDir.c_str());
        const int patchCount = g_vu1HotpathPatchesApplied.load(std::memory_order_relaxed);
        const int patchErr = g_vu1HotpathPatchErrno.load(std::memory_order_relaxed);
        std::fprintf(stderr,
                     "[pcsx2-gs] harvest fastpath: %s | shared present: %s (%s) | ahb zero-copy: %s (%s) | fast dispatch: %s | plt-devirt: %d | vu1-neon: %s | vu1 hotpath patches: %d/%d (errno=%d)\n",
                     HarvestFastPathEnabled() ? "on" : "off",
                     g_sharedPresentActive.load(std::memory_order_relaxed) ? "on" : "off",
                     g_sharedHookStatus,
                     AhbZeroCopyWanted() ? "enabled" : "off", g_ahbStatus,
                     g_fastDispatchStatus, g_pltDevirtCount.load(std::memory_order_relaxed),
                     pcsx2gs::GetVu1NeonStatus(), patchCount, kVu1HotpathPatchTotal, patchErr);
        std::fprintf(stderr,
                     "[pcsx2-gs] gameplay-boost: spu2-clean=%s (hook=%s) | haptics=%s | prompts=%s | savestate=%s | af=%ux cas=%u(%u) fxaa=%u vibrant=%u\n",
                     g_spu2CleanMix.load(std::memory_order_relaxed) ? "on" : "off",
                     g_spu2MixHooked.load(std::memory_order_relaxed) ? "ok" : "no",
                     g_vibHooked.load(std::memory_order_relaxed) ? "ok" : "no",
                     g_promptHooked.load(std::memory_order_relaxed) ? "ok" : "no",
                     (g_fnRequestQuickSave && g_fnRequestQuickLoad) ? "ok" : "no",
                     static_cast<unsigned>(options.MaxAnisotropy),
                     static_cast<unsigned>(options.CASMode),
                     static_cast<unsigned>(options.CAS_Sharpness),
                     options.FXAA ? 1u : 0u,
                     options.ShadeBoost ? 1u : 0u);
        // Which renderer paths the feature negotiation picked on this driver.
        if (GSDeviceVK *device = GSDeviceVK::GetInstance())
        {
            const VkPhysicalDeviceProperties &props = device->GetDeviceProperties();
            std::fprintf(stderr, "[pcsx2-gs] Vulkan device: %s (vendor 0x%04x, device 0x%04x, Vulkan %u.%u.%u)\n",
                         props.deviceName, props.vendorID, props.deviceID,
                         VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
                         VK_VERSION_PATCH(props.apiVersion));
            const GSDevice::FeatureSupport f = device->Features();
            const GSDeviceVK::OptionalExtensions &oe = device->GetOptionalExtensions();
            std::fprintf(stderr,
                         "[pcsx2-gs] VK features: framebuffer_fetch=%d texture_barrier=%d feedback_loops=%d rov=%d stencil=%d "
                         "provoking_vertex=%d dxt=%d bptc=%d exts: feedback_loop_layout=%d rasterization_order=%d fragment_interlock=%d synchronization2=%d ahb=%d\n",
                         f.framebuffer_fetch ? 1 : 0, f.texture_barrier ? 1 : 0, f.feedback_loops() ? 1 : 0, f.rov ? 1 : 0,
                         f.stencil_buffer ? 1 : 0, f.provoking_vertex_last ? 1 : 0, f.dxt_textures ? 1 : 0, f.bptc_textures ? 1 : 0,
                         oe.vk_ext_attachment_feedback_loop_layout ? 1 : 0, oe.vk_ext_rasterization_order_attachment_access ? 1 : 0,
                         oe.vk_ext_fragment_shader_interlock ? 1 : 0, oe.vk_khr_synchronization2 ? 1 : 0,
                         oe.vk_android_external_memory_android_hardware_buffer ? 1 : 0);
        }
        std::fflush(stderr);
        return 1;
    }

    void CloseDirect()
    {
        if (!g_open)
            return;
        g_open = false;
        g_fastDispatchCycles.store(0, std::memory_order_relaxed);
        // The ring's resources belong to the device GSclose() is about to
        // destroy; release them first.
        DestroyCaptures();
        {
            std::lock_guard<std::mutex> memLock(g_localMemMutex);
            GSclose();
        }
        std::lock_guard<std::mutex> lock(g_captureMutex);
        g_grab_valid = false;
    }

    uint64_t g_gifCountSinceVsync = 0; // pipe thread only
    uint64_t g_prevDispfb1 = 0;        // pipe thread only
    uint64_t g_prevDispfb2 = 0;        // pipe thread only

    void GifDirect(const uint8_t *data, uint32_t qwc)
    {
        if (!g_open || !data || !qwc)
            return;
        ++g_gifCountSinceVsync;
        GSgifTransfer(data, qwc);
    }

    bool g_lastVsyncWasDuplicate = false; // pipe thread only

    void VsyncDirect(const Pcsx2GsPrivRegs *regs)
    {
        if (!g_open || !regs)
            return;
        for (u32 i = 0; i < 15u; ++i)
            std::memcpy(g_regs + i * 0x10u, &regs->regset1[i], 8);
        std::memcpy(g_regs + 0x1000, &regs->csr, 8);
        std::memcpy(g_regs + 0x1010, &regs->imr, 8);
        std::memcpy(g_regs + 0x1040, &regs->busdir, 8);
        std::memcpy(g_regs + 0x1080, &regs->siglblid, 8);
        // Detect whether the game actually drew or flipped DISPFB1/DISPFB2 since the previous
        // VSync so SkipDuplicateFrames can drop redundant duplicate 30 FPS fields (saving half
        // the GPU Merge + Vulkan capture work!).
        const bool dispfbChanged = (regs->regset1[7] != g_prevDispfb1) || (regs->regset1[9] != g_prevDispfb2);
        const bool registersWritten = (g_gifCountSinceVsync > 0u) || dispfbChanged || (g_vsync_count <= 6u);
        g_prevDispfb1 = regs->regset1[7];
        g_prevDispfb2 = regs->regset1[9];
        g_gifCountSinceVsync = 0u;
        // As PCSX2's MTGS: CSR.FIELD (bit 13) picks the field.
        const u64 prevPerfFrame = g_perfmon.GetFrame();
        const auto tVsync0 = std::chrono::steady_clock::now();
        GSvsync((regs->csr & 0x2000u) ? 0u : 1u, registersWritten);
        const auto tVsync1 = std::chrono::steady_clock::now();
        g_diagGsVsyncWallNs += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(tVsync1 - tVsync0).count());
        ++g_vsync_count;
        // If SkipDuplicateFrames skipped this duplicate field (30 FPS game on 60 Hz output),
        // avoid a redundant full-res AHB/readback copy (still submit the command buffer once).
        const u64 curPerfFrame = g_perfmon.GetFrame();
        g_lastVsyncWasDuplicate = false;
        if (curPerfFrame == prevPerfFrame && g_vsync_count > 6u &&
            (g_ahbActive.load(std::memory_order_relaxed) || g_grab_valid))
        {
            g_lastVsyncWasDuplicate = true;
            g_dupCapturesSkipped.fetch_add(1u, std::memory_order_relaxed);
            if (GSDeviceVK *device = GSDeviceVK::GetInstance())
                device->ExecuteCommandBuffer(false);
            std::lock_guard<std::mutex> lock(g_captureMutex);
            PollCapturesLocked();
            return;
        }
        // GSvsync just merged this field into the device's current texture;
        // append its pipelined snapshot to the SAME command buffer and submit once.
        const auto tCap0 = std::chrono::steady_clock::now();
        const bool submitted = CaptureFrame();
        if (!submitted)
        {
            if (GSDeviceVK *device = GSDeviceVK::GetInstance())
                device->ExecuteCommandBuffer(false);
        }
        const auto tCap1 = std::chrono::steady_clock::now();
        g_diagCapWallNs += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(tCap1 - tCap0).count());
    }

    void ResetDirect()
    {
        if (g_open)
        {
            {
                std::lock_guard<std::mutex> memLock(g_localMemMutex);
                GSreset(false);
            }
            InvalidateCaptures();
        }
    }

    void ReadFifoDirect(uint8_t *dst, uint32_t qwc)
    {
        if (g_open && dst && qwc)
            GSInitAndReadFIFO(dst, qwc);
    }

    void ResizeDirect(uint32_t width, uint32_t height)
    {
        if (!g_open || width == 0u || height == 0u)
            return;
        g_window.surface_width = width;
        g_window.surface_height = height;
        pcsx2gs::SetRenderWindow(g_window);
        // Surfaceless there is no swap chain to recreate; GSDeviceVK::ResizeWindow
        // early-returns without one. Kept for API parity with the DX bridge.
        GSResizeDisplayWindow(width, height, 1.0f);
    }

    void SetScaleDirect(float scale)
    {
        if (!g_open)
            return;
        Pcsx2Config::GSOptions options = GSConfig;
        options.UpscaleMultiplier = std::max(1.0f, scale);
        EmuConfig.GS = options;
        GSUpdateConfig(options);
    }

    void ApplyVisualsDirect()
    {
        if (!g_open)
            return;
        Pcsx2Config::GSOptions options = GSConfig;
        ApplyVisualOverridesToGSOptions(options);
        EmuConfig.GS = options;
        GSUpdateConfig(options);
        std::fprintf(stderr, "[pcsx2-gs] live visuals applied: scale=%.2f af=%ux cas=%u(%u) fxaa=%u vibrant=%u\n",
                     options.UpscaleMultiplier,
                     static_cast<unsigned>(options.MaxAnisotropy),
                     static_cast<unsigned>(options.CASMode),
                     static_cast<unsigned>(options.CAS_Sharpness),
                     options.FXAA ? 1u : 0u,
                     options.ShadeBoost ? 1u : 0u);
    }

    // As GSState::Defrost: a hardware reset (the HW renderer empties its texture cache and targets), then the memory.
    void LoadVramDirect(const uint8_t *data, uint32_t size)
    {
        std::lock_guard<std::mutex> memLock(g_localMemMutex);
        if (!g_open || !data || !g_gs_renderer)
            return;
        g_gs_renderer->Reset(true);
        std::memcpy(g_gs_renderer->m_mem.m_vm8, data, std::min<size_t>(size, g_gs_renderer->m_mem.m_vmsize));
    }

    uint32_t SaveVramDirect(uint8_t *dst, uint32_t size)
    {
        std::lock_guard<std::mutex> memLock(g_localMemMutex);
        if (!g_open || !dst || !g_gs_renderer)
            return 0;
        g_gs_renderer->Flush(GSState::GSFlushReason::SAVESTATE);
        g_gs_renderer->ReadbackTextureCache();
        const uint32_t bytes = std::min<uint32_t>(size, g_gs_renderer->m_mem.m_vmsize);
        std::memcpy(dst, g_gs_renderer->m_mem.m_vm8, bytes);
        return bytes;
    }

    // As GSState::InitReadFIFO, for an arbitrary transfer and leaving m_env/m_tr alone.
    uint32_t ReadLocalDirect(uint8_t *dst, uint32_t size, uint64_t bitbltbuf, uint64_t trxpos, uint64_t trxreg)
    {
        std::lock_guard<std::mutex> memLock(g_localMemMutex);
        if (!g_open || !dst || !size || !g_gs_renderer)
            return 0;
        GIFRegBITBLTBUF blit{bitbltbuf};
        GIFRegTRXPOS pos{trxpos};
        GIFRegTRXREG reg{trxreg};
        if (GSConfig.HWDownloadMode < GSHardwareDownloadMode::NoReadbacks)
        {
            g_gs_renderer->Flush(GSState::DOWNLOADFIFO);
            const GSVector4i rect(pos.SSAX, pos.SSAY, pos.SSAX + reg.RRW, pos.SSAY + reg.RRH);
            g_gs_renderer->InvalidateLocalMem(blit, rect);
        }
        int x = pos.SSAX, y = pos.SSAY;
        g_gs_renderer->m_mem.ReadImageX(x, y, dst, static_cast<int>(size), blit, pos, reg);
        return size;
    }

    int SnapshotDirect(const char *)
    {
        // No file writer in path B (no PNG/BMP encoder compiled in); the host
        // harvests frames through pcsx2gs_grab_frame instead.
        return 0;
    }

    // ------------------------------------------------------------------
    // Stage B8: the bridge pipeline (see the threading note at the top of
    // this file and PATH-BRIDGE-PIPELINE.md). One bridge thread executes
    // every GS call in stream order; producers only enqueue. Vsync items
    // are bounded in fields: a producer parks only while the pipeline
    // already holds PS2X_GS_PIPELINE_DEPTH uncompleted fields, which
    // replaces the old arrangement where the core's queue drains
    // serialized the game behind full GS execution of the entire queued
    // backlog, twice per field on the present path. Fence items (anything
    // whose result the caller consumes, plus open/close/reset) execute in
    // stream order on the bridge thread and signal their caller.
    // ------------------------------------------------------------------

    bool PipelineEnabled()
    {
        static const bool enabled = []
        {
            const char *value = std::getenv("PS2X_GS_PIPELINE");
            return !value || !*value || *value != '0';
        }();
        return enabled;
    }

    uint32_t PipelineDepth()
    {
        static const int envDepth = []
        {
            const char *value = std::getenv("PS2X_GS_PIPELINE_DEPTH");
            return (value && *value) ? std::clamp(std::atoi(value), 1, 8) : 0;
        }();
        if (envDepth > 0)
            return static_cast<uint32_t>(envDepth);
        // 60 FPS uses depth 2 for maximum EE+GS overlap; 30 FPS uses depth 1 to cut
        // 16.7-33.3ms of buffered input latency while GS has a full 33.3ms per unique frame.
        return g_sixtyFpsEnabled.load(std::memory_order_relaxed) ? 2u : 1u;
    }

    struct PipeFence
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;

        void Signal()
        {
            {
                std::lock_guard<std::mutex> lock(mutex);
                done = true;
            }
            cv.notify_all();
        }

        void Wait()
        {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait(lock, [&] { return done; });
        }
    };

    struct PipeItem
    {
        enum class Kind : u8
        {
            None = 0,
            Open,
            Close,
            Gif,
            Vsync,
            Reset,
            ReadFifo,
            Resize,
            SetScale,
            SetAspect,
            LoadVram,
            SaveVram,
            ReadLocal,
            Snapshot,
            ApplyVisuals,
        };

        Kind kind = Kind::None;
        std::vector<u8> buf;
        Pcsx2GsPrivRegs regs{};
        const Pcsx2GsOpenParams *openParams = nullptr;
        const void *constPtr = nullptr;
        void *ptr = nullptr;
        u32 u1 = 0;
        u32 u2 = 0;
        u64 bitbltbuf = 0;
        u64 trxpos = 0;
        u64 trxreg = 0;
        float fval = 0.0f;
        int *intResult = nullptr;
        u32 *u32Result = nullptr;
        PipeFence *fence = nullptr;
    };

    std::mutex g_pipeMutex;
    std::condition_variable g_pipeCv; // signalled on post, on vsync completion, on stop
    std::deque<PipeItem> g_pipeQueue;
    std::vector<std::vector<u8>> g_gifBufferPool;
    uint32_t g_pipeFieldsAhead = 0; // vsyncs posted, not yet completed (under g_pipeMutex)
    uint32_t g_pipeAheadMax = 0;    // window high-water of the above (under g_pipeMutex)
    bool g_pipeStop = false;        // under g_pipeMutex
    std::thread g_pipeThread;
    uint64_t g_pipeVsyncsDone = 0; // bridge thread only
    std::atomic<uint64_t> g_pipeParkNs{0};
    std::atomic<uint64_t> g_pipeParkCount{0};

    void SetAspectDirect(uint32_t mode)
    {
        EmuConfig.CurrentAspectRatio = mode == 2u ? AspectRatioType::Stretch : mode == 1u ? AspectRatioType::R16_9
                                                                                          : AspectRatioType::R4_3;
    }

    bool PinThreadCpus(pid_t tid, long numCpus, std::initializer_list<int> cpus)
    {
        cpu_set_t set;
        CPU_ZERO(&set);
        bool any = false;
        for (int cpu : cpus)
        {
            if (cpu >= 0 && cpu < numCpus)
            {
                CPU_SET(cpu, &set);
                any = true;
            }
        }
        return any && sched_setaffinity(tid, sizeof(set), &set) == 0;
    }

    struct APerformanceHintManager;
    struct APerformanceHintSession;

    using PfnAPerformanceHintGetManager = APerformanceHintManager *(*)();
    using PfnAPerformanceHintCreateSession = APerformanceHintSession *(*)(APerformanceHintManager *, const int32_t *, size_t, int64_t);
    using PfnAPerformanceHintReportActualWorkDuration = int (*)(APerformanceHintSession *, int64_t);
    using PfnAPerformanceHintUpdateTargetWorkDuration = int (*)(APerformanceHintSession *, int64_t);
    using PfnAPerformanceHintSetThreads = int (*)(APerformanceHintSession *, const int32_t *, size_t);

    struct AdpfState
    {
        std::mutex mutex;
        bool loadAttempted = false;
        bool ready = false;
        PfnAPerformanceHintGetManager getManager = nullptr;
        PfnAPerformanceHintCreateSession createSession = nullptr;
        PfnAPerformanceHintReportActualWorkDuration reportActual = nullptr;
        PfnAPerformanceHintUpdateTargetWorkDuration updateTarget = nullptr;
        PfnAPerformanceHintSetThreads setThreads = nullptr;
        APerformanceHintManager *manager = nullptr;
        APerformanceHintSession *session = nullptr;
        int32_t tids[5] = {0, 0, 0, 0, 0};
        size_t tidCount = 0;
    };
    AdpfState g_adpf;
    constexpr int64_t kAdpfTargetDurationNs = 16666667LL;

    void InitOrUpdateAdpf(pid_t vuTid, pid_t gameTid, pid_t gsTid, pid_t gifTid, pid_t mainTid)
    {
        int32_t nextTids[5] = {};
        size_t count = 0;
        if (gameTid > 0)
            nextTids[count++] = static_cast<int32_t>(gameTid);
        if (vuTid > 0)
            nextTids[count++] = static_cast<int32_t>(vuTid);
        if (gsTid > 0)
            nextTids[count++] = static_cast<int32_t>(gsTid);
        if (gifTid > 0)
            nextTids[count++] = static_cast<int32_t>(gifTid);
        if (mainTid > 0)
            nextTids[count++] = static_cast<int32_t>(mainTid);
        if (count == 0)
            return;

        std::lock_guard<std::mutex> lock(g_adpf.mutex);
        if (!g_adpf.loadAttempted)
        {
            g_adpf.loadAttempted = true;
            void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
            if (lib)
            {
                g_adpf.getManager = reinterpret_cast<PfnAPerformanceHintGetManager>(dlsym(lib, "APerformanceHint_getManager"));
                g_adpf.createSession = reinterpret_cast<PfnAPerformanceHintCreateSession>(dlsym(lib, "APerformanceHint_createSession"));
                g_adpf.reportActual = reinterpret_cast<PfnAPerformanceHintReportActualWorkDuration>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
                g_adpf.updateTarget = reinterpret_cast<PfnAPerformanceHintUpdateTargetWorkDuration>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
                g_adpf.setThreads = reinterpret_cast<PfnAPerformanceHintSetThreads>(dlsym(lib, "APerformanceHint_setThreads"));
                if (g_adpf.getManager && g_adpf.createSession && g_adpf.reportActual)
                {
                    g_adpf.manager = g_adpf.getManager();
                    g_adpf.ready = (g_adpf.manager != nullptr);
                }
            }
        }
        if (!g_adpf.ready)
            return;

        bool changed = (count != g_adpf.tidCount);
        for (size_t i = 0; !changed && i < count; ++i)
            changed = (g_adpf.tids[i] != nextTids[i]);
        if (!changed)
            return;

        if (!g_adpf.session)
        {
            g_adpf.session = g_adpf.createSession(g_adpf.manager, nextTids, count, kAdpfTargetDurationNs);
            if (g_adpf.session)
            {
                if (g_adpf.updateTarget)
                    g_adpf.updateTarget(g_adpf.session, kAdpfTargetDurationNs);
                for (size_t i = 0; i < count; ++i)
                    g_adpf.tids[i] = nextTids[i];
                g_adpf.tidCount = count;
                std::fprintf(stderr, "[pcsx2-gs] ADPF session created for %zu threads (target %.1f ms)\n",
                             count, static_cast<double>(kAdpfTargetDurationNs) / 1e6);
                std::fflush(stderr);
            }
        }
        else if (g_adpf.setThreads)
        {
            if (g_adpf.setThreads(g_adpf.session, nextTids, count) == 0)
            {
                for (size_t i = 0; i < count; ++i)
                    g_adpf.tids[i] = nextTids[i];
                g_adpf.tidCount = count;
            }
        }
    }

    void ReportAdpfFrameDuration(int64_t durationNs)
    {
        APerformanceHintSession *session = nullptr;
        PfnAPerformanceHintReportActualWorkDuration reportFn = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_adpf.mutex);
            session = g_adpf.session;
            reportFn = g_adpf.reportActual;
        }
        if (session && reportFn)
        {
            const int64_t clamped = std::clamp<int64_t>(durationNs, 100000LL, 33333333LL);
            reportFn(session, clamped);
        }
    }

    struct SocCpuTiers
    {
        bool initialized = false;
        bool hasSmt = false;
        int primeCpu = -1;
        int gameBackupCpu = -1;
        int vuCpu = -1;
        int gsCpu = -1;
        int gifCpu = -1;
        std::vector<int> mainCpus;
        std::vector<int> iopCpus;
        std::vector<int> littleCpus;
    };

    long ReadCpuFreqKhz(int cpu, const char *node)
    {
        if (cpu < 0 || !node)
            return 0;
        char p[96];
        std::snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/cpufreq/%s", cpu, node);
        long khz = 0;
        if (FILE *f = std::fopen(p, "r"))
        {
            if (std::fscanf(f, "%ld", &khz) != 1)
                khz = 0;
            std::fclose(f);
        }
        return khz;
    }

    int ReadCpuPrimarySibling(int cpu, bool *isSmtCore)
    {
        if (isSmtCore)
            *isSmtCore = false;
        if (cpu < 0)
            return cpu;
        char p[112];
        std::snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
        FILE *f = std::fopen(p, "r");
        if (!f)
            return cpu;
        char buf[64] = {};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        if (n == 0)
            return cpu;
        int first = cpu;
        if (std::sscanf(buf, "%d", &first) != 1)
            return cpu;
        if (isSmtCore)
        {
            for (size_t i = 0; i < n; ++i)
            {
                if (buf[i] == '-' || buf[i] == ',')
                {
                    *isSmtCore = true;
                    break;
                }
            }
        }
        return first;
    }

    const SocCpuTiers &GetSocCpuTiers(long numCpus)
    {
        static SocCpuTiers tiers;
        if (tiers.initialized)
            return tiers;
        tiers.initialized = true;

        struct CpuInfo
        {
            int cpu;
            long maxKhz;
            int primarySibling;
            bool isSmt;
        };
        std::vector<CpuInfo> cpus;
        cpus.reserve(static_cast<size_t>(numCpus));
        bool anySmt = false;
        for (int i = 0; i < static_cast<int>(numCpus); ++i)
        {
            bool smt = false;
            const int primary = ReadCpuPrimarySibling(i, &smt);
            anySmt = anySmt || smt;
            cpus.push_back({i, ReadCpuFreqKhz(i, "cpuinfo_max_freq"), primary, smt});
        }
        tiers.hasSmt = anySmt;

        if (anySmt)
        {
            // Hybrid / SMT host (e.g. Intel Alder Lake Waydroid): deduplicate physical cores so
            // GameThread and VUThread each get their own uncontended P-core (with SMT sibling left idle)
            // and never fall back onto a slower E-core.
            std::vector<CpuInfo> phys;
            for (const CpuInfo &c : cpus)
            {
                if (c.cpu == c.primarySibling)
                    phys.push_back(c);
            }
            if (phys.size() < 2)
                phys = cpus;
            std::sort(phys.begin(), phys.end(), [](const CpuInfo &a, const CpuInfo &b) {
                if (a.maxKhz != b.maxKhz)
                    return a.maxKhz > b.maxKhz;
                if (a.isSmt != b.isSmt)
                    return a.isSmt && !b.isSmt;
                return a.cpu < b.cpu;
            });

            if (phys.size() >= 1)
                tiers.primeCpu = phys[0].cpu;
            tiers.gameBackupCpu = -1; // Keep GameThread exclusively on P-core 0; never migrate to an E-core.
            if (phys.size() >= 2)
                tiers.vuCpu = phys[1].cpu;
            if (phys.size() >= 3)
                tiers.gsCpu = phys[2].cpu;
            if (phys.size() >= 4)
                tiers.gifCpu = phys[3].cpu;

            if (phys.size() >= 6)
                tiers.mainCpus = {phys[4].cpu, phys[5].cpu};
            else if (phys.size() >= 5)
                tiers.mainCpus = {phys[4].cpu};
            else if (phys.size() >= 3)
                tiers.mainCpus = {phys[2].cpu};

            // Keep IOPThread on its own dedicated E-cores so BOTH P-core 0 (GameThread) and
            // P-core 1 (VUThread) remain 100% uncontended with idle SMT siblings.
            if (phys.size() >= 8)
                tiers.iopCpus = {phys[6].cpu, phys[7].cpu};
            else if (phys.size() >= 7)
                tiers.iopCpus = {phys[6].cpu};
            else if (phys.size() >= 4)
                tiers.iopCpus = {phys.back().cpu};

            if (phys.size() >= 9)
            {
                for (size_t i = 8; i < phys.size(); ++i)
                    tiers.littleCpus.push_back(phys[i].cpu);
            }
            else if (phys.size() >= 5)
            {
                for (size_t i = 4; i < phys.size(); ++i)
                    tiers.littleCpus.push_back(phys[i].cpu);
            }
            else
            {
                for (const CpuInfo &c : phys)
                    tiers.littleCpus.push_back(c.cpu);
            }
            std::fprintf(stderr,
                         "[pcsx2-gs] cpu-tiers: n=%ld smt=1 phys=%zu prime=%d backup=%d vu=%d iop=%d gs=%d gif=%d\n",
                         numCpus, phys.size(), tiers.primeCpu, tiers.gameBackupCpu,
                         tiers.vuCpu, tiers.iopCpus.empty() ? -1 : tiers.iopCpus[0],
                         tiers.gsCpu, tiers.gifCpu);
            return tiers;
        }

        // Non-SMT ARM big.LITTLE path (Tensor G3 / Pixel 8a, Snapdragon, etc.) — unchanged.
        // Sort fastest first; ties preserve higher CPU index first (ARM big.LITTLE convention).
        std::sort(cpus.begin(), cpus.end(), [](const CpuInfo &a, const CpuInfo &b) {
            if (a.maxKhz != b.maxKhz)
                return a.maxKhz > b.maxKhz;
            return a.cpu > b.cpu;
        });

        // Pick top cores for the 4 hot emulation threads plus a dedicated A715 backup core for GameThread
        // (on Tensor G3: prime=8 X3, vu=7, gs=6, gif=5, gameBackup=4 A715).
        if (cpus.size() >= 1)
            tiers.primeCpu = cpus[0].cpu;
        if (cpus.size() >= 2)
            tiers.vuCpu = cpus[1].cpu;
        if (cpus.size() >= 3)
            tiers.gsCpu = cpus[2].cpu;
        if (cpus.size() >= 4)
            tiers.gifCpu = cpus[3].cpu;
        if (cpus.size() >= 5)
            tiers.gameBackupCpu = cpus[4].cpu;
        else if (cpus.size() >= 2)
            tiers.gameBackupCpu = cpus[1].cpu;

        // MainThread gets mid/big cores 3..4 (on Tensor G3: cores 4,5).
        if (cpus.size() >= 5)
            tiers.mainCpus = {cpus[4].cpu, cpus[3].cpu};
        else if (cpus.size() >= 3)
            tiers.mainCpus = {cpus[2].cpu};

        // Little/mid cores for IOP and background threads.
        const size_t n = cpus.size();
        for (size_t i = n > 4 ? n - 4 : 0; i < n; ++i)
            tiers.littleCpus.push_back(cpus[i].cpu);
        if (n >= 6)
            tiers.iopCpus = {cpus[n - 3].cpu, cpus[n - 4].cpu, cpus[n - 5].cpu};
        else
            tiers.iopCpus = tiers.littleCpus;
        return tiers;
    }

    bool PinThreadCpuVec(pid_t tid, long numCpus, const std::vector<int> &cpus)
    {
        cpu_set_t set;
        CPU_ZERO(&set);
        bool any = false;
        for (int cpu : cpus)
        {
            if (cpu >= 0 && cpu < numCpus)
            {
                CPU_SET(cpu, &set);
                any = true;
            }
        }
        return any && sched_setaffinity(tid, sizeof(set), &set) == 0;
    }

    long ReadMaliGpuMhz()
    {
        static const char *kGpuFreqPaths[] = {
            "/sys/devices/platform/1f000000.mali/cur_freq",
            "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq",
            "/sys/class/devfreq/gpufreq/cur_freq",
        };
        for (const char *path : kGpuFreqPaths)
        {
            if (FILE *f = std::fopen(path, "r"))
            {
                long raw = 0;
                if (std::fscanf(f, "%ld", &raw) == 1 && raw > 0)
                {
                    std::fclose(f);
                    // Mali reports kHz (e.g. 337000); Adreno/devfreq reports Hz (e.g. 680000000).
                    return (raw > 10000000L) ? (raw / 1000000L) : (raw / 1000L);
                }
                std::fclose(f);
            }
        }
        return 0;
    }

    void ApplyTensorG3ThreadAffinity()
    {
        const long numCpus = sysconf(_SC_NPROCESSORS_CONF);
        if (numCpus < 4)
            return;
        const SocCpuTiers &tiers = GetSocCpuTiers(numCpus);
        const long primeMaxKhz = ReadCpuFreqKhz(tiers.primeCpu, "scaling_max_freq");
        const long backupMaxKhz = ReadCpuFreqKhz(tiers.gameBackupCpu, "scaling_max_freq");
        g_lastPrimeMaxKhz.store(primeMaxKhz, std::memory_order_relaxed);
        g_lastBackupMaxKhz.store(backupMaxKhz, std::memory_order_relaxed);
        const bool primeThrottledBelowBackup =
            (tiers.gameBackupCpu >= 0 && primeMaxKhz > 0 && backupMaxKhz > 0 && primeMaxKhz < backupMaxKhz);

        DIR *dir = opendir("/proc/self/task");
        if (!dir)
            return;
        const pid_t selfPid = getpid();
        pid_t vuTid = 0;
        pid_t gameTid = 0;
        pid_t gsTid = 0;
        pid_t gifTid = 0;
        pid_t mainTid = 0;
        pid_t iopTid = 0;
        struct dirent *ent = nullptr;
        while ((ent = readdir(dir)) != nullptr)
        {
            if (ent->d_name[0] < '0' || ent->d_name[0] > '9')
                continue;
            char commPath[96];
            std::snprintf(commPath, sizeof(commPath), "/proc/self/task/%s/comm", ent->d_name);
            FILE *f = std::fopen(commPath, "r");
            if (!f)
                continue;
            char comm[32] = {};
            const size_t n = std::fread(comm, 1, sizeof(comm) - 1, f);
            std::fclose(f);
            if (n == 0)
                continue;
            for (size_t i = 0; i < n; ++i)
            {
                if (comm[i] == '\n' || comm[i] == '\r')
                {
                    comm[i] = '\0';
                    break;
                }
            }
            const pid_t tid = static_cast<pid_t>(std::atoi(ent->d_name));
            if (std::strcmp(comm, "GameThread") == 0)
            {
                if (gameTid == 0 || tid < gameTid)
                    gameTid = tid;
                // Avoid trapping GameThread on a thermally throttled prime core:
                // if prime scaling_max_freq drops below backup A715, evacuate to backup so prime cools;
                // otherwise allow {primeCpu, gameBackupCpu} so EAS + ADPF can balance smoothly.
                if (primeThrottledBelowBackup)
                {
                    PinThreadCpus(tid, numCpus, {tiers.gameBackupCpu});
                }
                else if (tiers.gameBackupCpu >= 0 && tiers.gameBackupCpu != tiers.primeCpu)
                {
                    PinThreadCpus(tid, numCpus, {tiers.primeCpu, tiers.gameBackupCpu});
                }
                else if (!PinThreadCpus(tid, numCpus, {tiers.primeCpu}))
                {
                    PinThreadCpus(tid, numCpus, {tiers.vuCpu, tiers.primeCpu});
                }
                setpriority(PRIO_PROCESS, tid, -15);
            }
            else if (std::strcmp(comm, "VUThread") == 0)
            {
                vuTid = tid;
                PinThreadCpus(tid, numCpus, {tiers.vuCpu});
                setpriority(PRIO_PROCESS, tid, -15);
            }
            else if (std::strcmp(comm, "PCSX2GSThread") == 0)
            {
                gsTid = tid;
                PinThreadCpus(tid, numCpus, {tiers.gsCpu});
                setpriority(PRIO_PROCESS, tid, -12);
            }
            else if (std::strcmp(comm, "GIFThread") == 0 || std::strcmp(comm, "GSThread") == 0)
            {
                if (std::strcmp(comm, "GIFThread") == 0)
                    gifTid = tid;
                PinThreadCpus(tid, numCpus, {tiers.gifCpu});
                setpriority(PRIO_PROCESS, tid, -10);
            }
            else if (std::strcmp(comm, "MainThread") == 0 || std::strncmp(comm, "GLThread", 8) == 0 ||
                     tid == selfPid)
            {
                if (mainTid == 0 || std::strcmp(comm, "MainThread") == 0 || std::strncmp(comm, "GLThread", 8) == 0)
                    mainTid = tid;
                PinThreadCpuVec(tid, numCpus, tiers.mainCpus);
                setpriority(PRIO_PROCESS, tid, -10);
            }
            else if (std::strcmp(comm, "IOPThread") == 0)
            {
                iopTid = tid;
                PinThreadCpuVec(tid, numCpus, tiers.iopCpus);
                setpriority(PRIO_PROCESS, tid, -10);
            }
            else if (std::strcmp(comm, "ThreadPolicy") == 0 ||
                     std::strncmp(comm, "AAudio", 6) == 0 ||
                     std::strncmp(comm, "binder", 6) == 0)
            {
                PinThreadCpuVec(tid, numCpus, tiers.littleCpus);
            }
        }
        closedir(dir);
        if (gameTid > 0)
            g_profTids[0].store(gameTid, std::memory_order_relaxed);
        if (vuTid > 0)
            g_profTids[1].store(vuTid, std::memory_order_relaxed);
        if (iopTid > 0)
            g_profTids[2].store(iopTid, std::memory_order_relaxed);
        if (gsTid > 0)
            g_profTids[3].store(gsTid, std::memory_order_relaxed);
        InitOrUpdateAdpf(vuTid, gameTid, gsTid, gifTid, mainTid);
    }

    bool PatchInstVerified(uintptr_t base, uintptr_t offset, uint32_t expected, uint32_t replacement, int *outErrno)
    {
        if (base == 0)
            return false;
        uint32_t *addr = reinterpret_cast<uint32_t *>(base + offset);
        const uint32_t cur = *addr;
        if (cur == replacement)
            return true;
        if (cur != expected)
            return false;
        const long pageSizeLong = sysconf(_SC_PAGESIZE);
        const uintptr_t pageSize = pageSizeLong > 0 ? static_cast<uintptr_t>(pageSizeLong) : 4096u;
        const uintptr_t startPage = reinterpret_cast<uintptr_t>(addr) & ~(pageSize - 1u);
        if (mprotect(reinterpret_cast<void *>(startPage), pageSize, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        {
            if (outErrno && *outErrno == 0)
                *outErrno = errno;
            return false;
        }
        __atomic_store_n(addr, replacement, __ATOMIC_RELAXED);
        __builtin___clear_cache(reinterpret_cast<char *>(addr), reinterpret_cast<char *>(addr + 1));
        return true;
    }

    int ApplySixtyFpsSpeedPatches(bool enable)
    {
        const uintptr_t base = g_profLibBase.load(std::memory_order_acquire);
        if (base == 0)
            return 0;
        // Exact ARM64 MOVZ instructions in libgodhand.so corresponding to God Hand (SLUS-21503)
        // 60 FPS speed-rate constants: 1.0f (0x3f800000) for 30 FPS <-> 0.5f (0x3f000000) for 60 FPS.
        // Note: Gene +0x5dc (0x001236ac) MUST stay 1.0f because moveMotion_0x157c18 and
        // Motion_seq_ctr_0x2c7fd0 already multiply by 0.5f when rdram[0x00747a09] == 1.
        // Enemy cEmManage +0x548 (0x0029059c) IS set to 0.5f so all 97+ enemy physics/knockback/combo
        // callers run at 1.0x real-time, while SixtyFpsAudit compensates enemy animation motStep by 2.0x.
        struct SpeedPatch
        {
            uintptr_t offset;
            uint32_t word30; // mov wX, #0x3f800000 (1.0f)
            uint32_t word60; // mov wX, #0x3f000000 (0.5f)
        };
        static constexpr SpeedPatch kPatches[kSixtyFpsSpeedPatchCount] = {
            {0x195ce8cu, 0x52a7f008u, 0x52a7e008u}, // 0x0029059c Enemy Speed & Physics (fast)
            {0x195ced4u, 0x52a7f004u, 0x52a7e004u}, // 0x0029059c Enemy Speed & Physics (slow)
            {0x3fe6e1cu, 0x52a7f00au, 0x52a7e00au}, // 0x00302d04 Special Attack Speed
            {0x1e4844cu, 0x52a7f00au, 0x52a7e00au}, // 0x0010d694 God Hand Gauge Drain Speed
            {0x16c9f00u, 0x52a7f00au, 0x52a7e00au}, // 0x0010b7b8 Gene in Menu Speed
            {0x16825e8u, 0x52a7f008u, 0x52a7e008u}, // 0x002fc9a8 StepObj_advanceFrame (+0x234 ESP effect frame step)
            {0x1340278u, 0x52a7f008u, 0x52a7e008u}, // 0x002fcac8 EspAnim_step (+0x250 ESP UV/tex anim step)
            {0x133f178u, 0x52a7f008u, 0x52a7e008u}, // 0x002fcf88 EspAnim2_stepLoop (+0x240 ESP loop anim step)
        };
        int applied = 0;
        int err = 0;
        for (const SpeedPatch &p : kPatches)
        {
            const uint32_t expect = enable ? p.word30 : p.word60;
            const uint32_t repl = enable ? p.word60 : p.word30;
            if (PatchInstVerified(base, p.offset, expect, repl, &err))
                ++applied;
        }
        g_sixtyFpsSpeedPatchesApplied.store(
            enable ? applied : (applied == kSixtyFpsSpeedPatchCount ? 0 : -applied),
            std::memory_order_release);
        return applied;
    }

    int PatchLibGodHandHotpaths(uintptr_t base, int *outErrno)
    {
        struct HotpathInstPatch
        {
            uintptr_t offset;
            uint32_t expected;
            uint32_t replacement;
        };
        static constexpr HotpathInstPatch kPatches[kVu1HotpathPatchTotal] = {
            // VU1InterpreterAccess::runFused: skip vu1SeqNoteCall, captureVu1Program, traceVu1Run, train-open/close steady_clock::now & seq boundary
            {0x4feb030u, 0x94000460u, 0xd503201fu},
            {0x4feb210u, 0x94000464u, 0xd503201fu},
            {0x4feb230u, 0x94000672u, 0xd503201fu},
            {0x4feb478u, 0x96d93b2au, 0xd2800000u},
            {0x4feb4e0u, 0x97fff42du, 0xd503201fu},
            // VU1InterpreterAccess::runLoopWith: skip entry/exit msr FPCR flushes & per-segment steady_clock::now
            {0x4ff1cc8u, 0x3700012au, 0x14000009u},
            {0x4ff222cu, 0x37000308u, 0x14000018u},
            {0x4ff22acu, 0x96d91f9du, 0xd2800000u},
            // ps2x::asyncvif VUThread loop: keep FPCR permanently in FZ=1, RMode=3 (0x01c00000) without per-item flushes
            {0x4f84d88u, 0x529fe7eau, 0xd53b4409u},
            {0x4f84d8cu, 0xd53b4409u, 0x52a0380au},
            {0x4f84d90u, 0x8a49414au, 0x0a0a012bu},
            {0x4f84d94u, 0x530d390bu, 0x6b0a017fu},
            {0x4f84d98u, 0x3400014bu, 0x54000260u},
            {0x4f84d9cu, 0x7100057fu, 0xaa0a0129u},
            {0x4f84da0u, 0x540000a0u, 0xd51b4409u},
            {0x4f84da4u, 0x7100097fu, 0x14000010u},
            // PS2Runtime::syncCoreSubsystems MSCAL/MSCNT callback ($_3): skip 4x steady_clock::now() & per-segment atomic counters
            {0x4fc8748u, 0x96d9c676u, 0xd2800000u},
            {0x4fc87a4u, 0x96d9c65fu, 0xd2800000u},
            {0x4fc87e0u, 0x96d9c650u, 0xd2800000u},
            {0x4fc8810u, 0x96d9c644u, 0x1400003eu},
            // PS2Runtime::syncCoreSubsystems MSCNT resume callback ($_8): skip 6x steady_clock::now() & per-segment atomic counters
            {0x4fc8dd0u, 0x96d9c4d4u, 0xd2800000u},
            {0x4fc8e30u, 0x96d9c4bcu, 0xd2800000u},
            {0x4fc8e68u, 0x96d9c4aeu, 0xd2800000u},
            {0x4fc8e98u, 0x96d9c4a2u, 0x1400003eu},
            // PS2Runtime::Load8..Store128: skip ldadd8_relax, __emutls_get_address, and 2x steady_clock::now() profiling
            {0x4fbffd8u, 0x941ab822u, 0x52800037u}, // Load8: mov w23, #1
            {0x4fbffdcu, 0xb0003d00u, 0x1400000cu}, // Load8: b 0x4fc000c
            {0x4fc00d4u, 0x941ab7e3u, 0x52800037u}, // Load16: mov w23, #1
            {0x4fc00d8u, 0x90003d00u, 0x1400000cu}, // Load16: b 0x4fc0108
            {0x4fc01d0u, 0x941ab7a4u, 0x52800037u}, // Load32: mov w23, #1
            {0x4fc01d4u, 0x90003d00u, 0x1400000cu}, // Load32: b 0x4fc0204
            {0x4fc02ccu, 0x941ab765u, 0x52800037u}, // Load64: mov w23, #1
            {0x4fc02d0u, 0x90003d00u, 0x1400000cu}, // Load64: b 0x4fc0300
            {0x4fc03ccu, 0x941ab725u, 0x52800037u}, // Load128: mov w23, #1
            {0x4fc03d0u, 0x90003d00u, 0x1400000cu}, // Load128: b 0x4fc0400
            {0x4fc04ccu, 0x941ab6e5u, 0x52800038u}, // Store8: mov w24, #1
            {0x4fc04d0u, 0x90003d00u, 0x1400000cu}, // Store8: b 0x4fc0500
            {0x4fc05c0u, 0x941ab6a8u, 0x52800038u}, // Store16: mov w24, #1
            {0x4fc05c4u, 0x90003d00u, 0x1400000cu}, // Store16: b 0x4fc05f4
            {0x4fc06ccu, 0x941ab665u, 0x5280003au}, // Store32: mov w26, #1
            {0x4fc06d0u, 0x90003d00u, 0x1400000cu}, // Store32: b 0x4fc0700
            {0x4fc0858u, 0x941ab602u, 0x52800038u}, // Store64: mov w24, #1
            {0x4fc085cu, 0x90003d00u, 0x1400000cu}, // Store64: b 0x4fc088c
            {0x4fc0950u, 0x941ab5c4u, 0x52800037u}, // Store128: mov w23, #1
            {0x4fc0954u, 0x90003d00u, 0x1400000cu}, // Store128: b 0x4fc0984
            // PS2Runtime::lookupFunction: skip __emutls_get_address g_dispatchHistory ring buffer write
            {0x4fbb0c4u, 0x96da016fu, 0x1400000au},
            // PS2Runtime::dispatchGuestBranch: skip __emutls_get_address g_dispatchHistory & recordBranchSample/steady_clock::now
            {0x4fbc8c0u, 0x90003d20u, 0x1400002bu},
            {0x4fbca08u, 0x90003d20u, 0x14000008u},
            // PS2Runtime::dispatchGuestBranch: use static g_guestJumpSerial slot directly without 2x __emutls_get_address
            {0x4fbc6fcu, 0x96d9fbe1u, 0xd503201fu},
            {0x4fbc97cu, 0x96d9fb41u, 0xd503201fu},
            // EeScheduler::checkpointDue: skip pthread_self() + unordered_map lookup + g_eeProfPcLast sampling
            {0x50040b0u, 0x96d8e048u, 0x14000035u},
            // ps2x::asyncvif::submitGif: raise immediate flush threshold from 32 KB (0x8000) to 128 KB (0x20000)
            {0x4f80aa0u, 0xf140211fu, 0xf140811fu},
            // ps2x::iop::IopSubsystem::Impl::join: skip steady_clock::now() x2 + double stats CAS, replace sched_yield with yield
            {0x55acfdcu, 0x96c23451u, 0xd503201fu},
            {0x55acff0u, 0x96c23ee0u, 0xd503203fu},
            {0x55acff8u, 0x96c2344au, 0x1400001au},
            // ps2x::iop::IopSubsystem::Impl::workerLoop: replace sched_yield with yield before condvar wait
            {0x55af908u, 0x96c2349au, 0xd503203fu},
        };
        int applied = 0;
        for (const HotpathInstPatch &p : kPatches)
        {
            if (PatchInstVerified(base, p.offset, p.expected, p.replacement, outErrno))
                ++applied;
        }
        // On Waydroid / SMT laptop hosts, shorten IOPThread's workerLoop spin timeout from 2.0 ms
        // (0x001e8480 ns) to 33.9 us (0x00008480 ns) by NOPing `movk w24, #0x1e, lsl #16` at 0x55af8b8.
        // Without this, IOPThread busy-spins 100% of a core forever (~3-4W TDP wasted on laptop power).
        const long numCpus = sysconf(_SC_NPROCESSORS_CONF);
        const bool shortenIopSpin =
#ifdef PATHB_WAYDROID
            true;
#else
            (numCpus >= 4 && GetSocCpuTiers(numCpus).hasSmt);
#endif
        if (shortenIopSpin)
        {
            const bool ok1 = PatchInstVerified(base, 0x55af8b8u, 0x72a003d8u, 0xd503201fu, outErrno);
            const bool ok2 = PatchInstVerified(base, 0x55af90cu, 0x710fff7fu, 0x71007f7fu, outErrno);
            std::fprintf(stderr, "[pcsx2-gs] iop-spin-trim: timeout=%s inner=%s (2.0ms/1024 -> 34us/32)\n",
                         ok1 ? "ok" : "skip", ok2 ? "ok" : "skip");
        }
        return applied;
    }

    using GuestCompiledFn = void (*)(uint8_t *, void *, void *);
    using CheckpointDueFn = bool (*)(void *, uint32_t);
    using DispatchGuestBranchFn = bool (*)(void *, uint8_t *, void *, uint32_t, uint32_t, uint32_t, uint32_t, const char *);

    CheckpointDueFn g_checkpointDueFn = nullptr;
    DispatchGuestBranchFn g_origDispatchFallbackFn = nullptr;
    uint32_t g_fastDispatchTableBase = 0;
    uint32_t g_fastDispatchTableEnd = 0;
    uint32_t g_fastDispatchTableCount = 0;
    GuestCompiledFn *g_fastDispatchTable = nullptr;
    GuestCompiledFn *volatile *g_fastDispatchPages = nullptr;
    uint64_t *g_jumpSerialPtr = nullptr;
    uint64_t *g_eeDeferredPtr = nullptr;
    uint64_t *g_eeDeferBudgetPtr = nullptr;

    bool FastDispatchGuestBranch(void *self, uint8_t *rdram, void *ctx, uint32_t targetPc,
                                 uint32_t sourcePc, uint32_t fallthroughPc, uint32_t kind, const char *debugName)
    {
        uint32_t *ctxPc = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(ctx) + 0x200);
        *ctxPc = targetPc;

        uint8_t *selfBytes = static_cast<uint8_t *>(self);
        void *sched = *reinterpret_cast<void *const *>(selfBytes + 0x7fa00);
        if (__builtin_expect(sched != nullptr, 1))
        {
            const uint8_t *sb = static_cast<const uint8_t *>(sched);
            const uint64_t nextDef = *g_eeDeferredPtr + 8u;
            if (__builtin_expect((sb[0x197b] | sb[0x197a]) == 0u && nextDef < *g_eeDeferBudgetPtr, 1))
            {
                *g_eeDeferredPtr = nextDef;
            }
            else if (g_checkpointDueFn(sched, 8u))
            {
                return false;
            }
        }

        GuestCompiledFn fn = nullptr;
        if (__builtin_expect((targetPc & 0xfe000003u) == 0u, 1))
        {
            GuestCompiledFn *page = __atomic_load_n(&g_fastDispatchPages[targetPc >> 16u], __ATOMIC_RELAXED);
            if (__builtin_expect(page != nullptr, 0))
                fn = page[(targetPc >> 2u) & 0x3fffu];
            if (__builtin_expect(!fn, 1))
            {
                const uint32_t idx = (targetPc - g_fastDispatchTableBase) >> 2u;
                if (__builtin_expect(idx < g_fastDispatchTableCount, 1))
                    fn = g_fastDispatchTable[idx];
            }
        }
        else if ((targetPc & 3u) == 0u && targetPc >= g_fastDispatchTableBase && targetPc < g_fastDispatchTableEnd)
        {
            const uint32_t idx = (targetPc - g_fastDispatchTableBase) >> 2u;
            if (idx < g_fastDispatchTableCount)
                fn = g_fastDispatchTable[idx];
        }
        if (__builtin_expect(!fn, 0))
        {
            if (g_jumpSerialPtr)
                ++(*g_jumpSerialPtr);
            return g_origDispatchFallbackFn(self, rdram, ctx, targetPc, sourcePc, fallthroughPc, kind, debugName);
        }

        const uint64_t serialBefore = ++(*g_jumpSerialPtr);
        if (__builtin_expect((kind & ~2u) != 1u, 0))
            return false;

        fn(rdram, ctx, self);

        if (__builtin_expect(sched != nullptr, 1))
        {
            const uint8_t *sb = static_cast<const uint8_t *>(sched);
            if (__builtin_expect((sb[0x1953] | sb[0x193d]) != 0u, 0))
                return false;
        }
        if (__builtin_expect((selfBytes[0x7fb79] & 1u) != 0u, 0))
            return false;

        const uint32_t pcAfter = *ctxPc;
        if (__builtin_expect(pcAfter == 0u, 0))
            return false;

        if (__builtin_expect(pcAfter == targetPc && *g_jumpSerialPtr == serialBefore, 1))
        {
            *ctxPc = fallthroughPc;
            return true;
        }
        return (pcAfter == fallthroughPc);
    }

    bool EncodeArm64DirectBranch(uintptr_t fromAddr, uintptr_t toAddr, uint32_t *outInst)
    {
        if (!outInst || (fromAddr & 3u) != 0 || (toAddr & 3u) != 0)
            return false;
        const intptr_t delta = static_cast<intptr_t>(toAddr) - static_cast<intptr_t>(fromAddr);
        if (delta < -0x08000000L || delta > 0x07fffffcL)
            return false;
        *outInst = 0x14000000u | (static_cast<uint32_t>(delta >> 2) & 0x03ffffffu);
        return true;
    }

    void *AllocNearCodePage(uintptr_t anchorAddr, uintptr_t segMin, uintptr_t segMax, size_t pageSize)
    {
        auto tryHint = [&](uintptr_t hint) -> void * {
            hint &= ~(static_cast<uintptr_t>(pageSize) - 1u);
            if (hint < pageSize)
                return nullptr;
            void *p = mmap(reinterpret_cast<void *>(hint), pageSize, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED)
                return nullptr;
            const intptr_t delta = static_cast<intptr_t>(reinterpret_cast<uintptr_t>(p)) -
                                   static_cast<intptr_t>(anchorAddr);
            if (delta >= -0x07f00000L && delta <= 0x07f00000L)
                return p;
            munmap(p, pageSize);
            return nullptr;
        };
        const uintptr_t alignedMin = segMin & ~(static_cast<uintptr_t>(pageSize) - 1u);
        const uintptr_t alignedMax = (segMax + pageSize - 1u) & ~(static_cast<uintptr_t>(pageSize) - 1u);
        for (uintptr_t off = 0x10000u; off <= 0x2000000u; off += 0x10000u)
        {
            if (alignedMin > off)
            {
                if (void *p = tryHint(alignedMin - off))
                    return p;
            }
            if (void *p = tryHint(alignedMax + off))
                return p;
        }
        return nullptr;
    }

    void InstallFastDispatchHook(uintptr_t base, uintptr_t segMin, uintptr_t segMax)
    {
        if (base == 0)
            return;
        const char *noEnv = std::getenv("PS2X_NO_FAST_DISPATCH");
        if (noEnv && *noEnv == '1')
        {
            std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus), "disabled via env");
            return;
        }

        constexpr uintptr_t kOffDispatch = 0x4fbc5c8u;
        constexpr uintptr_t kOffDispatchPlt = 0x06355c0u;
        constexpr uintptr_t kOffEeCheckpointDue = 0x4fc0c30u;
        constexpr uintptr_t kOffEeCheckpointDuePlt = 0x06357e0u;
        constexpr uintptr_t kOffCheckpointDue = 0x5003f8cu;
        constexpr uintptr_t kOffTableBase = 0x05e8a2cu;
        constexpr uintptr_t kOffTableEnd = 0x05e8a30u;
        constexpr uintptr_t kOffTableCount = 0x05e8a34u;
        constexpr uintptr_t kOffTable = 0x5778230u;
        constexpr uintptr_t kOffModulePages = 0x60985d0u;
        constexpr uintptr_t kOffJumpSerial = 0x57608f8u;
        constexpr uintptr_t kOffEeDeferred = 0x62ca298u;
        constexpr uintptr_t kOffEeDeferBudget = 0x62ca2a0u;

        static bool s_installed = false;
        if (s_installed)
            return;

        uint32_t *entry = reinterpret_cast<uint32_t *>(base + kOffDispatch);
        if (entry[0] == 0x58000050u && entry[1] == 0xd61f0200u)
            return; // already installed

        static constexpr uint32_t kExpectedPrologue[4] = {
            0xd101c3ffu, // sub sp, sp, #0x70
            0xa9017bfdu, // stp x29, x30, [sp, #0x10]
            0xa9026ffcu, // stp x28, x27, [sp, #0x20]
            0xa90367fau, // stp x26, x25, [sp, #0x30]
        };
        for (size_t i = 0; i < 4; ++i)
        {
            if (entry[i] != kExpectedPrologue[i])
            {
                std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus), "prologue mismatch at +%zu (0x%08x)", i, entry[i]);
                return;
            }
        }

        const long pageSizeLong = sysconf(_SC_PAGESIZE);
        const size_t pageSize = pageSizeLong > 0 ? static_cast<size_t>(pageSizeLong) : 4096u;
        void *tramp = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (tramp == MAP_FAILED)
        {
            std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus), "mmap failed errno=%d", errno);
            return;
        }

        uint32_t *code = static_cast<uint32_t *>(tramp);
        for (size_t i = 0; i < 4; ++i)
            code[i] = kExpectedPrologue[i];
        const uint64_t resumeAddr = static_cast<uint64_t>(base + kOffDispatch + 16u);
        code[4] = 0x58000050u; // ldr x16, #8
        code[5] = 0xd61f0200u; // br x16
        code[6] = static_cast<uint32_t>(resumeAddr);
        code[7] = static_cast<uint32_t>(resumeAddr >> 32u);
        __builtin___clear_cache(reinterpret_cast<char *>(code), reinterpret_cast<char *>(code + 8));

        if (mprotect(tramp, pageSize, PROT_READ | PROT_EXEC) != 0)
        {
            const int err = errno;
            munmap(tramp, pageSize);
            std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus), "tramp mprotect(RX) errno=%d", err);
            return;
        }

        g_origDispatchFallbackFn = reinterpret_cast<DispatchGuestBranchFn>(tramp);
        g_checkpointDueFn = reinterpret_cast<CheckpointDueFn>(base + kOffCheckpointDue);
        g_fastDispatchTableBase = *reinterpret_cast<const uint32_t *>(base + kOffTableBase);
        g_fastDispatchTableEnd = *reinterpret_cast<const uint32_t *>(base + kOffTableEnd);
        g_fastDispatchTableCount = *reinterpret_cast<const uint32_t *>(base + kOffTableCount);
        g_fastDispatchTable = reinterpret_cast<GuestCompiledFn *>(base + kOffTable);
        g_fastDispatchPages = reinterpret_cast<GuestCompiledFn *volatile *>(base + kOffModulePages);
        g_jumpSerialPtr = reinterpret_cast<uint64_t *>(base + kOffJumpSerial);
        g_eeDeferredPtr = reinterpret_cast<uint64_t *>(base + kOffEeDeferred);
        g_eeDeferBudgetPtr = reinterpret_cast<uint64_t *>(base + kOffEeDeferBudget);
        pcsx2gs::StickmanModSetEeCheckpointPtrs(g_eeDeferredPtr, g_eeDeferBudgetPtr);
        pcsx2gs::SixtyFpsAuditInstallTableHooks(g_fastDispatchTable, g_fastDispatchTableBase, g_fastDispatchTableEnd, g_fastDispatchTableCount);
        const int charModHooks = pcsx2gs::StickmanModInstallTableHooks(
            g_fastDispatchTable, g_fastDispatchTableBase, g_fastDispatchTableEnd, g_fastDispatchTableCount);
        std::fprintf(stderr, "[pcsx2-gs] char-mod native hooks installed: %d\n", charModHooks);

        const uint64_t targetAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&FastDispatchGuestBranch));
        const uint32_t hookWords[4] = {
            0x58000050u,
            0xd61f0200u,
            static_cast<uint32_t>(targetAddr),
            static_cast<uint32_t>(targetAddr >> 32u),
        };
        int hookErr = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            if (!PatchInstVerified(base, kOffDispatch + i * 4u, kExpectedPrologue[i], hookWords[i], &hookErr))
            {
                std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus), "patch word %zu failed errno=%d", i, hookErr);
                return;
            }
        }
        s_installed = true;

        // 1) Install our .eh_frame-backed in-place FastDispatch body into the disabled
        //    recordBranchSample (0x4fbcbf8..0x4fbccc0) slot inside libgodhand.so, preserving its
        //    exact 4-inst prologue (0x4fbcbf8..0x4fbcc04) and 4-inst epilogue (0x4fbccb0..0x4fbccbc)
        //    so EeDispatcherTransfer C++ exceptions unwind cleanly through libgodhand.so's own FDE!
        //    Pair it with a pure leaf stubPage (no stack frame) reachable via direct B from both
        //    dispatchGuestBranch@plt (0x6355c0) and eeCheckpointDue@plt (0x6357e0).
        constexpr uintptr_t kOffFdeSlot = 0x4fbcbf8u;
        constexpr uintptr_t kOffFdeBody = 0x4fbcc08u;
        constexpr uintptr_t kOffFdeEpilogue = 0x4fbccb0u;
        bool fdeFastDispatchActive = false;
        bool directGotActive = false;
        bool ckptStubActive = false;

        const uintptr_t pltAddr = base + kOffDispatchPlt;
        const uintptr_t ckptPltAddr = base + kOffEeCheckpointDuePlt;
        const uint32_t pltW0 = *reinterpret_cast<const uint32_t *>(pltAddr);
        const uint32_t pltW1 = *reinterpret_cast<const uint32_t *>(pltAddr + 4u);
        const uint32_t pltW3 = *reinterpret_cast<const uint32_t *>(pltAddr + 12u);
        const uint32_t ckptW0 = *reinterpret_cast<const uint32_t *>(ckptPltAddr);
        const uint32_t ckptW3 = *reinterpret_cast<const uint32_t *>(ckptPltAddr + 12u);

        const bool fdeSlotValid =
            (*reinterpret_cast<const uint32_t *>(base + kOffFdeSlot) == 0xa9bd7bfdu) &&
            (*reinterpret_cast<const uint32_t *>(base + kOffFdeBody) == 0x53027c08u) &&
            (*reinterpret_cast<const uint32_t *>(base + kOffFdeEpilogue) == 0xa9424ff4u);

        if (void *stubPage = AllocNearCodePage(pltAddr, segMin, segMax, pageSize))
        {
            static constexpr uint32_t kLeafStubWords[54] = {
                0x121e78c8u, 0x7100051fu, 0x540004c1u, 0x7207207fu,
                0x54000481u, 0x58000629u, 0x53107c6au, 0xf86a5929u,
                0xb4000089u, 0x53023c6au, 0xf86a5928u, 0xb5000148u,
                0x1800070au, 0x4b0a006au, 0x180006ebu, 0x53027d4au,
                0x6b0b015fu, 0x540002e2u, 0x580004c9u, 0xf86a5928u,
                0xb4000288u, 0x9141fc0cu, 0xf945018cu, 0xb40001ccu,
                0x9140058du, 0x3965edaeu, 0x3965e9afu, 0x2a0f01ceu,
                0x3500018eu, 0x580003adu, 0x580003ceu, 0xf94001afu,
                0xf94001ceu, 0x910021efu, 0xeb0e01ffu, 0x540000a2u,
                0xf90001afu, 0xb9020043u, 0x58000309u, 0xd503201fu, // word 39 (0x9c): B (base + kOffFdeSlot)
                0x58000310u, 0xd61f0200u, 0x58000208u, 0x58000229u, // word 42 (0xa8): leaf_ckpt
                0xf940010au, 0xf940012bu, 0x8b21414au, 0xeb0b015fu,
                0x54000082u, 0xf900010au, 0x52800000u, 0xd65f03c0u,
                0x580001d0u, 0xd61f0200u,
            };
            static constexpr uint32_t kFdeBodyWords[40] = {
                0xaa0003f3u, 0xaa0203f4u, 0xb3607ca3u, 0xaa0303f5u,
                0xf940012au, 0x9100054au, 0xf900012au, 0xf9000feau,
                0xaa0103e0u, 0xaa0203e1u, 0xaa1303e2u, 0xd63f0100u,
                0x9141fe68u, 0xf9450109u, 0xb40000c9u, 0x9140052au,
                0x39654d4bu, 0x3964f54cu, 0x2a0c016bu, 0x3500026bu,
                0x396de509u, 0x37000229u, 0xb9420288u, 0x340001e8u,
                0xd360feabu, 0x6b15011fu, 0x54000121u, 0x90003d29u,
                0xf9447d29u, 0xf9400feau, 0xeb0a013fu, 0x54000081u,
                0xb902028bu, 0x52800020u, 0x14000008u, 0x6b0b011fu,
                0x1a9f17e0u, 0x14000005u, 0x52800000u, 0x14000003u,
            };
            uint32_t *stub = static_cast<uint32_t *>(stubPage);
            std::memcpy(stub, kLeafStubWords, sizeof(kLeafStubWords));
            const uint64_t lits[7] = {
                static_cast<uint64_t>(base + kOffModulePages),
                static_cast<uint64_t>(base + kOffTable),
                static_cast<uint64_t>(base + kOffEeDeferred),
                static_cast<uint64_t>(base + kOffEeDeferBudget),
                static_cast<uint64_t>(base + kOffJumpSerial),
                targetAddr,
                static_cast<uint64_t>(base + kOffEeCheckpointDue),
            };
            for (size_t i = 0; i < 7; ++i)
            {
                stub[54 + i * 2] = static_cast<uint32_t>(lits[i]);
                stub[54 + i * 2 + 1] = static_cast<uint32_t>(lits[i] >> 32u);
            }
            stub[68] = g_fastDispatchTableBase;
            stub[69] = g_fastDispatchTableCount;

            uint32_t jumpToFdeInst = 0;
            uint32_t pltToStubInst = 0;
            uint32_t ckptToStubInst = 0;
            const bool canPatchFde =
                fdeSlotValid &&
                ((pltW0 & 0x9f00001fu) == 0x90000010u && pltW3 == 0xd61f0220u) &&
                EncodeArm64DirectBranch(reinterpret_cast<uintptr_t>(stubPage) + 0x9cu, base + kOffFdeSlot, &jumpToFdeInst) &&
                EncodeArm64DirectBranch(pltAddr, reinterpret_cast<uintptr_t>(stubPage), &pltToStubInst);
            if (canPatchFde)
            {
                stub[39] = jumpToFdeInst;
            }
            __builtin___clear_cache(reinterpret_cast<char *>(stub), reinterpret_cast<char *>(stub + 70));

            if (mprotect(stubPage, pageSize, PROT_READ | PROT_EXEC) == 0)
            {
                int pltErr = 0;
                if (canPatchFde)
                {
                    const uintptr_t fdeStartPage = (base + kOffFdeBody) & ~(static_cast<uintptr_t>(pageSize) - 1u);
                    const uintptr_t fdeEndPage = (base + kOffFdeBody + sizeof(kFdeBodyWords) - 1u) & ~(static_cast<uintptr_t>(pageSize) - 1u);
                    const size_t fdeSpan = (fdeEndPage - fdeStartPage) + pageSize;
                    if (mprotect(reinterpret_cast<void *>(fdeStartPage), fdeSpan, PROT_READ | PROT_WRITE | PROT_EXEC) == 0)
                    {
                        uint32_t *fdeDst = reinterpret_cast<uint32_t *>(base + kOffFdeBody);
                        std::memcpy(fdeDst, kFdeBodyWords, sizeof(kFdeBodyWords));
                        __builtin___clear_cache(reinterpret_cast<char *>(fdeDst), reinterpret_cast<char *>(fdeDst + 40));
                        if (PatchInstVerified(base, kOffDispatchPlt, pltW0, pltToStubInst, &pltErr))
                            fdeFastDispatchActive = true;
                    }
                }
                if ((ckptW0 & 0x9f00001fu) == 0x90000010u && ckptW3 == 0xd61f0220u &&
                    EncodeArm64DirectBranch(ckptPltAddr, reinterpret_cast<uintptr_t>(stubPage) + 0xa8u, &ckptToStubInst) &&
                    PatchInstVerified(base, kOffEeCheckpointDuePlt, ckptW0, ckptToStubInst, &pltErr))
                {
                    ckptStubActive = true;
                }
                if (!fdeFastDispatchActive && !ckptStubActive)
                    munmap(stubPage, pageSize);
            }
            else
            {
                munmap(stubPage, pageSize);
            }
        }

        // Fallback if FDE fast-dispatch couldn't be installed: still redirect GOT directly to C++.
        if (!fdeFastDispatchActive &&
            (pltW0 & 0x9f00001fu) == 0x90000010u && (pltW1 & 0xffc003ffu) == 0xf9400211u && pltW3 == 0xd61f0220u)
        {
            const uint32_t immlo = (pltW0 >> 29u) & 3u;
            const uint32_t immhi = (pltW0 >> 5u) & 0x7ffffu;
            int64_t imm21 = static_cast<int64_t>((immhi << 2u) | immlo);
            if (imm21 & (1LL << 20))
                imm21 -= (1LL << 21);
            const uintptr_t pageAddr = static_cast<uintptr_t>(
                static_cast<int64_t>(pltAddr & ~0xfffULL) + (imm21 << 12));
            const uintptr_t gotSlot = pageAddr + (static_cast<uintptr_t>((pltW1 >> 10u) & 0xfffu) << 3u);
            const uintptr_t pageStart = gotSlot & ~(static_cast<uintptr_t>(pageSize) - 1u);
            if (mprotect(reinterpret_cast<void *>(pageStart), pageSize, PROT_READ | PROT_WRITE) == 0)
            {
                __atomic_store_n(reinterpret_cast<uintptr_t *>(gotSlot),
                                 static_cast<uintptr_t>(targetAddr), __ATOMIC_RELEASE);
                directGotActive = true;
            }
        }
        std::snprintf(g_fastDispatchStatus, sizeof(g_fastDispatchStatus),
                      "active%s%s (slots=%u)",
                      fdeFastDispatchActive ? "+fde-direct" : (directGotActive ? "+got" : ""),
                      ckptStubActive ? "+ckpt" : "",
                      g_fastDispatchTableCount);
    }

    int DevirtualizeInternalPltStubs(uintptr_t base)
    {
        if (base == 0)
            return 0;
        const char *noEnv = std::getenv("PS2X_NO_PLT_DEVIRT");
        if (noEnv && *noEnv == '1')
            return 0;

        // Exact section bounds for libgodhand.so:
        // .plt     = [0x632eb0, 0x63cfd0)  (header 32B, then 16B stubs: adrp x16; ldr x17, [x16,#off]; add x16; br x17)
        // .plt.got = [0x63cfd0, 0x63fad0)  (16B stubs: adrp x16; ldr x17, [x16,#off]; br x17; brk #0x3e8)
        // .text    = [0x63fad0, 0x5672268)
        constexpr uintptr_t kPltEntriesBegin = 0x0632ed0u;
        constexpr uintptr_t kPltGotEnd = 0x063fad0u;
        constexpr uintptr_t kTextBegin = 0x063fad0u;
        constexpr uintptr_t kTextEnd = 0x5672268u;

        const uintptr_t textStart = base + kTextBegin;
        const uintptr_t textFinish = base + kTextEnd;
        const uintptr_t scanStart = base + kPltEntriesBegin;
        const uintptr_t scanEnd = base + kPltGotEnd;

        const long pageSizeLong = sysconf(_SC_PAGESIZE);
        const uintptr_t pageSize = pageSizeLong > 0 ? static_cast<uintptr_t>(pageSizeLong) : 4096u;
        const uintptr_t protStart = scanStart & ~(pageSize - 1u);
        const uintptr_t protEnd = (scanEnd + pageSize - 1u) & ~(pageSize - 1u);
        if (mprotect(reinterpret_cast<void *>(protStart), protEnd - protStart,
                     PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        {
            std::fprintf(stderr, "[pcsx2-gs] plt-devirt: mprotect(RWX) failed errno=%d\n", errno);
            return 0;
        }

        int patched = 0;
        for (uintptr_t stubAddr = scanStart; stubAddr + 16u <= scanEnd; stubAddr += 16u)
        {
            uint32_t *w = reinterpret_cast<uint32_t *>(stubAddr);
            const uint32_t w0 = w[0];
            const uint32_t w1 = w[1];
            const uint32_t w2 = w[2];
            const uint32_t w3 = w[3];
            // Must start with `adrp x16, #page` and `ldr x17, [x16, #imm12*8]`.
            if ((w0 & 0x9f00001fu) != 0x90000010u)
                continue;
            if ((w1 & 0xffc003ffu) != 0xf9400211u)
                continue;
            const bool isPlt = ((w2 & 0xffc003ffu) == 0x91000210u && w3 == 0xd61f0220u);
            const bool isPltGot = (w2 == 0xd61f0220u);
            if (!isPlt && !isPltGot)
                continue;

            // Decode ADRP signed 21-bit page immediate: immhi=[23:5], immlo=[30:29].
            const uint32_t immlo = (w0 >> 29u) & 3u;
            const uint32_t immhi = (w0 >> 5u) & 0x7ffffu;
            int64_t imm21 = static_cast<int64_t>((immhi << 2u) | immlo);
            if (imm21 & (1LL << 20))
                imm21 -= (1LL << 21);
            const uintptr_t pageAddr = static_cast<uintptr_t>(
                static_cast<int64_t>(stubAddr & ~0xfffULL) + (imm21 << 12));
            const uintptr_t immOff = static_cast<uintptr_t>((w1 >> 10u) & 0xfffu) << 3u;
            const uintptr_t gotAddr = pageAddr + immOff;
            const uintptr_t target = *reinterpret_cast<const uintptr_t *>(gotAddr);
            // Only devirtualize calls whose resolved GOT target stays inside libgodhand.so .text
            // (externally hooked symbols point into libpcsx2gs.so and remain untouched).
            if (target < textStart || target >= textFinish)
                continue;

            uint32_t branchInst = 0;
            if (!EncodeArm64DirectBranch(stubAddr, target, &branchInst))
                continue;
            __atomic_store_n(&w[0], branchInst, __ATOMIC_RELAXED);
            ++patched;
        }
        __builtin___clear_cache(reinterpret_cast<char *>(scanStart), reinterpret_cast<char *>(scanEnd));
        mprotect(reinterpret_cast<void *>(protStart), protEnd - protStart, PROT_READ | PROT_EXEC);
        g_pltDevirtCount.store(patched, std::memory_order_relaxed);
        std::fprintf(stderr, "[pcsx2-gs] plt-devirt: patched %d internal PLT/PLT.GOT stubs to direct B\n", patched);
        return patched;
    }

    uintptr_t ResolveDynPtr(uintptr_t base, uintptr_t segMin, uintptr_t segMax, uintptr_t val)
    {
        if (val >= segMin && val < segMax)
            return val;
        const uintptr_t adj = base + val;
        if (adj >= segMin && adj < segMax)
            return adj;
        return 0;
    }

    bool PatchGotEntry(uintptr_t slotAddr, uintptr_t newFn)
    {
        const long pageSizeLong = sysconf(_SC_PAGESIZE);
        const uintptr_t pageSize = pageSizeLong > 0 ? static_cast<uintptr_t>(pageSizeLong) : 4096u;
        const uintptr_t startPage = slotAddr & ~(pageSize - 1u);
        const uintptr_t endPage = (slotAddr + sizeof(uintptr_t) - 1u) & ~(pageSize - 1u);
        const size_t span = (endPage - startPage) + pageSize;
        if (mprotect(reinterpret_cast<void *>(startPage), span, PROT_READ | PROT_WRITE) != 0)
            return false;
        __atomic_store_n(reinterpret_cast<uintptr_t *>(slotAddr), newFn, __ATOMIC_RELEASE);
        return true;
    }

    struct HookSearchState
    {
        int patched = 0;
        int hotpathPatches = 0;
        int hotpathErrno = 0;
        bool foundLib = false;
    };

    void ScanRelocTable(const ElfW(Rela) *relas, size_t count, const ElfW(Sym) *symtab, const char *strtab,
                        uintptr_t base, uintptr_t segMin, uintptr_t segMax, HookSearchState *state)
    {
        if (!relas || !symtab || !strtab)
            return;
        for (size_t i = 0; i < count; ++i)
        {
            const ElfW(Xword) symIdx = ELF64_R_SYM(relas[i].r_info);
            const char *name = strtab + symtab[symIdx].st_name;
            const uintptr_t origAddr = symtab[symIdx].st_value ? (base + symtab[symIdx].st_value) : 0;
            const uintptr_t slotAddr = ResolveDynPtr(base, segMin, segMax, static_cast<uintptr_t>(relas[i].r_offset));
            if (slotAddr == 0)
                continue;

            if (std::strcmp(name, "_ZN15GSSharedPresent6ActiveEv") == 0)
            {
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeSharedPresentActive)))
                    ++state->patched;
            }
            else if (std::strcmp(name, "_ZN15GSSharedPresent7AcquireERNS_5FrameE") == 0)
            {
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeSharedPresentAcquire)))
                    ++state->patched;
            }
            else if (std::strcmp(name, "_ZN4ps2x3iop6detail7IopSpu27mixCoreEjRKNSt6__ndk15arrayIiLm2EEE") == 0)
            {
                if (!g_origSpu2MixCore && origAddr != 0)
                    g_origSpu2MixCore = reinterpret_cast<PfnSpu2MixCore>(origAddr);
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeSpu2MixCore)))
                    g_spu2MixHooked.store(true, std::memory_order_release);
            }
            else if (std::strcmp(name, "_ZN14ps2_host_input12setVibrationEjjhh") == 0)
            {
                if (!g_origSetVibration && origAddr != 0)
                    g_origSetVibration = reinterpret_cast<PfnSetVibration>(origAddr);
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeSetVibration)))
                    g_vibHooked.store(true, std::memory_order_release);
            }
            else if (std::strcmp(name, "_Z38PromptOwner_offerActionPrompt_0x2db8b8PhP12R5900ContextP10PS2Runtime") == 0)
            {
                if (!g_origOfferActionPrompt && origAddr != 0)
                    g_origOfferActionPrompt = reinterpret_cast<PfnPromptFunc>(origAddr);
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeOfferActionPrompt)))
                    g_promptHooked.store(true, std::memory_order_release);
            }
            else if (std::strcmp(name, "_Z32cEm00_stepSetGrabPrompt_0x2478d8PhP12R5900ContextP10PS2Runtime") == 0)
            {
                if (!g_origStepSetGrabPrompt && origAddr != 0)
                    g_origStepSetGrabPrompt = reinterpret_cast<PfnPromptFunc>(origAddr);
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgeStepSetGrabPrompt)))
                    g_promptHooked.store(true, std::memory_order_release);
            }
            else if (std::strcmp(name, "_ZN4ps2x5pnach15applyContinuousEPh") == 0)
            {
                if (!g_origPnachApplyContinuous && origAddr != 0)
                    g_origPnachApplyContinuous = reinterpret_cast<PfnPnachApplyContinuous>(origAddr);
                if (PatchGotEntry(slotAddr, reinterpret_cast<uintptr_t>(&BridgePnachApplyContinuous)))
                    g_pnachHooked.store(true, std::memory_order_release);
            }
        }
    }

    int PhdrHookCallback(struct dl_phdr_info *info, size_t, void *data)
    {
        if (!info || !info->dlpi_name || !info->dlpi_phdr)
            return 0;
        const char *match = std::strstr(info->dlpi_name, "libgodhand.so");
        if (!match)
            return 0;

        HookSearchState *state = static_cast<HookSearchState *>(data);
        state->foundLib = true;

        uintptr_t segMin = UINTPTR_MAX;
        uintptr_t segMax = 0;
        const ElfW(Dyn) *dyn = nullptr;
        for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
        {
            const ElfW(Phdr) &ph = info->dlpi_phdr[i];
            if (ph.p_type == PT_LOAD)
            {
                const uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
                const uintptr_t hi = lo + ph.p_memsz;
                segMin = std::min(segMin, lo);
                segMax = std::max(segMax, hi);
            }
            else if (ph.p_type == PT_DYNAMIC)
            {
                dyn = reinterpret_cast<const ElfW(Dyn) *>(info->dlpi_addr + ph.p_vaddr);
            }
        }
        if (!dyn || segMin >= segMax)
            return 1;

        uintptr_t jmprelRaw = 0;
        size_t pltrelsz = 0;
        ElfW(Sxword) pltrelType = 0;
        uintptr_t relaRaw = 0;
        size_t relasz = 0;
        uintptr_t symtabRaw = 0;
        uintptr_t strtabRaw = 0;
        for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; ++d)
        {
            switch (d->d_tag)
            {
            case DT_JMPREL:
                jmprelRaw = d->d_un.d_ptr;
                break;
            case DT_PLTRELSZ:
                pltrelsz = static_cast<size_t>(d->d_un.d_val);
                break;
            case DT_PLTREL:
                pltrelType = static_cast<ElfW(Sxword)>(d->d_un.d_val);
                break;
            case DT_RELA:
                relaRaw = d->d_un.d_ptr;
                break;
            case DT_RELASZ:
                relasz = static_cast<size_t>(d->d_un.d_val);
                break;
            case DT_SYMTAB:
                symtabRaw = d->d_un.d_ptr;
                break;
            case DT_STRTAB:
                strtabRaw = d->d_un.d_ptr;
                break;
            }
        }

        if (void *ghHandle = dlopen(info->dlpi_name, RTLD_NOLOAD | RTLD_LAZY))
        {
            g_origSpu2RunVoice = reinterpret_cast<PfnSpu2RunVoice>(
                dlsym(ghHandle, "_ZN4ps2x3iop6detail7IopSpu28runVoiceEjj"));
            g_origSpu2AdmaSample = reinterpret_cast<PfnSpu2AdmaSample>(
                dlsym(ghHandle, "_ZN4ps2x3iop6detail7IopSpu210admaSampleEj"));
            g_origSpu2ReverbFrame = reinterpret_cast<PfnSpu2ReverbFrame>(
                dlsym(ghHandle, "_ZN4ps2x3iop6detail7IopSpu211reverbFrameEjRKNSt6__ndk15arrayIiLm2EEE"));
            g_fnRequestQuickSave = reinterpret_cast<PfnVoid>(
                dlsym(ghHandle, "_ZN4ps2x9savestate16requestQuickSaveEv"));
            g_fnRequestQuickLoad = reinterpret_cast<PfnVoid>(
                dlsym(ghHandle, "_ZN4ps2x9savestate16requestQuickLoadEv"));
            auto fnLoadCount = reinterpret_cast<pcsx2gs::PfnSaveStateLoadCount>(
                dlsym(ghHandle, "_ZN4ps2x9savestate9loadCountEv"));
            if (fnLoadCount)
                pcsx2gs::StickmanModSetSaveStateLoadCountFn(fnLoadCount);
            dlclose(ghHandle);
        }

        const auto *symtab = reinterpret_cast<const ElfW(Sym) *>(ResolveDynPtr(info->dlpi_addr, segMin, segMax, symtabRaw));
        const char *strtab = reinterpret_cast<const char *>(ResolveDynPtr(info->dlpi_addr, segMin, segMax, strtabRaw));
        if (pltrelType == DT_RELA && jmprelRaw && pltrelsz)
        {
            const auto *relas = reinterpret_cast<const ElfW(Rela) *>(ResolveDynPtr(info->dlpi_addr, segMin, segMax, jmprelRaw));
            ScanRelocTable(relas, pltrelsz / sizeof(ElfW(Rela)), symtab, strtab, info->dlpi_addr, segMin, segMax, state);
        }
        if (relaRaw && relasz)
        {
            const auto *relas = reinterpret_cast<const ElfW(Rela) *>(ResolveDynPtr(info->dlpi_addr, segMin, segMax, relaRaw));
            ScanRelocTable(relas, relasz / sizeof(ElfW(Rela)), symtab, strtab, info->dlpi_addr, segMin, segMax, state);
        }

        g_profLibBase.store(info->dlpi_addr, std::memory_order_release);
        g_profLibEnd.store(segMax, std::memory_order_release);
        state->hotpathPatches = PatchLibGodHandHotpaths(info->dlpi_addr, &state->hotpathErrno);
        InstallFastDispatchHook(info->dlpi_addr, segMin, segMax);
        DevirtualizeInternalPltStubs(info->dlpi_addr);
        if (g_sixtyFpsEnabled.load(std::memory_order_acquire))
        {
            const int sp = ApplySixtyFpsSpeedPatches(true);
            std::fprintf(stderr, "[pcsx2-gs] 60fps boot speed patches: %d/%d (audit_hooks=%d)\n",
                         sp, kSixtyFpsSpeedPatchCount, pcsx2gs::SixtyFpsAuditHookCount());
            pcsx2gs::SixtyFpsAuditNotifyModeChange(true, sp, g_pnachHooked.load(std::memory_order_relaxed));
        }
        return 1;
    }

    void EnsureSharedPresentHooks()
    {
        static std::mutex hookMutex;
        static bool finalized = false;
        std::lock_guard<std::mutex> lock(hookMutex);
        if (finalized)
            return;

        const char *disableEnvA = std::getenv("PCSX2GS_NO_SHARED_PRESENT");
        const char *disableEnvB = std::getenv("PS2X_GS_NO_SHARED_PRESENT");
        if ((disableEnvA && *disableEnvA == '1') || (disableEnvB && *disableEnvB == '1'))
        {
            g_sharedPresentActive.store(false, std::memory_order_release);
            std::snprintf(g_sharedHookStatus, sizeof(g_sharedHookStatus), "disabled via env");
            finalized = true;
            return;
        }

        HookSearchState state;
        dl_iterate_phdr(PhdrHookCallback, &state);
        if (state.foundLib)
        {
            g_vu1HotpathPatchesApplied.store(state.hotpathPatches, std::memory_order_relaxed);
            g_vu1HotpathPatchErrno.store(state.hotpathErrno, std::memory_order_relaxed);
        }
        if (state.patched >= 2)
        {
            g_sharedPresentActive.store(true, std::memory_order_release);
            std::snprintf(g_sharedHookStatus, sizeof(g_sharedHookStatus), "patched %d GOT slots in libgodhand.so", state.patched);
            finalized = true;
        }
        else if (!state.foundLib)
        {
            std::snprintf(g_sharedHookStatus, sizeof(g_sharedHookStatus), "libgodhand.so not yet mapped");
        }
        else
        {
            g_sharedPresentActive.store(false, std::memory_order_release);
            std::snprintf(g_sharedHookStatus, sizeof(g_sharedHookStatus), "only %d/2 symbols patched in libgodhand.so", state.patched);
            finalized = true;
        }
    }

    __attribute__((constructor)) void Pcsx2GsEarlyInit()
    {
        ApplyEnvOverrides();
        EnsureSharedPresentHooks();
    }

    void PipeThreadMain()
    {
        pthread_setname_np(pthread_self(), "PCSX2GSThread");
        ApplyTensorG3ThreadAffinity();
        int64_t activeWorkNs = 0;

        for (;;)
        {
            PipeItem item;
            {
                std::unique_lock<std::mutex> lock(g_pipeMutex);
                if (!g_pipeStop && g_pipeQueue.empty() && g_open.load(std::memory_order_relaxed))
                {
                    lock.unlock();
                    if (GSDeviceVK *device = GSDeviceVK::GetInstance())
                        device->ScanForCommandBufferCompletion();
                    lock.lock();
                }
                g_pipeCv.wait(lock, [] { return g_pipeStop || !g_pipeQueue.empty(); });
                if (g_pipeQueue.empty())
                    return; // stop requested and the queue is drained
                item = std::move(g_pipeQueue.front());
                g_pipeQueue.pop_front();
            }

            const PipeItem::Kind kind = item.kind;
            PipeFence *fence = item.fence;
            const bool trackWork = (kind == PipeItem::Kind::Gif || kind == PipeItem::Kind::Vsync ||
                                    kind == PipeItem::Kind::ReadFifo);
            const auto workT0 = trackWork ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};

            switch (kind)
            {
            case PipeItem::Kind::Open:
                if (item.intResult)
                    *item.intResult = OpenDirect(item.openParams);
                break;
            case PipeItem::Kind::Close:
                CloseDirect();
                break;
            case PipeItem::Kind::Gif:
                GifDirect(item.buf.data(), item.u1);
                if (item.buf.capacity() <= (4u << 20))
                {
                    std::lock_guard<std::mutex> lock(g_pipeMutex);
                    if (g_gifBufferPool.size() < 64u)
                        g_gifBufferPool.push_back(std::move(item.buf));
                }
                break;
            case PipeItem::Kind::Vsync:
                VsyncDirect(&item.regs);
                break;
            case PipeItem::Kind::Reset:
                ResetDirect();
                break;
            case PipeItem::Kind::ReadFifo:
                ReadFifoDirect(static_cast<uint8_t *>(item.ptr), item.u1);
                break;
            case PipeItem::Kind::Resize:
                ResizeDirect(item.u1, item.u2);
                break;
            case PipeItem::Kind::SetScale:
                SetScaleDirect(item.fval);
                break;
            case PipeItem::Kind::SetAspect:
                SetAspectDirect(item.u1);
                break;
            case PipeItem::Kind::LoadVram:
                LoadVramDirect(static_cast<const uint8_t *>(item.constPtr), item.u1);
                break;
            case PipeItem::Kind::SaveVram:
                if (item.u32Result)
                    *item.u32Result = SaveVramDirect(static_cast<uint8_t *>(item.ptr), item.u1);
                break;
            case PipeItem::Kind::ReadLocal:
                if (item.u32Result)
                    *item.u32Result = ReadLocalDirect(static_cast<uint8_t *>(item.ptr), item.u1, item.bitbltbuf, item.trxpos, item.trxreg);
                break;
            case PipeItem::Kind::Snapshot:
                if (item.intResult)
                    *item.intResult = SnapshotDirect(static_cast<const char *>(item.constPtr));
                break;
            case PipeItem::Kind::ApplyVisuals:
                ApplyVisualsDirect();
                break;
            case PipeItem::Kind::None:
                break;
            }

            if (trackWork)
            {
                const auto workT1 = std::chrono::steady_clock::now();
                const int64_t workNs = std::chrono::duration_cast<std::chrono::nanoseconds>(workT1 - workT0).count();
                activeWorkNs += workNs;
                if (kind == PipeItem::Kind::Gif && workNs > 0)
                    g_diagGifWallNs += static_cast<uint64_t>(workNs);
            }

            if (kind == PipeItem::Kind::Vsync)
            {
                static std::chrono::steady_clock::time_point s_prevVsyncTime{};
                const auto vsyncNow = std::chrono::steady_clock::now();
                int64_t vsyncWallDeltaNs = 0;
                if (s_prevVsyncTime.time_since_epoch().count() != 0)
                {
                    vsyncWallDeltaNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           vsyncNow - s_prevVsyncTime)
                                           .count();
                }
                s_prevVsyncTime = vsyncNow;

                const int64_t gameCpuNs = g_gameFieldCpuNs.load(std::memory_order_relaxed);
                int64_t adpfWorkNs = std::max(activeWorkNs, gameCpuNs);
                if (vsyncWallDeltaNs > kAdpfTargetDurationNs && vsyncWallDeltaNs < 50000000LL)
                    adpfWorkNs = std::max(adpfWorkNs, vsyncWallDeltaNs);
                // In 30 FPS mode (div=2), every alternate VSync is a duplicate/idle field where
                // GameThread sleeps in 0x30add8 (~0.2ms CPU) and GS skips capture. Reporting 0.2ms
                // on 50% of VSyncs collapses Tensor G3 ADPF clocks between logic frames and causes
                // massive 30 FPS stutter/slowdown. Carry the previous active logic frame's work
                // duration across duplicate fields so ADPF keeps clocks stably boosted!
                static int64_t s_prevActiveAdpfWorkNs = 0;
                const bool in30Fps = !g_sixtyFpsEnabled.load(std::memory_order_relaxed);
                if (in30Fps && (g_lastVsyncWasDuplicate || adpfWorkNs < 2000000LL) && s_prevActiveAdpfWorkNs > adpfWorkNs)
                {
                    adpfWorkNs = s_prevActiveAdpfWorkNs;
                }
                else
                {
                    s_prevActiveAdpfWorkNs = adpfWorkNs;
                }
                g_lastAdpfReportNs.store(adpfWorkNs, std::memory_order_relaxed);
                ReportAdpfFrameDuration(adpfWorkNs);
                activeWorkNs = 0;

                {
                    std::lock_guard<std::mutex> lock(g_pipeMutex);
                    if (g_pipeFieldsAhead)
                        --g_pipeFieldsAhead;
                }
                g_pipeCv.notify_all();
                ++g_pipeVsyncsDone;
                if (g_vulkan_shader_cache &&
                    (g_pipeVsyncsDone == 60u || g_pipeVsyncsDone == 180u || (g_pipeVsyncsDone % 300u) == 0u))
                {
                    g_vulkan_shader_cache->FlushToDisk();
                }
                if (g_pipeVsyncsDone == 60u || (g_pipeVsyncsDone % 300u) == 0u)
                {
                    EnsureSpu2GaussianInterp();
                    if (g_sixtyFpsEnabled.load(std::memory_order_acquire) &&
                        g_sixtyFpsSpeedPatchesApplied.load(std::memory_order_acquire) < kSixtyFpsSpeedPatchCount)
                    {
                        const int sp = ApplySixtyFpsSpeedPatches(true);
                        pcsx2gs::SixtyFpsAuditNotifyModeChange(true, sp, g_pnachHooked.load(std::memory_order_relaxed));
                    }
                    std::fprintf(stderr,
                                 "[pcsx2-gs] gameplay-stats: spu2_calls=%llu soft_lim=%llu peak_pre=%d gauss=%u vib_events=%llu dup_skip=%llu 60fps=%u speed_patches=%d/%d adpf=%.1fms maxMHz(p=%ld,b=%ld)\n",
                                 static_cast<unsigned long long>(g_spu2MixCalls.load(std::memory_order_relaxed)),
                                 static_cast<unsigned long long>(g_spu2SoftLimited.load(std::memory_order_relaxed)),
                                 g_spu2PeakPreLimit.load(std::memory_order_relaxed),
                                 g_spu2GaussForced.load(std::memory_order_relaxed) ? 1u : 0u,
                                 static_cast<unsigned long long>(g_vibEvents.load(std::memory_order_relaxed)),
                                 static_cast<unsigned long long>(g_dupCapturesSkipped.load(std::memory_order_relaxed)),
                                 g_sixtyFpsEnabled.load(std::memory_order_relaxed) ? 1u : 0u,
                                 g_sixtyFpsSpeedPatchesApplied.load(std::memory_order_relaxed),
                                 kSixtyFpsSpeedPatchCount,
                                 static_cast<double>(g_lastAdpfReportNs.load(std::memory_order_relaxed)) / 1e6,
                                 g_lastPrimeMaxKhz.load(std::memory_order_relaxed) / 1000L,
                                 g_lastBackupMaxKhz.load(std::memory_order_relaxed) / 1000L);
                }
                if (g_pipeVsyncsDone == 1u || g_pipeVsyncsDone == 10u || g_pipeVsyncsDone == 60u)
                {
                    pcsx2gs::EnsureVu1NeonOverridesRegistered();
                }
                if (g_pipeVsyncsDone == 1u || g_pipeVsyncsDone == 60u || g_pipeVsyncsDone == 120u ||
                    (g_pipeVsyncsDone % 180u) == 0u)
                {
                    ApplyTensorG3ThreadAffinity();
                }
                if ((g_pipeVsyncsDone % 60u) == 0u &&
                    access("/sdcard/Android/data/dev.ptraaa.godhand/files/pc_prof_go", F_OK) == 0)
                {
                    unlink("/sdcard/Android/data/dev.ptraaa.godhand/files/pc_prof_go");
                    StartPcSampleWindowAsync();
                }
                {
                    static bool s_traceArmed = false;
                    static bool s_autoTraceDone = false;
                    if (GSDeviceVK *device = GSDeviceVK::GetInstance())
                    {
                        if (s_traceArmed)
                        {
                            device->SetFrameTraceEnabled(false);
                            std::fprintf(stderr, "[gs-trace] === end frame %llu ===\n",
                                         static_cast<unsigned long long>(g_pipeVsyncsDone));
                            std::fflush(stderr);
                            s_traceArmed = false;
                        }
                        else if ((!s_autoTraceDone && g_pipeVsyncsDone > 120u &&
                                  g_perfmon.Get(GSPerfMon::TextureCopies) > 30.0) ||
                                 ((g_pipeVsyncsDone % 60u) == 0u &&
                                  access("/sdcard/Android/data/dev.ptraaa.godhand/files/gs_trace_1f", F_OK) == 0))
                        {
                            unlink("/sdcard/Android/data/dev.ptraaa.godhand/files/gs_trace_1f");
                            s_autoTraceDone = true;
                            s_traceArmed = true;
                            std::fprintf(stderr, "[gs-trace] === begin frame %llu (scale=%.1f) ===\n",
                                         static_cast<unsigned long long>(g_pipeVsyncsDone + 1u),
                                         GSConfig.UpscaleMultiplier);
                            device->SetFrameTraceEnabled(true);
                        }
                    }
                }
                if (g_pipeVsyncsDone % 300u == 0u)
                {
                    uint32_t aheadMax = 0;
                    {
                        std::lock_guard<std::mutex> lock(g_pipeMutex);
                        aheadMax = g_pipeAheadMax;
                        g_pipeAheadMax = g_pipeFieldsAhead;
                    }
                    static int64_t s_prevGsCpuNs = 0;
                    int64_t gsCpuDeltaNs = 0;
                    struct timespec gsCpuTs{};
                    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &gsCpuTs) == 0)
                    {
                        const int64_t nowGsCpuNs = static_cast<int64_t>(gsCpuTs.tv_sec) * 1000000000LL + gsCpuTs.tv_nsec;
                        if (s_prevGsCpuNs != 0 && nowGsCpuNs > s_prevGsCpuNs)
                            gsCpuDeltaNs = nowGsCpuNs - s_prevGsCpuNs;
                        s_prevGsCpuNs = nowGsCpuNs;
                    }
                    u64 fenceWaitNs = 0;
                    u32 submitCount = 0;
                    u32 fenceWaits = 0;
                    int hasMad = 0;
                    GSDeviceVK::DiagCopyStats copyStats{};
                    if (GSDeviceVK *device = GSDeviceVK::GetInstance())
                    {
                        device->TakeDiagStats(&fenceWaitNs, &submitCount, &fenceWaits);
                        device->TakeDiagCopyStats(&copyStats);
                        hasMad = device->GetMAD() ? 1 : 0;
                    }
                    const int isIntl = (g_gs_renderer && g_gs_renderer->isReallyInterlaced()) ? 1 : 0;
                    const int ffmd = (g_gs_renderer && g_gs_renderer->m_regs) ? static_cast<int>(g_gs_renderer->m_regs->SMODE2.FFMD) : 0;
                    const long gpuMhz = ReadMaliGpuMhz();
                    const double gifMs = static_cast<double>(g_diagGifWallNs) / 3e8;
                    const double vsyncMs = static_cast<double>(g_diagGsVsyncWallNs) / 3e8;
                    const double capMs = static_cast<double>(g_diagCapWallNs) / 3e8;
                    const double fenceMs = static_cast<double>(fenceWaitNs) / 3e8;
                    const double gsCpuMs = static_cast<double>(gsCpuDeltaNs) / 3e8;
                    g_diagGifWallNs = 0;
                    g_diagGsVsyncWallNs = 0;
                    g_diagCapWallNs = 0;
                    std::fprintf(stderr,
                                 "[pathb] pipeline: fields=%llu ahead_max=%u park=%.1f ms (%llu waits) dropped_captures=%u depth=%u\n",
                                 static_cast<unsigned long long>(g_pipeVsyncsDone), aheadMax,
                                 static_cast<double>(g_pipeParkNs.exchange(0)) / 1e6,
                                 static_cast<unsigned long long>(g_pipeParkCount.exchange(0)),
                                 g_capture_dropped, PipelineDepth());
                    std::fprintf(stderr,
                                 "[pathb] gs-split (300f): gif=%.2fms vsync=%.2fms cap=%.2fms fenceWait=%.2fms(%u) gsCpu=%.2fms submits=%u gpuMHz=%ld scale=%.1f ahb=%u(dir=%u,%s) intl=%d/%d/mad=%d | dc=%.0f rp=%.0f bar=%.0f tc=%.0f(cp=%.1f ms=%.1f sr=%.1f dt=%.1f pd=%.1f cc=%.1f) rpEnd(om=%.1f tr=%.1f cp=%.1f sr=%.1f) tu=%.0f rb=%.1f\n",
                                 gifMs, vsyncMs, capMs, fenceMs, fenceWaits, gsCpuMs, submitCount, gpuMhz,
                                 GSConfig.UpscaleMultiplier,
                                 g_ahbActive.load(std::memory_order_relaxed) ? 1u : 0u,
                                 g_ahbDirectCopyActive.load(std::memory_order_relaxed) ? 1u : 0u,
                                 g_ahbStatus,
                                 isIntl, ffmd, hasMad,
                                 g_perfmon.Get(GSPerfMon::DrawCalls),
                                 g_perfmon.Get(GSPerfMon::RenderPasses),
                                 g_perfmon.Get(GSPerfMon::Barriers),
                                 g_perfmon.Get(GSPerfMon::TextureCopies),
                                 copyStats.copy_rect / 300.0,
                                 copyStats.multi_stretch / 300.0,
                                 copyStats.stretch_rect / 300.0,
                                 copyStats.setup_date / 300.0,
                                 copyStats.primid_date / 300.0,
                                 copyStats.colclip_blit / 300.0,
                                 copyStats.rp_om_switch / 300.0,
                                 copyStats.rp_tex_trans / 300.0,
                                 copyStats.rp_copy / 300.0,
                                 copyStats.rp_stretch / 300.0,
                                 g_perfmon.Get(GSPerfMon::TextureUploads),
                                 g_perfmon.Get(GSPerfMon::Readbacks));
                    pcsx2gs::LogVu1NeonStats(g_pipeVsyncsDone);
                    std::fflush(stderr);
                }
            }

            if (fence)
                fence->Signal();
            if (kind == PipeItem::Kind::Close)
                return;
        }
    }

    void PipeStart()
    {
        if (g_pipeThread.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            g_pipeStop = false;
            g_pipeFieldsAhead = 0;
            g_pipeAheadMax = 0;
        }
        g_pipeVsyncsDone = 0;
        g_pipeThread = std::thread(PipeThreadMain);
    }

    // Stops the bridge thread. The loop only leaves with an empty queue
    // (or after a close item), so nothing posted is ever dropped silently
    // in normal operation.
    void PipeStop()
    {
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            g_pipeStop = true;
        }
        g_pipeCv.notify_all();
        if (g_pipeThread.joinable())
            g_pipeThread.join();
    }

    void PipePost(PipeItem &&item)
    {
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            if (g_pipeStop)
                return; // shutting down; only reachable from a raced post
            g_pipeQueue.push_back(std::move(item));
        }
        g_pipeCv.notify_all();
    }

    // Posts a vsync item, first parking while the pipeline already holds a
    // full depth of uncompleted fields. This bounded park is the whole of
    // the backpressure the pipeline applies to producers.
    void PipePostVsync(PipeItem &&item)
    {
        const auto t0 = std::chrono::steady_clock::now();
        bool waited = false;
        {
            std::unique_lock<std::mutex> lock(g_pipeMutex);
            if (!g_pipeStop && g_pipeFieldsAhead >= PipelineDepth())
            {
                waited = true;
                g_pipeCv.wait(lock, [] { return g_pipeStop || g_pipeFieldsAhead < PipelineDepth(); });
            }
            if (g_pipeStop)
                return; // shutting down; the field goes with the session
            ++g_pipeFieldsAhead;
            if (g_pipeFieldsAhead > g_pipeAheadMax)
                g_pipeAheadMax = g_pipeFieldsAhead;
            g_pipeQueue.push_back(std::move(item));
        }
        g_pipeCv.notify_all();
        if (waited)
        {
            g_pipeParkNs.fetch_add(static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()));
            g_pipeParkCount.fetch_add(1);
        }
    }

    bool PipeCallItem(PipeItem &&item)
    {
        if (!g_pipeThread.joinable())
            return false;
        PipeFence fence;
        item.fence = &fence;
        bool queued = false;
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            if (!g_pipeStop)
            {
                g_pipeQueue.push_back(std::move(item));
                queued = true;
            }
        }
        if (!queued)
            return false;
        g_pipeCv.notify_all();
        fence.Wait();
        return true;
    }

    // ------------------------------------------------------------------
    // Entry points (the API table below points here). Each one either runs
    // its Direct twin on the caller's thread (pipeline off: the b5
    // behaviour, unchanged) or routes it through the bridge queue.
    // ------------------------------------------------------------------

    int Open(const Pcsx2GsOpenParams *params)
    {
        if (!PipelineEnabled())
            return OpenDirect(params);
        const bool alreadyOpen = g_open.load();
        PipeStart();
        int result = 0;
        PipeItem item;
        item.kind = PipeItem::Kind::Open;
        item.openParams = params;
        item.intResult = &result;
        if (!PipeCallItem(std::move(item)))
            result = OpenDirect(params);
        if (result)
            std::fprintf(stderr,
                         "[pcsx2-gs] pipeline on: the GS runs on the bridge thread, depth %u fields "
                         "(PS2X_GS_PIPELINE=0 restores direct calls)\n",
                         PipelineDepth());
        else if (!alreadyOpen)
            PipeStop();
        return result;
    }

    void Close()
    {
        if (!PipelineEnabled() || !g_pipeThread.joinable())
        {
            CloseDirect();
            return;
        }
        // GSclose must run on the bridge thread, after everything queued:
        // the close item is last in stream order and ends the loop.
        PipeItem item;
        item.kind = PipeItem::Kind::Close;
        if (!PipeCallItem(std::move(item)))
            CloseDirect();
        PipeStop();
    }

    void Gif(const uint8_t *data, uint32_t qwc)
    {
        if (!PipelineEnabled())
        {
            GifDirect(data, qwc);
            return;
        }
        if (!g_open || !data || !qwc)
            return;
        const size_t bytes = static_cast<size_t>(qwc) * 16u;
        constexpr bool allowCoalesce = true;
        constexpr size_t kMaxCoalescedGifBytes = (2u << 20);
        std::vector<u8> buf;
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            if (g_pipeStop)
                return;
            if (allowCoalesce && !g_pipeQueue.empty() &&
                g_pipeQueue.back().kind == PipeItem::Kind::Gif &&
                (g_pipeQueue.back().buf.size() + bytes) <= kMaxCoalescedGifBytes)
            {
                PipeItem &back = g_pipeQueue.back();
                const size_t oldSize = back.buf.size();
                back.buf.resize(oldSize + bytes);
                std::memcpy(back.buf.data() + oldSize, data, bytes);
                back.u1 += qwc;
                return;
            }
            if (!g_gifBufferPool.empty())
            {
                buf = std::move(g_gifBufferPool.back());
                g_gifBufferPool.pop_back();
            }
        }
        buf.resize(bytes);
        std::memcpy(buf.data(), data, bytes);
        bool notifyConsumer = false;
        {
            std::lock_guard<std::mutex> lock(g_pipeMutex);
            if (g_pipeStop)
                return;
            if (allowCoalesce && !g_pipeQueue.empty() &&
                g_pipeQueue.back().kind == PipeItem::Kind::Gif &&
                (g_pipeQueue.back().buf.size() + bytes) <= kMaxCoalescedGifBytes)
            {
                PipeItem &back = g_pipeQueue.back();
                const size_t oldSize = back.buf.size();
                back.buf.resize(oldSize + bytes);
                std::memcpy(back.buf.data() + oldSize, buf.data(), bytes);
                back.u1 += qwc;
                if (buf.capacity() <= (4u << 20) && g_gifBufferPool.size() < 64u)
                    g_gifBufferPool.push_back(std::move(buf));
                return;
            }
            notifyConsumer = g_pipeQueue.empty();
            PipeItem item;
            item.kind = PipeItem::Kind::Gif;
            item.buf = std::move(buf);
            item.u1 = qwc;
            g_pipeQueue.push_back(std::move(item));
        }
        if (notifyConsumer)
            g_pipeCv.notify_all();
    }

    void Vsync(const Pcsx2GsPrivRegs *regs)
    {
        if (!PipelineEnabled())
        {
            VsyncDirect(regs);
            return;
        }
        if (!g_open || !regs)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::Vsync;
        item.regs = *regs;
        PipePostVsync(std::move(item));
    }

    void Reset()
    {
        if (!PipelineEnabled())
        {
            ResetDirect();
            return;
        }
        if (!g_open)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::Reset;
        if (!PipeCallItem(std::move(item)))
            ResetDirect();
    }

    void ReadFifo(uint8_t *dst, uint32_t qwc)
    {
        if (!PipelineEnabled())
        {
            ReadFifoDirect(dst, qwc);
            return;
        }
        if (!g_open || !dst || !qwc)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::ReadFifo;
        item.ptr = dst;
        item.u1 = qwc;
        if (!PipeCallItem(std::move(item)))
            ReadFifoDirect(dst, qwc);
    }

    void Resize(uint32_t width, uint32_t height)
    {
        if (!PipelineEnabled())
        {
            ResizeDirect(width, height);
            return;
        }
        if (!g_open || width == 0u || height == 0u)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::Resize;
        item.u1 = width;
        item.u2 = height;
        PipePost(std::move(item));
    }

    void SetScale(float scale)
    {
        if (!PipelineEnabled())
        {
            SetScaleDirect(scale);
            return;
        }
        if (!g_open)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::SetScale;
        item.fval = scale;
        PipePost(std::move(item));
    }

    void LoadVram(const uint8_t *data, uint32_t size)
    {
        if (!PipelineEnabled())
        {
            LoadVramDirect(data, size);
            return;
        }
        if (!g_open || !data)
            return;
        PipeItem item;
        item.kind = PipeItem::Kind::LoadVram;
        item.constPtr = data;
        item.u1 = size;
        if (!PipeCallItem(std::move(item)))
            LoadVramDirect(data, size);
    }

    uint32_t SaveVram(uint8_t *dst, uint32_t size)
    {
        if (!PipelineEnabled())
            return SaveVramDirect(dst, size);
        if (!g_open || !dst)
            return 0;
        uint32_t result = 0;
        PipeItem item;
        item.kind = PipeItem::Kind::SaveVram;
        item.ptr = dst;
        item.u1 = size;
        item.u32Result = &result;
        if (!PipeCallItem(std::move(item)))
            result = SaveVramDirect(dst, size);
        return result;
    }

    uint32_t ReadLocal(uint8_t *dst, uint32_t size, uint64_t bitbltbuf, uint64_t trxpos, uint64_t trxreg)
    {
        if (!g_open || !dst || !size)
            return 0;
        if (!PipelineEnabled() || GSConfig.HWDownloadMode >= GSHardwareDownloadMode::NoReadbacks)
            return ReadLocalDirect(dst, size, bitbltbuf, trxpos, trxreg);
        uint32_t result = 0;
        PipeItem item;
        item.kind = PipeItem::Kind::ReadLocal;
        item.ptr = dst;
        item.u1 = size;
        item.bitbltbuf = bitbltbuf;
        item.trxpos = trxpos;
        item.trxreg = trxreg;
        item.u32Result = &result;
        if (!PipeCallItem(std::move(item)))
            result = ReadLocalDirect(dst, size, bitbltbuf, trxpos, trxreg);
        return result;
    }

    int Snapshot(const char *path)
    {
        if (!PipelineEnabled())
            return SnapshotDirect(path);
        int result = 0;
        PipeItem item;
        item.kind = PipeItem::Kind::Snapshot;
        item.constPtr = path;
        item.intResult = &result;
        if (!PipeCallItem(std::move(item)))
            result = SnapshotDirect(path);
        return result;
    }

    const Pcsx2GsApi g_api = {PCSX2GS_API_VERSION, Open, Close, Gif, Vsync, Reset, ReadFifo, Resize, SetScale, LoadVram, SaveVram, ReadLocal, pcsx2gs::SetOsd, Snapshot, pcsx2gs::SetMenu, pcsx2gs::MenuInput};
}

extern "C" __attribute__((visibility("default"))) const Pcsx2GsApi *pcsx2gs_get_api(uint32_t version)
{
    return version == PCSX2GS_API_VERSION ? &g_api : nullptr;
}

extern "C" __attribute__((visibility("default"))) void pcsx2gs_set_aspect(uint32_t mode)
{
    if (PipelineEnabled() && g_open && g_pipeThread.joinable())
    {
        PipeItem item;
        item.kind = PipeItem::Kind::SetAspect;
        item.u1 = mode;
        PipePost(std::move(item));
        return;
    }
    SetAspectDirect(mode);
}

extern "C" __attribute__((visibility("default"))) uint32_t pcsx2gs_grab_frame2(uint8_t *dst, uint32_t capacity, uint32_t *width, uint32_t *height, uint32_t *counter)
{
    if (!g_open || g_sharedPresentActive.load(std::memory_order_relaxed))
        return 0;
    // Stage B8: the capture state is written by the bridge thread now; the
    // whole serve (refresh + read + copy) runs under the capture mutex.
    std::lock_guard<std::mutex> lock(g_captureMutex);
    if (HarvestFastPathEnabled())
    {
        // Fastpath serve: the copy call reads the pinned slot in place;
        // no serve-cache copy, and materialization stays on the bridge
        // thread (the refresh above only checks fences).
        if (!dst)
            RefreshServeFastLocked();
        if (!g_grab_valid)
            return 0;
        // The pin stays truthful while the slot is untouched (ready,
        // same vsync) or merely re-recorded (new vsync, not ready): a
        // slot's pixels are only overwritten by materializing a newer
        // capture into it, which flips it back to ready under its new
        // vsync in the same locked step. Anything else means the pinned
        // frame's pixels are gone; re-pin to the freshest materialized
        // capture and serve that instead.
        const CaptureSlot &pinned = g_captures[g_grab_slot];
        const bool pinIntact = (pinned.vsync == g_grab_vsync) ? pinned.ready : !pinned.ready;
        if (!pinIntact)
        {
            RefreshServeFastLocked();
            if (!g_grab_valid)
                return 0;
            const CaptureSlot &repinned = g_captures[g_grab_slot];
            if (!repinned.ready || repinned.vsync != g_grab_vsync)
                return 0;
        }
        const CaptureSlot &slot = g_captures[g_grab_slot];
        const uint32_t bytes = g_grab_width * g_grab_height * 4u;
        if (width)
            *width = g_grab_width;
        if (height)
            *height = g_grab_height;
        if (counter)
            *counter = g_grab_vsync;
        if (dst && capacity >= bytes)
            std::memcpy(dst, slot.pixels.data(), bytes);
        return bytes;
    }
    if (!dst)
        RefreshServeLocked();
    if (!g_grab_valid)
        return 0;
    const uint32_t bytes = g_grab_width * g_grab_height * 4u;
    if (width)
        *width = g_grab_width;
    if (height)
        *height = g_grab_height;
    if (counter)
        *counter = g_grab_vsync;
    if (dst && capacity >= bytes)
        std::memcpy(dst, g_grab_pixels.data(), bytes);
    return bytes;
}

// The B1 grab export, kept for the backend's fallback path: identical serve,
// without the frame counter.
extern "C" __attribute__((visibility("default"))) uint32_t pcsx2gs_grab_frame(uint8_t *dst, uint32_t capacity, uint32_t *width, uint32_t *height)
{
    return pcsx2gs_grab_frame2(dst, capacity, width, height, nullptr);
}

// ------------------------------------------------------------------
// JNI Bridge for dev.ptraaa.godhand.BridgeNative
// ------------------------------------------------------------------
extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeConfigure(
    JNIEnv *env, jclass, jstring quickStatePath, jint anisotropy, jint casMode,
    jint casSharpness, jboolean fxaa, jboolean vibrant, jboolean cleanAudio, jboolean reverb)
{
    if (quickStatePath)
    {
        const char *utf = env->GetStringUTFChars(quickStatePath, nullptr);
        if (utf)
        {
            if (*utf != '\0')
                setenv("GODHAND_QUICK_STATE", utf, 1);
            env->ReleaseStringUTFChars(quickStatePath, utf);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_visuals.mutex);
        g_visuals.configured = true;
        g_visuals.anisotropy = static_cast<int>(anisotropy);
        g_visuals.casMode = static_cast<int>(casMode);
        g_visuals.casSharpness = static_cast<int>(casSharpness);
        g_visuals.fxaa = (fxaa != JNI_FALSE);
        g_visuals.vibrant = (vibrant != JNI_FALSE);
    }
    g_spu2CleanMix.store(cleanAudio != JNI_FALSE, std::memory_order_release);
    g_spu2ReverbEnabled.store(reverb != JNI_FALSE, std::memory_order_release);
    setenv("PS2X_SPU2_INTERP", "gauss", 1);
    setenv("PS2X_SPU2_REVERB", (reverb != JNI_FALSE) ? "1" : "0", 1);
    EnsureSharedPresentHooks();
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeApplyVisuals(
    JNIEnv *, jclass, jfloat scale, jint anisotropy, jint casMode,
    jint casSharpness, jboolean fxaa, jboolean vibrant)
{
    {
        std::lock_guard<std::mutex> lock(g_visuals.mutex);
        g_visuals.configured = true;
        g_visuals.scale = static_cast<float>(scale);
        g_visuals.anisotropy = static_cast<int>(anisotropy);
        g_visuals.casMode = static_cast<int>(casMode);
        g_visuals.casSharpness = static_cast<int>(casSharpness);
        g_visuals.fxaa = (fxaa != JNI_FALSE);
        g_visuals.vibrant = (vibrant != JNI_FALSE);
    }
    if (!g_open.load(std::memory_order_acquire))
        return;
    if (PipelineEnabled() && g_pipeThread.joinable())
    {
        PipeItem item;
        item.kind = PipeItem::Kind::ApplyVisuals;
        PipePost(std::move(item));
    }
    else
    {
        ApplyVisualsDirect();
    }
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeSetAudioOptions(
    JNIEnv *, jclass, jboolean cleanAudio, jboolean reverb)
{
    g_spu2CleanMix.store(cleanAudio != JNI_FALSE, std::memory_order_release);
    g_spu2ReverbEnabled.store(reverb != JNI_FALSE, std::memory_order_release);
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeSetSixtyFps(JNIEnv *, jclass, jboolean enabled)
{
    const bool on = (enabled != JNI_FALSE);
    g_sixtyFpsEnabled.store(on, std::memory_order_release);
    EnsureSharedPresentHooks();
    const int patched = ApplySixtyFpsSpeedPatches(on);
    const bool pnachOk = g_pnachHooked.load(std::memory_order_relaxed);
    pcsx2gs::SixtyFpsAuditNotifyModeChange(on, patched, pnachOk);
    std::fprintf(stderr, "[pcsx2-gs] 60fps mode: %s (pnach hook=%s, speed_patches=%d/%d, audit_hooks=%d)\n",
                 on ? "on" : "off",
                 pnachOk ? "ok" : "no",
                 patched,
                 kSixtyFpsSpeedPatchCount,
                 pcsx2gs::SixtyFpsAuditHookCount());
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeSetIsoPath(JNIEnv *env, jclass, jstring isoPath)
{
    if (!env || !isoPath)
        return;
    const char *utf = env->GetStringUTFChars(isoPath, nullptr);
    if (utf)
    {
        pcsx2gs::StickmanModSetIsoPath(utf);
        env->ReleaseStringUTFChars(isoPath, utf);
    }
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeSetCharacterModel(JNIEnv *, jclass, jint mode)
{
    const int m = static_cast<int>(mode);
    pcsx2gs::StickmanModSetMode(m);
    EnsureSharedPresentHooks();
    std::fprintf(stderr, "[pcsx2-gs] character model set to %d\n", pcsx2gs::StickmanModGetMode());
    std::fflush(stderr);
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeSetCharacterMoveset(JNIEnv *, jclass, jboolean enabled)
{
    pcsx2gs::StickmanModSetMovesetEnabled(enabled != JNI_FALSE);
    EnsureSharedPresentHooks();
    std::fprintf(stderr, "[pcsx2-gs] character moveset set to %s\n",
                 pcsx2gs::StickmanModGetMovesetEnabled() ? "ON" : "OFF");
    std::fflush(stderr);
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeTriggerSummon(JNIEnv *, jclass, jint action)
{
    pcsx2gs::StickmanModTriggerSummon(static_cast<int>(action));
}

extern "C" __attribute__((visibility("default"))) jint JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeGetSummonStatus(JNIEnv *, jclass)
{
    return static_cast<jint>(pcsx2gs::StickmanModGetSummonStatus());
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjSwitchWeapon(JNIEnv *, jclass, jint mode)
{
    pcsx2gs::StickmanModCjSwitchWeapon(static_cast<int>(mode));
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjJump(JNIEnv *, jclass)
{
    pcsx2gs::StickmanModCjJump();
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjFire(JNIEnv *, jclass, jboolean pressed)
{
    pcsx2gs::StickmanModCjFire(pressed != JNI_FALSE);
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjReload(JNIEnv *, jclass)
{
    pcsx2gs::StickmanModCjReload();
}

extern "C" __attribute__((visibility("default"))) jintArray JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjGetHudState(JNIEnv *env, jclass)
{
    if (!env)
        return nullptr;
    jintArray arr = env->NewIntArray(9);
    if (!arr)
        return nullptr;
    int st[9] = {};
    pcsx2gs::StickmanModCjGetHudState(st);
    jint jst[9];
    for (int i = 0; i < 9; ++i)
        jst[i] = static_cast<jint>(st[i]);
    env->SetIntArrayRegion(arr, 0, 9, jst);
    return arr;
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjAim(JNIEnv *, jclass, jboolean active)
{
    pcsx2gs::StickmanModCjAim(active != JNI_FALSE);
}

extern "C" __attribute__((visibility("default"))) void JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjCycleTarget(JNIEnv *, jclass)
{
    pcsx2gs::StickmanModCjCycleTarget();
}

extern "C" __attribute__((visibility("default"))) jintArray JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeCjGetAimState(JNIEnv *env, jclass)
{
    if (!env)
        return nullptr;
    jintArray arr = env->NewIntArray(5);
    if (!arr)
        return nullptr;
    int st[5] = {};
    pcsx2gs::StickmanModCjGetAimState(st);
    jint jst[5];
    for (int i = 0; i < 5; ++i)
        jst[i] = static_cast<jint>(st[i]);
    env->SetIntArrayRegion(arr, 0, 5, jst);
    return arr;
}

extern "C" __attribute__((visibility("default"))) jint JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativePollVibration(JNIEnv *, jclass)
{
    const uint32_t packed = g_vibPacked.load(std::memory_order_acquire);
    if (packed == 0u)
        return 0;
    // Safety decay: if the game stops updating motors for >600 ms (e.g. menu/pause), zero out.
    const int64_t age = NowMonotonicMs() - g_vibLastMs.load(std::memory_order_acquire);
    if (age > 600)
        return 0;
    return static_cast<jint>(packed);
}

extern "C" __attribute__((visibility("default"))) jboolean JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeIsPromptActive(JNIEnv *, jclass)
{
    const int64_t last = g_promptLastMs.load(std::memory_order_acquire);
    if (last <= 0)
        return JNI_FALSE;
    return (NowMonotonicMs() - last) <= 220 ? JNI_TRUE : JNI_FALSE;
}

extern "C" __attribute__((visibility("default"))) jboolean JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeQuickSave(JNIEnv *, jclass)
{
    EnsureSharedPresentHooks();
    if (!g_fnRequestQuickSave)
        return JNI_FALSE;
    g_fnRequestQuickSave();
    return JNI_TRUE;
}

extern "C" __attribute__((visibility("default"))) jboolean JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeQuickLoad(JNIEnv *, jclass)
{
    EnsureSharedPresentHooks();
    if (!g_fnRequestQuickLoad)
        return JNI_FALSE;
    g_fnRequestQuickLoad();
    return JNI_TRUE;
}

extern "C" __attribute__((visibility("default"))) jstring JNICALL
Java_dev_ptraaa_godhand_BridgeNative_nativeGetStats(JNIEnv *env, jclass)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "spu2=%s(calls=%llu lim=%llu peak=%d) vib=%llu save=%d",
                  g_spu2MixHooked.load(std::memory_order_relaxed) ? "hooked" : "orig",
                  static_cast<unsigned long long>(g_spu2MixCalls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_spu2SoftLimited.load(std::memory_order_relaxed)),
                  g_spu2PeakPreLimit.load(std::memory_order_relaxed),
                  static_cast<unsigned long long>(g_vibEvents.load(std::memory_order_relaxed)),
                  (g_fnRequestQuickSave && g_fnRequestQuickLoad) ? 1 : 0);
    return env->NewStringUTF(buf);
}
