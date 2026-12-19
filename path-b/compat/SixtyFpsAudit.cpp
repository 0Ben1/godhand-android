#include "SixtyFpsAudit.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>

namespace pcsx2gs
{
    namespace
    {
        constexpr uintptr_t kRdramSize = 0x02000000u; // 32 MB PS2 EE RAM

        constexpr uintptr_t kAddrFrameDivider = 0x00747a09u; // u8: 2=30fps, 1=60fps
        constexpr uintptr_t kAddrGlobalSpeed = 0x00747a14u;  // f32: global speed/motion multiplier
        constexpr uintptr_t kAddrPlayerPtr = 0x00747a94u;    // u32: Getplayer() -> cPl*

        constexpr const char *kAuditLogPath =
            "/storage/emulated/0/Android/data/dev.ptraaa.godhand/files/godhand-60fps-audit.log";

        inline int64_t NowMonotonicUs()
        {
            struct timespec ts{};
            clock_gettime(CLOCK_MONOTONIC, &ts);
            return static_cast<int64_t>(ts.tv_sec) * 1000000LL + static_cast<int64_t>(ts.tv_nsec) / 1000LL;
        }

        inline bool ValidRdramRange(uint32_t addr, uint32_t len)
        {
            return addr >= 0x00001000u && addr <= (kRdramSize - len);
        }

        inline uint8_t ReadU8(const uint8_t *rdram, uint32_t addr)
        {
            if (!rdram || !ValidRdramRange(addr, 1u))
                return 0u;
            return rdram[addr];
        }

        inline uint16_t ReadU16(const uint8_t *rdram, uint32_t addr)
        {
            if (!rdram || !ValidRdramRange(addr, 2u))
                return 0u;
            uint16_t v = 0u;
            std::memcpy(&v, rdram + addr, sizeof(v));
            return v;
        }

        inline uint32_t ReadU32(const uint8_t *rdram, uint32_t addr)
        {
            if (!rdram || !ValidRdramRange(addr, 4u))
                return 0u;
            uint32_t v = 0u;
            std::memcpy(&v, rdram + addr, sizeof(v));
            return v;
        }

        inline int32_t ReadI32(const uint8_t *rdram, uint32_t addr)
        {
            return static_cast<int32_t>(ReadU32(rdram, addr));
        }

        inline float ReadF32(const uint8_t *rdram, uint32_t addr)
        {
            if (!rdram || !ValidRdramRange(addr, 4u))
                return 0.0f;
            float v = 0.0f;
            std::memcpy(&v, rdram + addr, sizeof(v));
            return std::isfinite(v) ? v : 0.0f;
        }

        inline void WriteU16(uint8_t *rdram, uint32_t addr, uint16_t v)
        {
            if (!rdram || !ValidRdramRange(addr, 2u))
                return;
            std::memcpy(rdram + addr, &v, sizeof(v));
        }

        inline void WriteU32(uint8_t *rdram, uint32_t addr, uint32_t v)
        {
            if (!rdram || !ValidRdramRange(addr, 4u))
                return;
            std::memcpy(rdram + addr, &v, sizeof(v));
        }

        inline void WriteI32(uint8_t *rdram, uint32_t addr, int32_t v)
        {
            WriteU32(rdram, addr, static_cast<uint32_t>(v));
        }

        inline void WriteF32(uint8_t *rdram, uint32_t addr, float v)
        {
            if (!rdram || !ValidRdramRange(addr, 4u) || !std::isfinite(v))
                return;
            std::memcpy(rdram + addr, &v, sizeof(v));
        }

        inline void WriteCtxU32(void *ctx, size_t off, uint32_t v)
        {
            if (!ctx)
                return;
            std::memcpy(reinterpret_cast<uint8_t *>(ctx) + off, &v, sizeof(v));
        }

        inline void WriteCtxU64(void *ctx, size_t off, uint64_t v)
        {
            if (!ctx)
                return;
            std::memcpy(reinterpret_cast<uint8_t *>(ctx) + off, &v, sizeof(v));
        }

        int ReadCpuCurMhz(int cpu)
        {
            char p[96];
            std::snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
            long khz = 0;
            if (FILE *f = std::fopen(p, "r"))
            {
                if (std::fscanf(f, "%ld", &khz) != 1)
                    khz = 0;
                std::fclose(f);
            }
            return static_cast<int>(khz / 1000L);
        }

        inline uint32_t ReadCtxU32(const void *ctx, size_t off)
        {
            if (!ctx)
                return 0u;
            uint32_t v = 0u;
            std::memcpy(&v, reinterpret_cast<const uint8_t *>(ctx) + off, sizeof(v));
            return v;
        }

        inline float ReadCtxF32(const void *ctx, size_t off)
        {
            if (!ctx)
                return 0.0f;
            float v = 0.0f;
            std::memcpy(&v, reinterpret_cast<const uint8_t *>(ctx) + off, sizeof(v));
            return std::isfinite(v) ? v : 0.0f;
        }

        // R5900Context layout verified from libgodhand.so disassembly:
        //   +0x40 = $a0 (r4), +0x50 = $a1 (r5), +0x60 = $a2 (r6), +0x70 = $a3 (r7)
        //   +0x1f0 = $ra (r31), +0x614 = $f12 (1st float arg)
        inline uint32_t ReadCtxA0(const void *ctx) { return ReadCtxU32(ctx, 0x40u); }
        inline uint32_t ReadCtxA1(const void *ctx) { return ReadCtxU32(ctx, 0x50u); }
        inline uint32_t ReadCtxA2(const void *ctx) { return ReadCtxU32(ctx, 0x60u); }
        inline uint32_t ReadCtxRa(const void *ctx) { return ReadCtxU32(ctx, 0x1f0u); }
        inline float ReadCtxF12(const void *ctx) { return ReadCtxF32(ctx, 0x614u); }

        inline bool ReadObjPos(const uint8_t *rdram, uint32_t objAddr, float &x, float &y, float &z)
        {
            if (!rdram || !ValidRdramRange(objAddr, 0x4a0u))
                return false;
            // cGameObj::getPos reads pointer at +0xf0; cGameObj::setPos mirrors into +0x490.
            const uint32_t posPtr = ReadU32(rdram, objAddr + 0xf0u);
            const uint32_t src = ValidRdramRange(posPtr, 12u) ? posPtr : (objAddr + 0x490u);
            if (!ValidRdramRange(src, 12u))
                return false;
            const float tx = ReadF32(rdram, src + 0u);
            const float ty = ReadF32(rdram, src + 4u);
            const float tz = ReadF32(rdram, src + 8u);
            if (std::fabs(tx) > 1e6f || std::fabs(ty) > 1e6f || std::fabs(tz) > 1e6f)
                return false;
            x = tx;
            y = ty;
            z = tz;
            return true;
        }

        // Original function pointers from PS2Runtime's flat dispatch table
        PfnPs2GuestFunc g_origGameLoop = nullptr;
        PfnPs2GuestFunc g_origEmManageMain = nullptr;
        PfnPs2GuestFunc g_origGeneUpdate = nullptr;
        PfnPs2GuestFunc g_origMoveMotion = nullptr;
        PfnPs2GuestFunc g_origMotionSeqCtr = nullptr;
        PfnPs2GuestFunc g_origSetMotionInfo = nullptr;
        PfnPs2GuestFunc g_origSetMotionStep = nullptr;
        PfnPs2GuestFunc g_origMoveByNullSpeed = nullptr;
        PfnPs2GuestFunc g_origAddNullSpeed = nullptr;
        PfnPs2GuestFunc g_origSetHitStop = nullptr;
        PfnPs2GuestFunc g_origCkHitStop = nullptr;
        PfnPs2GuestFunc g_origSetDmgCollActive = nullptr;
        PfnPs2GuestFunc g_origSetDmgCollActiveById = nullptr;
        PfnPs2GuestFunc g_origCameraUpdate = nullptr;
        PfnPs2GuestFunc g_origEventStep = nullptr;
        PfnPs2GuestFunc g_origGaugeDrain = nullptr;
        PfnPs2GuestFunc g_origSpecialSpd = nullptr;
        PfnPs2GuestFunc g_origMoveEffect = nullptr;
        PfnPs2GuestFunc g_origMoveEmitter = nullptr;
        PfnPs2GuestFunc g_origMoveEsp = nullptr;
        PfnPs2GuestFunc g_origStepObjAdvFrame = nullptr;
        PfnPs2GuestFunc g_origEspAnimStep = nullptr;
        PfnPs2GuestFunc g_origEspAnim2Step = nullptr;
        PfnPs2GuestFunc g_origEsp2fc1a0 = nullptr;
        PfnPs2GuestFunc g_origWaitObjCountdown = nullptr;
        PfnPs2GuestFunc g_origEspWobble = nullptr;
        PfnPs2GuestFunc g_origTimedButtonTick = nullptr;
        PfnPs2GuestFunc g_origActionButtonCheck = nullptr;
        PfnPs2GuestFunc g_origNowLoading = nullptr;
        PfnPs2GuestFunc g_origClassFade = nullptr;
        PfnPs2GuestFunc g_origFadeOverlay = nullptr;
        PfnPs2GuestFunc g_origRouletteUpdate = nullptr;
        PfnPs2GuestFunc g_origRouletteSpin1 = nullptr;
        PfnPs2GuestFunc g_origRouletteSpin2 = nullptr;
        PfnPs2GuestFunc g_origPlayerRouletteState = nullptr;
        PfnPs2GuestFunc g_origEnemyHitStun = nullptr;
        PfnPs2GuestFunc g_origSlotCooldown = nullptr;
        PfnPs2GuestFunc g_origStartStun = nullptr;
        PfnPs2GuestFunc g_origCameraVib = nullptr;
        PfnPs2GuestFunc g_origEnemyBackJump = nullptr;
        PfnPs2GuestFunc g_origEnemySt11 = nullptr;
        PfnPs2GuestFunc g_origScenarioMove = nullptr;
        PfnPs2GuestFunc g_origTaskWorkStep = nullptr;
        PfnPs2GuestFunc g_origScenarioIsCamEnd = nullptr;
        PfnPs2GuestFunc g_origMash10f720 = nullptr;
        PfnPs2GuestFunc g_origMash1162c0 = nullptr;
        PfnPs2GuestFunc g_origMash116a88 = nullptr;
        PfnPs2GuestFunc g_origMash1179c8 = nullptr;
        PfnPs2GuestFunc g_origMash118158 = nullptr;
        PfnPs2GuestFunc g_origMash118690 = nullptr;
        PfnPs2GuestFunc g_origMash118b68 = nullptr;
        PfnPs2GuestFunc g_origMash1191a0 = nullptr;
        PfnPs2GuestFunc g_origMash119750 = nullptr;
        PfnPs2GuestFunc g_origMash119bf0 = nullptr;
        PfnPs2GuestFunc g_origMash11fd10 = nullptr;

        constexpr uint32_t kAddrPadEdge = 0x007474a8u;         // u32 pad newly-pressed bitmask (0xf0 = face buttons)
        constexpr uint32_t kAddrEffectSlowFlags = 0x00747a84u; // bit 0x20000 enables native effect speed scaler
        constexpr uint32_t kAddrEffectRate = 0x00741dc0u;      // f32 effect rate (reset to 1.0f at end of MoveEffect)
        constexpr uint32_t kAddrMotCamEndFlag = 0x00463964u;   // cCamManager(0x463050) + cMotCamera(0x530) + 0x3e4
        constexpr uint32_t kAddrActiveCamClass = 0x00464078u;  // cCamManager(0x463050) + 0x1028 (bit 0x4 = cMotCamera)
        uint64_t g_parityTick = 0u;                            // GameThread-only logic tick counter for 1/2-rate timers
        int g_scenarioMoveDepth = 0;                           // GameThread-only depth inside cScenario_move_0x2c3678

        struct MashTelemetry
        {
            uint32_t fnAddr = 0u;
            int64_t startUs = 0;
            int64_t lastUs = 0;
            uint32_t ticks = 0u;
            uint32_t oddFixed = 0u;
            uint32_t presses = 0u;
            int32_t maxTier = 0;
            float maxSpd = 0.0f;
            bool mode60 = false;
        };
        MashTelemetry g_mash{};

        constexpr int kExpectedSpeedPatches = 8;
        constexpr uint32_t kAddrEmManageSpeed548 = 0x005864f0u + 0x548u; // cEmManage + 0x548 (patched 1.0f -> 0.5f at 60 FPS)

        // All SetMotionStep (0x158288) callers in SLUS_215.03 that pass cEmManage+0x548
        // (either directly from cEmManage_Main or via func_00292F50(0x5864f0)):
        inline bool IsEmMgrHalvedSetStepRa(uint32_t ra)
        {
            switch (ra)
            {
            case 0x00290590u: // cEmManage_Main (enemies)
            case 0x0027bbd4u: // cEm* (fallback to 0x292f50(cEmManage))
            case 0x0027e0f4u: // cEm* (0x292f50(cEmManage))
            case 0x0027f1f8u: // cEm* (0x292f50(cEmManage))
            case 0x002819b0u: // cEm* (0x292f50(cEmManage))
            case 0x001a5578u: // cOm* (0x292f50(cEmManage))
            case 0x001aa200u: // cOm* (0x292f50(cEmManage) * globalSpd)
            case 0x001af0c8u: // cOm* (0x292f50(cEmManage))
            case 0x001b8388u: // cOm* (0x292f50(cEmManage))
            case 0x001cb068u: // cOmWeapon (0x292f50(cEmManage))
            case 0x001cb438u: // cOmWeapon (0x292f50(cEmManage))
            case 0x001cb854u: // cOmWeapon (0x292f50(cEmManage))
            case 0x001cb8ecu: // cOmWeapon (0x292f50(cEmManage))
            case 0x001cb9bcu: // cOmWeapon (0x292f50(cEmManage))
            case 0x001cef60u: // cOmWeapon (0x292f50(cEmManage))
                return true;
            default:
                return false;
            }
        }
        std::atomic<int> g_hookCount{0};
        std::atomic<bool> g_modeEnabled{false};
        std::atomic<int> g_speedPatches{0};
        std::atomic<bool> g_pnachHooked{false};
        std::atomic<uint64_t> g_presentCounter{0};

        inline bool IsSixtyFpsActive(const uint8_t *rdram)
        {
            return rdram &&
                   g_modeEnabled.load(std::memory_order_relaxed) &&
                   ReadU8(rdram, kAddrFrameDivider) == 1u;
        }

        inline bool IsOddParityTick()
        {
            return (g_parityTick & 1u) != 0u;
        }

        struct ModeSnapshot
        {
            bool valid = false;
            double pnachHz = 0.0;
            double logicHz = 0.0;
            double geneMotPerSec = 0.0;
            double geneMotPerCall = 0.0;
            double geneSeqPerSec = 0.0;
            double enemyMotPerSec = 0.0;
            double enemyMotPerCall = 0.0;
            double enemySeqPerSec = 0.0;
            double effF1PerSec = 0.0;
            double effF2PerSec = 0.0;
            double effF3PerSec = 0.0;
            double genePosXZPerSec = 0.0;
            double camCallsPerSec = 0.0;
            float globalSpd = 0.0f;
            float geneSpd5dc = 0.0f;
            float enemySpd548 = 0.0f;
        };

        // Per-actor motion tracker (Gene + active enemies/demons)
        struct ActorTrack
        {
            uint32_t obj = 0;
            uint16_t objId = 0;
            bool isGene = false;
            bool active = false;
            uint8_t st2f4 = 0, st2f5 = 0, st2f6 = 0, st2f7 = 0;
            uint32_t motPtr = 0;
            uint32_t setMotRa = 0;
            uint32_t setStepRa = 0;
            float lastSetStepArg = 0.0f;
            bool stepWasHalvedByEmMgr = false;
            float emMgrStepVal = 0.0f;
            int64_t startUs = 0;
            int64_t lastSeenUs = 0;
            int64_t prevMotStartUs = 0;
            uint32_t prevMotPtr = 0;
            float startF430 = 0.0f;
            float lastF430 = 0.0f;
            float bldMax = 0.0f;
            uint32_t ticks = 0;
            uint32_t validF430Ticks = 0;
            uint32_t validSeqTicks = 0;
            uint32_t validSubTicks = 0;
            uint32_t bldTicks = 0;
            uint32_t compTicks = 0;
            double dF430Sum = 0.0;
            double dSeqSum = 0.0;
            double dSubSum = 0.0;
            float minStep = 999.0f;
            float maxStep = 0.0f;
            float maxScale = 0.0f;
            float lastSpd5a8 = 0.0f;
            bool haveStartPos = false;
            float startX = 0.0f, startY = 0.0f, startZ = 0.0f;
            // Anomaly dedupe per motion+step bucket
            uint32_t lastAnomMot = 0;
            int lastAnomBucket = -999;
        };

        struct HitboxTrack
        {
            uint32_t unit = 0;
            int64_t lastOnUs = 0;
            uint32_t lastRa = 0;
        };

        struct AuditState
        {
            std::mutex logMutex;
            FILE *logFile = nullptr;
            bool logInitAttempted = false;
            int64_t bootUs = 0;

            // Window timing
            int64_t winStartUs = 0;
            int64_t lastPnachUs = 0;
            uint64_t winStartPresents = 0;
            uint32_t winSummaryIdx = 0;

            // Event rate limiting per 1s window (keeps I/O zero-impact)
            uint32_t motionEventsWin = 0;
            uint32_t anomalyEventsWin = 0;
            uint32_t hitboxEventsWin = 0;
            static constexpr uint32_t kMaxMotionEventsPerSec = 40u;
            static constexpr uint32_t kMaxAnomalyEventsPerSec = 20u;
            static constexpr uint32_t kMaxHitboxEventsPerSec = 30u;

            // Frame / logic tick stats
            uint32_t pnachTicks = 0;
            uint32_t logicTicks = 0;
            double dtSumMs = 0.0;
            double dtMinMs = 9999.0;
            double dtMaxMs = 0.0;

            // Patched / subsystem call counts in current window
            uint32_t emMainCalls = 0;
            uint32_t geneUpdateCalls = 0;
            uint32_t gaugeDrainCalls = 0;
            uint32_t specialSpdCalls = 0;
            uint32_t camUpdateCalls = 0;
            uint32_t eventStepCalls = 0;
            uint32_t ckHitStopCalls = 0;
            uint32_t setHitStopCalls = 0;
            uint32_t setMotInfoCalls = 0;
            uint32_t setMotStepCalls = 0;
            uint32_t dmgCollActiveCalls = 0;

            // Effect subsystem telemetry
            uint32_t moveEffectCalls = 0;
            uint32_t moveEmitterCalls = 0;
            uint32_t moveEspCalls = 0;
            uint32_t esp2fc1a0Calls = 0;
            uint32_t waitObjCalls = 0;

            uint32_t effF1Calls = 0;
            uint32_t effF1Valid = 0;
            double effF1DfSum = 0.0;
            uint32_t effF2Calls = 0;
            uint32_t effF2Valid = 0;
            double effF2DfSum = 0.0;
            uint32_t effF3Calls = 0;
            uint32_t effF3Valid = 0;
            double effF3DfSum = 0.0;

            // Latest sampled engine registers/fields
            uint8_t lastDiv = 0;
            float lastGlobalSpd = 0.0f;
            uint32_t lastPlayerPtr = 0;
            uint32_t lastEmMgrPtr = 0;
            uint32_t lastDmgMgrPtr = 0;
            uint32_t lastCamPtr = 0;
            float lastGeneSpd5dc = 0.0f;
            float lastGeneSpd5a8 = 0.0f;
            float lastEnemySpd548 = 0.0f;
            float lastCamVibF = 0.0f;
            int32_t lastCamVibI = 0;

            // REAL animation cursor (+0x430), blend cursor (+0x438), and Motion_seq_ctr (+0x41c, +0x3ac)
            uint32_t geneMotCalls = 0;
            uint32_t geneF430Valid = 0;
            double geneF430DfSum = 0.0;
            uint32_t geneBldValid = 0;
            double geneBldDfSum = 0.0;
            uint32_t geneSeqValid = 0;
            double geneSeqDfSum = 0.0;
            float geneMotLastScale = 0.0f;
            float geneMotLastStep = 0.0f;
            float geneMotLastFrame = 0.0f;
            uint32_t geneLastMotPtr = 0;

            uint32_t enemyMotCalls = 0;
            uint32_t enemyF430Valid = 0;
            double enemyF430DfSum = 0.0;
            double enemyF430DfMax = 0.0;
            uint32_t enemyBldValid = 0;
            double enemyBldDfSum = 0.0;
            uint32_t enemySeqValid = 0;
            double enemySeqDfSum = 0.0;
            uint32_t enemyMotCompCalls = 0;
            uint32_t enemyFastTicksWin = 0; // ticks where real dF430 > 0.55 * motScale in 60FPS
            uint32_t motionSeqCalls = 0;
            float enemyMotLastScale = 0.0f;
            float enemyMotLastStep = 0.0f;
            float enemyMotMaxStep = 0.0f;

            // Active enemy pointer cache (populated from cEmManage +0x500 linked list)
            static constexpr uint32_t kMaxTrackedEnemies = 64u;
            uint32_t activeEnemies[kMaxTrackedEnemies] = {};
            uint32_t activeEnemyCount = 0;
            uint32_t enemyCompObj = 0;

            // Per-actor trackers (Gene + active enemies/demons)
            static constexpr uint32_t kMaxActors = 32u;
            ActorTrack actors[kMaxActors] = {};

            // Per-damage-unit hitbox interval tracker
            static constexpr uint32_t kMaxHitboxUnits = 32u;
            HitboxTrack hitboxes[kMaxHitboxUnits] = {};

            void RefreshActiveEnemies(const uint8_t *rdram, uint32_t emMgr)
            {
                if (!rdram || !ValidRdramRange(emMgr, 0x550u))
                {
                    activeEnemyCount = 0;
                    return;
                }
                uint32_t count = 0;
                uint32_t node = ReadU32(rdram, emMgr + 0x500u);
                for (uint32_t step = 0; step < kMaxTrackedEnemies && ValidRdramRange(node, 12u); ++step)
                {
                    const uint32_t emObj = ReadU32(rdram, node + 0x08u);
                    if (ValidRdramRange(emObj, 0x450u))
                    {
                        bool dup = false;
                        for (uint32_t j = 0; j < count; ++j)
                        {
                            if (activeEnemies[j] == emObj)
                            {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup)
                            activeEnemies[count++] = emObj;
                    }
                    const uint32_t next = ReadU32(rdram, node + 0x04u);
                    if (next == node)
                        break;
                    node = next;
                }
                activeEnemyCount = count;
            }

            bool IsActiveEnemy(uint32_t obj) const
            {
                if (obj == 0u || activeEnemyCount == 0u)
                    return false;
                for (uint32_t i = 0; i < activeEnemyCount; ++i)
                {
                    if (activeEnemies[i] == obj)
                        return true;
                }
                return false;
            }

            ActorTrack *FindOrAllocActor(uint32_t obj, int64_t nowUs)
            {
                if (obj == 0u)
                    return nullptr;
                int freeIdx = -1;
                int oldestIdx = 0;
                int64_t oldestUs = actors[0].lastSeenUs;
                for (uint32_t i = 0; i < kMaxActors; ++i)
                {
                    if (actors[i].obj == obj)
                        return &actors[i];
                    if (actors[i].obj == 0u && freeIdx < 0)
                        freeIdx = static_cast<int>(i);
                    if (actors[i].lastSeenUs < oldestUs)
                    {
                        oldestUs = actors[i].lastSeenUs;
                        oldestIdx = static_cast<int>(i);
                    }
                }
                const int idx = (freeIdx >= 0) ? freeIdx : oldestIdx;
                actors[idx] = ActorTrack{};
                actors[idx].obj = obj;
                actors[idx].lastSeenUs = nowUs;
                return &actors[idx];
            }

            HitboxTrack *FindOrAllocHitbox(uint32_t unit, int64_t nowUs)
            {
                if (unit == 0u)
                    return nullptr;
                int freeIdx = -1;
                int oldestIdx = 0;
                int64_t oldestUs = hitboxes[0].lastOnUs;
                for (uint32_t i = 0; i < kMaxHitboxUnits; ++i)
                {
                    if (hitboxes[i].unit == unit)
                        return &hitboxes[i];
                    if (hitboxes[i].unit == 0u && freeIdx < 0)
                        freeIdx = static_cast<int>(i);
                    if (hitboxes[i].lastOnUs < oldestUs)
                    {
                        oldestUs = hitboxes[i].lastOnUs;
                        oldestIdx = static_cast<int>(i);
                    }
                }
                const int idx = (freeIdx >= 0) ? freeIdx : oldestIdx;
                hitboxes[idx] = HitboxTrack{};
                hitboxes[idx].unit = unit;
                hitboxes[idx].lastOnUs = 0;
                (void)nowUs;
                return &hitboxes[idx];
            }

            // Root-motion / null-speed tracking
            uint32_t geneNullCalls = 0;
            uint32_t geneAddNullCalls = 0;
            double geneNullDistSum = 0.0;
            uint32_t enemyNullCalls = 0;
            uint32_t enemyAddNullCalls = 0;
            double enemyNullDistSum = 0.0;

            // Gene world position / rotation / airborne arc tracking
            bool havePrevPos = false;
            float prevX = 0.0f, prevY = 0.0f, prevZ = 0.0f;
            float prevRotY = 0.0f;
            double geneMoveXZSum = 0.0;
            double geneRotYSum = 0.0;

            bool inAir = false;
            float airBaseY = 0.0f;
            float airPeakDY = 0.0f;
            int64_t airStartUs = 0;
            uint32_t airTicks = 0;

            // Hitstop event tracking (driven by SetField_ACD0 + per-tick polling + CkHitStop)
            bool inHitStop = false;
            int32_t hitStopCur = 0;
            int32_t hitStopPeak = 0;
            uint32_t hitStopSetRa = 0;
            int64_t hitStopStartUs = 0;
            uint32_t hitStopTicks = 0;
            uint32_t hitStopEventsWin = 0;
            int32_t lastHsPeak = 0;
            uint32_t lastHsTicks = 0;
            double lastHsMs = 0.0;

            // Baseline comparison snapshots
            ModeSnapshot snap30{};
            ModeSnapshot snap60{};

            void EnsureLogOpenedLocked()
            {
                if (logFile || logInitAttempted)
                    return;
                logInitAttempted = true;
                logFile = std::fopen(kAuditLogPath, "w");
                if (logFile)
                {
                    std::fprintf(
                        logFile,
                        "# God Hand 60 FPS Deep Sync Audit Log v2 (real +0x430 anim, +0x41c/+0x3ac seq, per-actor motions, hitboxes, hitstop, effects)\n"
                        "# hooks=%d (loop=%d emMgr=%d gene=%d movMot=%d seq=%d setMot=%d setStp=%d null=%d addNull=%d setHs=%d ckHs=%d atk=%d atkId=%d cam=%d ev=%d dr=%d sp=%d eff=%d emit=%d esp=%d ef1=%d ef2=%d ef3=%d esp1=%d wait=%d)\n",
                        g_hookCount.load(std::memory_order_relaxed),
                        g_origGameLoop ? 1 : 0,
                        g_origEmManageMain ? 1 : 0,
                        g_origGeneUpdate ? 1 : 0,
                        g_origMoveMotion ? 1 : 0,
                        g_origMotionSeqCtr ? 1 : 0,
                        g_origSetMotionInfo ? 1 : 0,
                        g_origSetMotionStep ? 1 : 0,
                        g_origMoveByNullSpeed ? 1 : 0,
                        g_origAddNullSpeed ? 1 : 0,
                        g_origSetHitStop ? 1 : 0,
                        g_origCkHitStop ? 1 : 0,
                        g_origSetDmgCollActive ? 1 : 0,
                        g_origSetDmgCollActiveById ? 1 : 0,
                        g_origCameraUpdate ? 1 : 0,
                        g_origEventStep ? 1 : 0,
                        g_origGaugeDrain ? 1 : 0,
                        g_origSpecialSpd ? 1 : 0,
                        g_origMoveEffect ? 1 : 0,
                        g_origMoveEmitter ? 1 : 0,
                        g_origMoveEsp ? 1 : 0,
                        g_origStepObjAdvFrame ? 1 : 0,
                        g_origEspAnimStep ? 1 : 0,
                        g_origEspAnim2Step ? 1 : 0,
                        g_origEsp2fc1a0 ? 1 : 0,
                        g_origWaitObjCountdown ? 1 : 0);
                    std::fflush(logFile);
                }
            }

            void WriteLine(const char *line, bool mirrorStderr, bool flushNow = false)
            {
                std::lock_guard<std::mutex> lock(logMutex);
                EnsureLogOpenedLocked();
                if (logFile)
                {
                    std::fputs(line, logFile);
                    std::fputc('\n', logFile);
                    if (flushNow)
                        std::fflush(logFile);
                }
                if (mirrorStderr)
                {
                    std::fprintf(stderr, "%s\n", line);
                }
            }

            void ResetWindow(int64_t nowUs)
            {
                winStartUs = nowUs;
                winStartPresents = g_presentCounter.load(std::memory_order_relaxed);
                motionEventsWin = 0;
                anomalyEventsWin = 0;
                hitboxEventsWin = 0;
                pnachTicks = 0;
                logicTicks = 0;
                dtSumMs = 0.0;
                dtMinMs = 9999.0;
                dtMaxMs = 0.0;
                emMainCalls = 0;
                geneUpdateCalls = 0;
                gaugeDrainCalls = 0;
                specialSpdCalls = 0;
                camUpdateCalls = 0;
                eventStepCalls = 0;
                ckHitStopCalls = 0;
                setHitStopCalls = 0;
                setMotInfoCalls = 0;
                setMotStepCalls = 0;
                dmgCollActiveCalls = 0;
                moveEffectCalls = 0;
                moveEmitterCalls = 0;
                moveEspCalls = 0;
                esp2fc1a0Calls = 0;
                waitObjCalls = 0;
                effF1Calls = 0;
                effF1Valid = 0;
                effF1DfSum = 0.0;
                effF2Calls = 0;
                effF2Valid = 0;
                effF2DfSum = 0.0;
                effF3Calls = 0;
                effF3Valid = 0;
                effF3DfSum = 0.0;
                geneMotCalls = 0;
                geneF430Valid = 0;
                geneF430DfSum = 0.0;
                geneBldValid = 0;
                geneBldDfSum = 0.0;
                geneSeqValid = 0;
                geneSeqDfSum = 0.0;
                enemyMotCalls = 0;
                enemyF430Valid = 0;
                enemyF430DfSum = 0.0;
                enemyF430DfMax = 0.0;
                enemyBldValid = 0;
                enemyBldDfSum = 0.0;
                enemySeqValid = 0;
                enemySeqDfSum = 0.0;
                enemyMotCompCalls = 0;
                enemyFastTicksWin = 0;
                enemyMotMaxStep = 0.0f;
                motionSeqCalls = 0;
                geneNullCalls = 0;
                geneAddNullCalls = 0;
                geneNullDistSum = 0.0;
                enemyNullCalls = 0;
                enemyAddNullCalls = 0;
                enemyNullDistSum = 0.0;
                geneMoveXZSum = 0.0;
                geneRotYSum = 0.0;
                hitStopEventsWin = 0;
            }
        };

        AuditState g_audit;

        inline double ElapsedBootSec(int64_t nowUs)
        {
            if (g_audit.bootUs == 0)
                g_audit.bootUs = nowUs;
            return static_cast<double>(nowUs - g_audit.bootUs) / 1000000.0;
        }

        void FlushActorMotion(ActorTrack &a, const uint8_t *rdram, int64_t nowUs)
        {
            if (!a.active || a.ticks < 2u)
                return;
            if (g_audit.motionEventsWin >= AuditState::kMaxMotionEventsPerSec)
                return;
            ++g_audit.motionEventsWin;

            const double wallMs = static_cast<double>(nowUs - a.startUs) / 1000.0;
            const double gapMs = (a.prevMotStartUs > 0 && a.startUs > a.prevMotStartUs)
                                     ? (static_cast<double>(a.startUs - a.prevMotStartUs) / 1000.0)
                                     : 0.0;
            const double dMotC = a.validF430Ticks ? (a.dF430Sum / a.validF430Ticks) : 0.0;
            const double dMotS = (wallMs > 1.0) ? (a.dF430Sum * 1000.0 / wallMs) : 0.0;
            const double dSeqC = a.validSeqTicks ? (a.dSeqSum / a.validSeqTicks) : 0.0;
            const double dSubC = a.validSubTicks ? (a.dSubSum / a.validSubTicks) : 0.0;

            double moveXZ = 0.0;
            if (a.haveStartPos && rdram)
            {
                float ex = 0.0f, ey = 0.0f, ez = 0.0f;
                if (ReadObjPos(rdram, a.obj, ex, ey, ez))
                {
                    const float dx = ex - a.startX;
                    const float dz = ez - a.startZ;
                    moveXZ = std::sqrt(dx * dx + dz * dz);
                }
            }

            const float minSt = (a.minStep < 900.0f) ? a.minStep : 0.0f;
            const bool on60 = g_modeEnabled.load(std::memory_order_relaxed);
            char buf[512];
            std::snprintf(
                buf, sizeof(buf),
                "[60fps-motion t=%.2fs] mode=%s who=%s obj=0x%x id=0x%04x st=%u/%u/%u/%u mot=0x%x ra=0x%x stpRa=0x%x "
                "ticks=%u wall=%.1fms gap=%.1fms f430=%.1f->%.1f dMot/c=%.3f dMot/s=%.1f dSeq/c=%.3f dSub/c=%.3f "
                "step=[%.2f..%.2f] sc=%.2f comp=%u/%u bld=%.1f/%ut spd5a8=%.2f moveXZ=%.2f",
                ElapsedBootSec(nowUs),
                on60 ? "60FPS" : "30FPS",
                a.isGene ? "GENE" : "ENEMY",
                a.obj,
                static_cast<unsigned>(a.objId),
                static_cast<unsigned>(a.st2f4),
                static_cast<unsigned>(a.st2f5),
                static_cast<unsigned>(a.st2f6),
                static_cast<unsigned>(a.st2f7),
                a.motPtr,
                a.setMotRa,
                a.setStepRa,
                a.ticks,
                wallMs,
                gapMs,
                a.startF430,
                a.lastF430,
                dMotC,
                dMotS,
                dSeqC,
                dSubC,
                minSt,
                a.maxStep,
                a.maxScale,
                a.compTicks,
                a.ticks,
                a.bldMax,
                a.bldTicks,
                a.lastSpd5a8,
                moveXZ);
            g_audit.WriteLine(buf, false, false);
        }

        void BeginActorMotion(ActorTrack &a, const uint8_t *rdram, uint32_t obj, bool isGene,
                              uint32_t motPtr, uint32_t setMotRa, int64_t nowUs)
        {
            if (a.active && a.ticks >= 2u)
                FlushActorMotion(a, rdram, nowUs);

            const int64_t prevStart = a.active ? a.startUs : a.prevMotStartUs;
            const uint32_t prevMot = a.active ? a.motPtr : a.prevMotPtr;
            const uint32_t prevStepRa = a.setStepRa;
            const float prevSetStepArg = a.lastSetStepArg;
            const bool prevStepHalved = a.stepWasHalvedByEmMgr;
            const float prevEmMgrStep = a.emMgrStepVal;

            a = ActorTrack{};
            a.obj = obj;
            a.isGene = isGene;
            a.active = true;
            a.motPtr = motPtr;
            a.setMotRa = setMotRa;
            a.setStepRa = prevStepRa;
            a.lastSetStepArg = prevSetStepArg;
            a.stepWasHalvedByEmMgr = prevStepHalved;
            a.emMgrStepVal = prevEmMgrStep;
            a.startUs = nowUs;
            a.lastSeenUs = nowUs;
            a.prevMotStartUs = prevStart;
            a.prevMotPtr = prevMot;
            if (rdram && ValidRdramRange(obj, 0x5b0u))
            {
                a.objId = ReadU16(rdram, obj + 0x2feu);
                a.st2f4 = ReadU8(rdram, obj + 0x2f4u);
                a.st2f5 = ReadU8(rdram, obj + 0x2f5u);
                a.st2f6 = ReadU8(rdram, obj + 0x2f6u);
                a.st2f7 = ReadU8(rdram, obj + 0x2f7u);
                a.startF430 = ReadF32(rdram, obj + 0x430u);
                a.lastF430 = a.startF430;
                a.bldMax = ReadF32(rdram, obj + 0x43cu);
                a.lastSpd5a8 = ReadF32(rdram, obj + 0x5a8u);
                a.haveStartPos = ReadObjPos(rdram, obj, a.startX, a.startY, a.startZ);
            }
        }

        void UpdateHitStopState(int32_t hs, int64_t nowUs, uint32_t setRa)
        {
            if (hs < 0 || hs > 1000)
                return;
            g_audit.hitStopCur = hs;
            if (!g_audit.inHitStop && hs > 0)
            {
                g_audit.inHitStop = true;
                g_audit.hitStopPeak = hs;
                g_audit.hitStopSetRa = setRa;
                g_audit.hitStopStartUs = nowUs;
                g_audit.hitStopTicks = 1u;
            }
            else if (g_audit.inHitStop)
            {
                if (hs > 0)
                {
                    if (hs > g_audit.hitStopPeak)
                        g_audit.hitStopPeak = hs;
                    if (setRa != 0u && g_audit.hitStopSetRa == 0u)
                        g_audit.hitStopSetRa = setRa;
                    ++g_audit.hitStopTicks;
                }
                else
                {
                    const double ms = static_cast<double>(nowUs - g_audit.hitStopStartUs) / 1000.0;
                    g_audit.lastHsPeak = g_audit.hitStopPeak;
                    g_audit.lastHsTicks = g_audit.hitStopTicks;
                    g_audit.lastHsMs = ms;
                    ++g_audit.hitStopEventsWin;
                    char evBuf[256];
                    std::snprintf(
                        evBuf, sizeof(evBuf),
                        "[60fps-event] HITSTOP t=%.2fs mode=%s(div=%u) peak_val=%d ticks=%u wall_ms=%.1f ra=0x%x",
                        ElapsedBootSec(nowUs),
                        g_modeEnabled.load(std::memory_order_relaxed) ? "60FPS" : "30FPS",
                        static_cast<unsigned>(g_audit.lastDiv),
                        g_audit.hitStopPeak,
                        g_audit.hitStopTicks,
                        ms,
                        g_audit.hitStopSetRa);
                    g_audit.WriteLine(evBuf, true, false);
                    g_audit.inHitStop = false;
                }
            }
        }

        void EmitComparisonIfReady()
        {
            if (!g_audit.snap30.valid || !g_audit.snap60.valid)
                return;
            const auto &s30 = g_audit.snap30;
            const auto &s60 = g_audit.snap60;
            auto ratio = [](double a, double b) -> double {
                return (b > 1e-6) ? (a / b) : 0.0;
            };
            char buf[960];
            std::snprintf(
                buf, sizeof(buf),
                "[60fps-compare] ratio(60/30) [1.00x=ideal]: pnach=%.2fx (%.1f/%.1fHz) logic=%.2fx (%.1f/%.1fHz) "
                "geneMot/s=%.2fx (%.2f/%.2f) geneSeq/s=%.2fx (%.2f/%.2f) "
                "enemyMot/s=%.2fx (%.2f/%.2f) enemySeq/s=%.2fx (%.2f/%.2f) "
                "effF1/s=%.2fx (%.1f/%.1f) effF2/s=%.2fx (%.1f/%.1f) effF3/s=%.2fx (%.1f/%.1f) "
                "cam/s=%.2fx glob=(%.2f/%.2f) geneSpd=(%.2f/%.2f) emSpd=(%.2f/%.2f)",
                ratio(s60.pnachHz, s30.pnachHz), s60.pnachHz, s30.pnachHz,
                ratio(s60.logicHz, s30.logicHz), s60.logicHz, s30.logicHz,
                ratio(s60.geneMotPerSec, s30.geneMotPerSec), s60.geneMotPerSec, s30.geneMotPerSec,
                ratio(s60.geneSeqPerSec, s30.geneSeqPerSec), s60.geneSeqPerSec, s30.geneSeqPerSec,
                ratio(s60.enemyMotPerSec, s30.enemyMotPerSec), s60.enemyMotPerSec, s30.enemyMotPerSec,
                ratio(s60.enemySeqPerSec, s30.enemySeqPerSec), s60.enemySeqPerSec, s30.enemySeqPerSec,
                ratio(s60.effF1PerSec, s30.effF1PerSec), s60.effF1PerSec, s30.effF1PerSec,
                ratio(s60.effF2PerSec, s30.effF2PerSec), s60.effF2PerSec, s30.effF2PerSec,
                ratio(s60.effF3PerSec, s30.effF3PerSec), s60.effF3PerSec, s30.effF3PerSec,
                ratio(s60.camCallsPerSec, s30.camCallsPerSec),
                s60.globalSpd, s30.globalSpd,
                s60.geneSpd5dc, s30.geneSpd5dc,
                s60.enemySpd548, s30.enemySpd548);
            g_audit.WriteLine(buf, true, true);
        }

        void FlushWindowIfDue(int64_t nowUs)
        {
            if (g_audit.bootUs == 0)
                g_audit.bootUs = nowUs;
            if (g_audit.winStartUs == 0)
            {
                g_audit.ResetWindow(nowUs);
                return;
            }
            const int64_t elapsedUs = nowUs - g_audit.winStartUs;
            if (elapsedUs < 1000000LL)
                return;

            const double sec = static_cast<double>(elapsedUs) / 1000000.0;
            const double tSec = static_cast<double>(nowUs - g_audit.bootUs) / 1000000.0;
            const uint64_t curPresents = g_presentCounter.load(std::memory_order_relaxed);
            const double presentHz = static_cast<double>(curPresents - g_audit.winStartPresents) / sec;
            const double pnachHz = static_cast<double>(g_audit.pnachTicks) / sec;
            const double logicHz = static_cast<double>(g_audit.logicTicks) / sec;
            const double avgDt = g_audit.pnachTicks ? (g_audit.dtSumMs / g_audit.pnachTicks) : 0.0;
            const double minDt = g_audit.pnachTicks ? g_audit.dtMinMs : 0.0;

            // Real animation frame deltas (+0x430) and sequence script deltas (+0x41c)
            const double geneMotPerCall =
                g_audit.geneF430Valid ? (g_audit.geneF430DfSum / g_audit.geneF430Valid) : 0.0;
            const double geneMotPerSec = geneMotPerCall * logicHz;
            const double geneSeqPerCall =
                g_audit.geneSeqValid ? (g_audit.geneSeqDfSum / g_audit.geneSeqValid) : 0.0;
            const double geneSeqPerSec = geneSeqPerCall * logicHz;
            const double geneBldPerCall =
                g_audit.geneBldValid ? (g_audit.geneBldDfSum / g_audit.geneBldValid) : 0.0;

            const double enemyMotPerCall =
                g_audit.enemyF430Valid ? (g_audit.enemyF430DfSum / g_audit.enemyF430Valid) : 0.0;
            const double enemyMotPerSec = enemyMotPerCall * logicHz;
            const double enemySeqPerCall =
                g_audit.enemySeqValid ? (g_audit.enemySeqDfSum / g_audit.enemySeqValid) : 0.0;
            const double enemySeqPerSec = enemySeqPerCall * logicHz;

            const double effF1PerCall =
                g_audit.effF1Valid ? (g_audit.effF1DfSum / g_audit.effF1Valid) : 0.0;
            const double effF1PerSec = effF1PerCall * logicHz;
            const double effF2PerCall =
                g_audit.effF2Valid ? (g_audit.effF2DfSum / g_audit.effF2Valid) : 0.0;
            const double effF2PerSec = effF2PerCall * logicHz;
            const double effF3PerCall =
                g_audit.effF3Valid ? (g_audit.effF3DfSum / g_audit.effF3Valid) : 0.0;
            const double effF3PerSec = effF3PerCall * logicHz;

            const double geneNullPerSec = g_audit.geneNullDistSum / sec;
            const double enemyNullPerSec = g_audit.enemyNullDistSum / sec;
            const double geneMoveXZPerSec = g_audit.geneMoveXZSum / sec;
            const double geneRotYPerSec = g_audit.geneRotYSum / sec;
            const double camHz = static_cast<double>(g_audit.camUpdateCalls) / sec;

            const bool on60 = g_modeEnabled.load(std::memory_order_relaxed);
            const int patches = g_speedPatches.load(std::memory_order_relaxed);

            const int cpu8Mhz = ReadCpuCurMhz(8);
            const int cpu4Mhz = ReadCpuCurMhz(4);

            char buf[1536];
            std::snprintf(
                buf, sizeof(buf),
                "[60fps-audit t=%.1fs] mode=%s(p=%d/%d div=%u glob=%.3f) "
                "pnach=%.1f/s(dt=%.1f/%.1f/%.1fms) logic=%.1f/s pres=%.1f/s cpu(8=%d,4=%dMHz) | "
                "gene(ptr=0x%x mot=0x%x spd5dc=%.2f spd5a8=%.2f calls=%u/s sc=%.2f st=%.2f f430/c=%.3f f430/s=%.1f seq/c=%.3f bld/c=%.3f null=%u/%u(%.2f/s) posXZ=%.2f/s rotY=%.2f/s) | "
                "enemy(n=%u spd548=%.2f calls=%u/s comp=%u/s fast=%u sc=%.2f st=%.2f maxSt=%.2f f430/c=%.3f maxDf=%.3f f430/s=%.1f seq/c=%.3f null=%u/%u(%.2f/s)) | "
                "eff(mv=%u emit=%u esp=%u f1=%u(%.2f/c %.1f/s) f2=%u(%.2f/c %.1f/s) f3=%u(%.2f/c %.1f/s) c1=%u wt=%u) | "
                "hs(cur=%d set=%u ck=%u ev=%u last=%d/%ut/%.0fms) atk=%u setM=%u setS=%u cam=%.1f/s hits(g=%u em=%u dr=%u sp=%u)",
                tSec,
                on60 ? "60FPS" : "30FPS",
                patches,
                kExpectedSpeedPatches,
                static_cast<unsigned>(g_audit.lastDiv),
                g_audit.lastGlobalSpd,
                pnachHz, minDt, avgDt, g_audit.dtMaxMs,
                logicHz,
                presentHz,
                cpu8Mhz,
                cpu4Mhz,
                g_audit.lastPlayerPtr,
                g_audit.geneLastMotPtr,
                g_audit.lastGeneSpd5dc,
                g_audit.lastGeneSpd5a8,
                static_cast<unsigned>(std::lround(g_audit.geneMotCalls / sec)),
                g_audit.geneMotLastScale,
                g_audit.geneMotLastStep,
                geneMotPerCall,
                geneMotPerSec,
                geneSeqPerCall,
                geneBldPerCall,
                g_audit.geneNullCalls,
                g_audit.geneAddNullCalls,
                geneNullPerSec,
                geneMoveXZPerSec,
                geneRotYPerSec,
                g_audit.activeEnemyCount,
                g_audit.lastEnemySpd548,
                static_cast<unsigned>(std::lround(g_audit.enemyMotCalls / sec)),
                static_cast<unsigned>(std::lround(g_audit.enemyMotCompCalls / sec)),
                g_audit.enemyFastTicksWin,
                g_audit.enemyMotLastScale,
                g_audit.enemyMotLastStep,
                g_audit.enemyMotMaxStep,
                enemyMotPerCall,
                g_audit.enemyF430DfMax,
                enemyMotPerSec,
                enemySeqPerCall,
                g_audit.enemyNullCalls,
                g_audit.enemyAddNullCalls,
                enemyNullPerSec,
                g_audit.moveEffectCalls,
                g_audit.moveEmitterCalls,
                g_audit.moveEspCalls,
                g_audit.effF1Calls, effF1PerCall, effF1PerSec,
                g_audit.effF2Calls, effF2PerCall, effF2PerSec,
                g_audit.effF3Calls, effF3PerCall, effF3PerSec,
                g_audit.esp2fc1a0Calls,
                g_audit.waitObjCalls,
                g_audit.hitStopCur,
                g_audit.setHitStopCalls,
                g_audit.ckHitStopCalls,
                g_audit.hitStopEventsWin,
                g_audit.lastHsPeak,
                g_audit.lastHsTicks,
                g_audit.lastHsMs,
                g_audit.dmgCollActiveCalls,
                g_audit.setMotInfoCalls,
                g_audit.setMotStepCalls,
                camHz,
                g_audit.geneUpdateCalls,
                g_audit.emMainCalls,
                g_audit.gaugeDrainCalls,
                g_audit.specialSpdCalls);

            const bool mirror = (g_audit.winSummaryIdx % 2u) == 0u;
            g_audit.WriteLine(buf, mirror, true);
            ++g_audit.winSummaryIdx;

            if (g_audit.geneF430Valid >= 5u && g_audit.lastPlayerPtr != 0u)
            {
                ModeSnapshot cur{};
                cur.valid = true;
                cur.pnachHz = pnachHz;
                cur.logicHz = logicHz;
                cur.geneMotPerSec = geneMotPerSec;
                cur.geneMotPerCall = geneMotPerCall;
                cur.geneSeqPerSec = geneSeqPerSec;
                cur.enemyMotPerSec = enemyMotPerSec;
                cur.enemyMotPerCall = enemyMotPerCall;
                cur.enemySeqPerSec = enemySeqPerSec;
                cur.effF1PerSec = effF1PerSec;
                cur.effF2PerSec = effF2PerSec;
                cur.effF3PerSec = effF3PerSec;
                cur.genePosXZPerSec = geneMoveXZPerSec;
                cur.camCallsPerSec = camHz;
                cur.globalSpd = g_audit.lastGlobalSpd;
                cur.geneSpd5dc = g_audit.lastGeneSpd5dc;
                cur.enemySpd548 = g_audit.lastEnemySpd548;

                if (!on60 && g_audit.lastDiv == 2u)
                    g_audit.snap30 = cur;
                else if (on60 && g_audit.lastDiv == 1u)
                    g_audit.snap60 = cur;
            }

            g_audit.ResetWindow(nowUs);
        }

        void SamplePlayerState(const uint8_t *rdram, int64_t nowUs)
        {
            if (!rdram)
                return;
            g_audit.lastDiv = ReadU8(rdram, kAddrFrameDivider);
            g_audit.lastGlobalSpd = ReadF32(rdram, kAddrGlobalSpeed);
            const uint32_t plPtr = ReadU32(rdram, kAddrPlayerPtr);
            g_audit.lastPlayerPtr = plPtr;

            // Poll hitstop counter directly each logic tick if we know cDamageManage*
            if (g_audit.lastDmgMgrPtr != 0u && ValidRdramRange(g_audit.lastDmgMgrPtr, 0xace0u))
            {
                const int32_t hs = ReadI32(rdram, g_audit.lastDmgMgrPtr + 0xacd0u);
                if (g_audit.inHitStop || hs > 0)
                    UpdateHitStopState(hs, nowUs, 0u);
            }

            if (!ValidRdramRange(plPtr, 0x600u))
            {
                g_audit.havePrevPos = false;
                g_audit.inAir = false;
                return;
            }

            g_audit.lastGeneSpd5dc = ReadF32(rdram, plPtr + 0x5dcu);
            g_audit.lastGeneSpd5a8 = ReadF32(rdram, plPtr + 0x5a8u);

            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (!ReadObjPos(rdram, plPtr, x, y, z))
                return;

            const float rotY = ReadF32(rdram, plPtr + 0x104u);
            if (g_audit.havePrevPos)
            {
                const float dx = x - g_audit.prevX;
                const float dz = z - g_audit.prevZ;
                const float dXZ = std::sqrt(dx * dx + dz * dz);
                if (dXZ < 50.0f)
                    g_audit.geneMoveXZSum += dXZ;

                float dRot = std::fabs(rotY - g_audit.prevRotY);
                if (dRot > 3.14159265f && dRot < 6.2831853f)
                    dRot = 6.2831853f - dRot;
                if (dRot < 2.0f)
                    g_audit.geneRotYSum += dRot;

                const float dy = y - g_audit.prevY;
                if (!g_audit.inAir && dy > 0.35f && dy < 40.0f)
                {
                    g_audit.inAir = true;
                    g_audit.airBaseY = g_audit.prevY;
                    g_audit.airPeakDY = y - g_audit.airBaseY;
                    g_audit.airStartUs = nowUs;
                    g_audit.airTicks = 1u;
                }
                else if (g_audit.inAir)
                {
                    ++g_audit.airTicks;
                    const float relY = y - g_audit.airBaseY;
                    if (relY > g_audit.airPeakDY)
                        g_audit.airPeakDY = relY;
                    if (relY <= 0.1f || g_audit.airTicks > 300u)
                    {
                        if (g_audit.airPeakDY >= 1.5f && g_audit.airTicks >= 4u)
                        {
                            const double airMs = static_cast<double>(nowUs - g_audit.airStartUs) / 1000.0;
                            char evBuf[256];
                            std::snprintf(
                                evBuf, sizeof(evBuf),
                                "[60fps-event] AIR_ARC t=%.2fs mode=%s(div=%u) peakDY=%.2f ticks=%u wall_ms=%.1f",
                                ElapsedBootSec(nowUs),
                                g_modeEnabled.load(std::memory_order_relaxed) ? "60FPS" : "30FPS",
                                static_cast<unsigned>(g_audit.lastDiv),
                                g_audit.airPeakDY,
                                g_audit.airTicks,
                                airMs);
                            g_audit.WriteLine(evBuf, true, false);
                        }
                        g_audit.inAir = false;
                    }
                }
            }
            g_audit.prevX = x;
            g_audit.prevY = y;
            g_audit.prevZ = z;
            g_audit.prevRotY = rotY;
            g_audit.havePrevPos = true;
        }

        // ---- Dispatch-table hook wrappers -----------------------------------

        void HookGameLoop(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.logicTicks;
            ++g_parityTick;

            // 60 FPS God Roulette timer parity:
            // When the God Roulette opens (0x1f71f0), it registers a type==3 countdown unit in
            // cActionButtonManage (0x00568288: 8 inline slots at +0x104 stride 0x44, plus active
            // linked list at +0xf4) starting at unit+0x32 = 45 (0x2d). cActionButtonManage is called
            // via direct MIPS jal (bypassing table hooks), so at 60 Hz it would otherwise expire in
            // 0.75s instead of 1.50s. On odd ticks in 60 FPS mode, pre-increment (+1) and revert in
            // an RAII destructor if untouched so it counts down at exact 30 Hz (1.00x) speed!
            struct RouletteActionTimerGuard
            {
                uint8_t *mem = nullptr;
                uint32_t addrs[16]{};
                uint16_t prevVals[16]{};
                int count = 0;

                RouletteActionTimerGuard(uint8_t *r, bool active) : mem(r)
                {
                    if (!active || !mem)
                        return;
                    constexpr uint32_t kActionBtnMgr = 0x00568288u;
                    auto trackUnit = [&](uint32_t u) {
                        if (count >= 16 || !ValidRdramRange(u, 0x44u))
                            return;
                        for (int i = 0; i < count; ++i)
                        {
                            if (addrs[i] == u)
                                return;
                        }
                        if (ReadU32(mem, u + 0x24u) != 3u)
                            return;
                        const uint16_t rem = ReadU16(mem, u + 0x32u);
                        if (rem >= 1u && rem <= 1000u)
                        {
                            addrs[count] = u;
                            prevVals[count] = rem;
                            ++count;
                            WriteU16(mem, u + 0x32u, static_cast<uint16_t>(rem + 1u));
                        }
                    };
                    for (uint32_t i = 0u; i < 8u; ++i)
                        trackUnit(kActionBtnMgr + 0x104u + i * 0x44u);
                    // kActionBtnMgr + 0xf4 is the embedded head sentinel node itself; its next pointer is at +0x04 (+0xf8).
                    uint32_t node = ReadU32(mem, kActionBtnMgr + 0xf8u);
                    for (int guard = 0; guard < 16 && ValidRdramRange(node, 0x44u); ++guard)
                    {
                        trackUnit(node);
                        const uint32_t next = ReadU32(mem, node + 0x04u);
                        if (next == 0u || next == node)
                            break;
                        node = next;
                    }
                }

                ~RouletteActionTimerGuard()
                {
                    if (!mem)
                        return;
                    for (int i = 0; i < count; ++i)
                    {
                        if (ReadU16(mem, addrs[i] + 0x32u) == static_cast<uint16_t>(prevVals[i] + 1u))
                            WriteU16(mem, addrs[i] + 0x32u, prevVals[i]);
                    }
                }
            } rouletteTimerGuard(rdram, IsSixtyFpsActive(rdram) && IsOddParityTick());

            if (g_origGameLoop)
                g_origGameLoop(rdram, ctx, runtime);
        }

        bool ShouldCompensateEnemyMotion(const uint8_t *rdram, uint32_t obj, bool isGene, float stepVal)
        {
            if (isGene || !rdram || obj == 0u)
                return false;
            if (!g_modeEnabled.load(std::memory_order_relaxed))
                return false;
            if (g_speedPatches.load(std::memory_order_relaxed) < kExpectedSpeedPatches)
                return false;
            if (ReadU8(rdram, kAddrFrameDivider) != 1u)
                return false;
            if (g_audit.enemyCompObj == obj)
                return false;
            // Hard ceiling: never double an unhalved step (e.g. 1.0f copied from player->0x5a8
            // in synchronized-action states 0x25c1d0..0x25e248, 0x2808e0, 0x282bc8, 0x1c80b0).
            const float absStep = std::fabs(stepVal);
            if (absStep <= 0.0001f || absStep > 0.55f)
                return false;

            if (g_audit.IsActiveEnemy(obj))
            {
                // Only 2.0x-compensate when obj+0x444 was actually halved by cEmManage
                // (ra == 0x290590 or 0x292f50(cEmManage) using patched cEmManage +0x548 = 0.5f).
                // If an enemy just spawned (stepVal == 1.0f before cEmManage ran) or an enemy state
                // explicitly called SetMotionStep directly (e.g. ra == 0x25c204 -> 1.0f / 0.7f), do NOT
                // double it, preventing 2.0x / 1.4x enemy animation speed spikes.
                for (uint32_t i = 0; i < AuditState::kMaxActors; ++i)
                {
                    const ActorTrack &a = g_audit.actors[i];
                    if (a.obj == obj)
                    {
                        if (a.stepWasHalvedByEmMgr)
                            return std::fabs(absStep - std::fabs(a.emMgrStepVal)) < 0.002f;
                        if (a.setStepRa != 0u)
                            return false;
                        break;
                    }
                }
                // Fallback before first SetMotionStep is observed: only compensate clearly
                // halved steps (<= 0.505f), never unscaled 1.0f / 0.7f steps.
                return absStep <= 0.505f;
            }

            // Non-enemy interactive objects (cOmWeapon ground poles/lamps/sticks/weapons, chests,
            // levers, doors, props): cOmWeapon::move (0x1c98c4) and other cOm* classes load
            // obj+0x5a8 from func_00292F50(cEmManage) = cEmManage+0x548 * globalSpd = 0.5f at 60 FPS.
            // When PlayMotion (0x2a8578) starts a motion (such as cPl 0x1151c8 playing pl00.dat->0x900
            // on a pulled ground pole), it copies obj+0x5a8 (0.5f) into obj+0x444; moveMotion (0x157c18)
            // then multiplies by 0.5f AGAIN for frameDivider == 1 -> 0.25f/tick (half speed), leaving
            // pulled poles stuck in frames 0..39 while Gene finishes frame 78 and snaps them to his hand!
            // Compensate 2.0x when obj+0x444 matches obj+0x5a8 AND equals the patched cEmManage speed.
            if (!ValidRdramRange(obj, 0x5b0u))
                return false;
            const float emMgrSpd548 = ReadF32(rdram, kAddrEmManageSpeed548);
            if (emMgrSpd548 < 0.45f || emMgrSpd548 > 0.55f)
                return false;
            const float globSpd = ReadF32(rdram, kAddrGlobalSpeed);
            const float expectedHalved = emMgrSpd548 * globSpd;
            const float spd5a8 = ReadF32(rdram, obj + 0x5a8u);
            if (spd5a8 <= 0.0001f || std::fabs(absStep - spd5a8) >= 0.002f)
                return false;
            if (std::fabs(spd5a8 - expectedHalved) < 0.002f)
                return true;
            // Some cOm* objects (0x1aa1dc, 0x1adc5c) multiply 0x292f50(cEmManage) by globalSpd a second time.
            if (globSpd < 0.99f && globSpd > 0.01f &&
                std::fabs(spd5a8 - expectedHalved * globSpd) < 0.002f)
                return true;
            return false;
        }

        void HookSetMotionInfo(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t ra = ReadCtxRa(ctx);
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && obj == plPtr);
            const bool trackActor = isGene || g_audit.IsActiveEnemy(obj);
            ++g_audit.setMotInfoCalls;

            if (g_origSetMotionInfo)
                g_origSetMotionInfo(rdram, ctx, runtime);

            // Fix God Hand's native 60 FPS double-blend bug:
            // Whenever frameDivider == 1 (60 FPS, whether enabled via Quick Menu or restored from a
            // 60 FPS Quick Save!), setMotionInfo doubles obj+0x438 & obj+0x43c (7.0->14.0 on attacks,
            // 10.0->20.0 on idle/run, 3.0->6.0 on dodges), while moveMotion ALSO halves the blend
            // decrement to 0.50/tick — causing 2x-3x overly long cross-fade blends (383ms vs 133ms
            // on Sq-1, 667ms vs 333ms on Idle->Run) so rapid Square punches chain before finishing
            // their blend and sprint arms lag. Halving obj+0x438 & obj+0x43c restores exact 1.00x
            // 30fps blend parity!
            if (rdram && ReadU8(rdram, kAddrFrameDivider) == 1u &&
                ValidRdramRange(obj, 0x450u))
            {
                const float bldCur = ReadF32(rdram, obj + 0x438u);
                const float bldMax = ReadF32(rdram, obj + 0x43cu);
                if (bldMax > 0.01f && bldMax < 120.0f && bldCur > 0.01f && bldCur <= bldMax + 0.01f)
                {
                    WriteF32(rdram, obj + 0x438u, bldCur * 0.5f);
                    WriteF32(rdram, obj + 0x43cu, bldMax * 0.5f);
                }
            }

            if (trackActor && rdram && ValidRdramRange(obj, 0x450u))
            {
                const int64_t nowUs = NowMonotonicUs();
                const uint32_t motPtr = ReadU32(rdram, obj + 0x428u);
                if (ActorTrack *a = g_audit.FindOrAllocActor(obj, nowUs))
                {
                    BeginActorMotion(*a, rdram, obj, isGene, motPtr, ra, nowUs);
                }
            }
        }

        void HookSetMotionStep(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t ra = ReadCtxRa(ctx);
            const float stepArg = ReadCtxF12(ctx);
            ++g_audit.setMotStepCalls;

            if (g_origSetMotionStep)
                g_origSetMotionStep(rdram, ctx, runtime);

            if (obj != 0u)
            {
                const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
                const bool isGene = (plPtr != 0u && obj == plPtr);
                const bool isEmMgrCaller = (!isGene && IsEmMgrHalvedSetStepRa(ra));
                if (isGene || ra == 0x00290590u || g_audit.IsActiveEnemy(obj))
                {
                    if (ActorTrack *a = g_audit.FindOrAllocActor(obj, NowMonotonicUs()))
                    {
                        a->setStepRa = ra;
                        a->lastSetStepArg = stepArg;
                        if (!isGene)
                        {
                            if (isEmMgrCaller && std::fabs(stepArg) <= 0.55f &&
                                g_modeEnabled.load(std::memory_order_relaxed) &&
                                g_speedPatches.load(std::memory_order_relaxed) >= kExpectedSpeedPatches)
                            {
                                a->stepWasHalvedByEmMgr = true;
                                a->emMgrStepVal = stepArg;
                            }
                            else
                            {
                                a->stepWasHalvedByEmMgr = false;
                                a->emMgrStepVal = 0.0f;
                            }
                        }
                    }
                }
            }
        }

        void HookMoveMotion(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t ra = ReadCtxRa(ctx);
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && obj == plPtr);
            const bool validObj = (rdram && ValidRdramRange(obj, 0x5b0u));

            // Verified offsets from moveMotion_0x157c18 & Motion_seq_ctr_0x2c7fd0:
            //   +0x428 = u32 motPtr/id
            //   +0x430 = f32 REAL animation frame cursor
            //   +0x438 = f32 blend countdown timer, +0x43c = f32 blend max
            //   +0x440 = f32 motScale, +0x444 = f32 motStep
            //   +0x41c = f32 Motion_seq_ctr primary sequence cursor
            //   +0x3ac = f32 Motion_seq_ctr sub-sequence/hitbox/effect cursor
            const uint32_t motPtrBefore = validObj ? ReadU32(rdram, obj + 0x428u) : 0u;
            const float f430Before = validObj ? ReadF32(rdram, obj + 0x430u) : 0.0f;
            const float bldBefore = validObj ? ReadF32(rdram, obj + 0x438u) : 0.0f;
            const float seqBefore = validObj ? ReadF32(rdram, obj + 0x41cu) : 0.0f;
            const float subBefore = validObj ? ReadF32(rdram, obj + 0x3acu) : 0.0f;
            const float scaleVal = validObj ? ReadF32(rdram, obj + 0x440u) : 0.0f;
            const float stepVal = validObj ? ReadF32(rdram, obj + 0x444u) : 0.0f;

            // Guarded 2.0x enemy compensation: only doubles obj+0x444 when cEmManage_Main
            // (0x290590) actually halved it via patched cEmManage+0x548 = 0.5f.
            const bool compEnemy = validObj && ShouldCompensateEnemyMotion(rdram, obj, isGene, stepVal);
            const uint32_t prevCompObj = g_audit.enemyCompObj;
            float compStep = stepVal;
            if (compEnemy)
            {
                compStep = stepVal * 2.0f;
                WriteF32(rdram, obj + 0x444u, compStep);
                g_audit.enemyCompObj = obj;
                ++g_audit.enemyMotCompCalls;
            }

            if (g_origMoveMotion)
                g_origMoveMotion(rdram, ctx, runtime);

            if (compEnemy)
            {
                g_audit.enemyCompObj = prevCompObj;
                if (ReadF32(rdram, obj + 0x444u) == compStep)
                    WriteF32(rdram, obj + 0x444u, stepVal);
            }

            if (!validObj)
                return;

            const uint32_t motPtrAfter = ReadU32(rdram, obj + 0x428u);
            const float f430After = ReadF32(rdram, obj + 0x430u);
            const float bldAfter = ReadF32(rdram, obj + 0x438u);
            const float seqAfter = ReadF32(rdram, obj + 0x41cu);
            const float subAfter = ReadF32(rdram, obj + 0x3acu);

            const float df430 = f430After - f430Before;
            const float dBld = std::fabs(bldAfter - bldBefore);
            const float dSeq = seqAfter - seqBefore;
            const float dSub = subAfter - subBefore;

            const bool validF430 = (df430 > 0.0001f && df430 < 10.0f);
            const bool validBld = (dBld > 0.0001f && dBld < 10.0f);
            const bool validSeq = (dSeq > 0.0001f && dSeq < 10.0f);
            const bool validSub = (dSub > 0.0001f && dSub < 10.0f);

            const bool isTrackedEnemy = (!isGene && g_audit.IsActiveEnemy(obj));

            if (isGene)
            {
                ++g_audit.geneMotCalls;
                g_audit.geneMotLastScale = scaleVal;
                g_audit.geneMotLastStep = stepVal;
                g_audit.geneMotLastFrame = f430After;
                g_audit.geneLastMotPtr = motPtrAfter;
                if (validF430)
                {
                    g_audit.geneF430DfSum += df430;
                    ++g_audit.geneF430Valid;
                }
                if (validBld)
                {
                    g_audit.geneBldDfSum += dBld;
                    ++g_audit.geneBldValid;
                }
                if (validSeq)
                {
                    g_audit.geneSeqDfSum += dSeq;
                    ++g_audit.geneSeqValid;
                }
            }
            else
            {
                ++g_audit.enemyMotCalls;
                g_audit.enemyMotLastScale = scaleVal;
                g_audit.enemyMotLastStep = stepVal;
                if (stepVal > g_audit.enemyMotMaxStep)
                    g_audit.enemyMotMaxStep = stepVal;
                if (validF430)
                {
                    g_audit.enemyF430DfSum += df430;
                    ++g_audit.enemyF430Valid;
                    if (df430 > g_audit.enemyF430DfMax)
                        g_audit.enemyF430DfMax = df430;
                }
                if (validBld)
                {
                    g_audit.enemyBldDfSum += dBld;
                    ++g_audit.enemyBldValid;
                }
                if (validSeq)
                {
                    g_audit.enemySeqDfSum += dSeq;
                    ++g_audit.enemySeqValid;
                }
            }

            // Per-actor motion tracking + anomaly detection (for Gene and active enemies/demons)
            if (isGene || isTrackedEnemy)
            {
                const int64_t nowUs = NowMonotonicUs();
                if (ActorTrack *a = g_audit.FindOrAllocActor(obj, nowUs))
                {
                    if (!a->active || (motPtrBefore != 0u && a->motPtr != motPtrBefore))
                    {
                        BeginActorMotion(*a, rdram, obj, isGene, motPtrBefore, ra, nowUs);
                    }
                    a->lastSeenUs = nowUs;
                    ++a->ticks;
                    if (compEnemy)
                        ++a->compTicks;
                    if (stepVal < a->minStep)
                        a->minStep = stepVal;
                    if (stepVal > a->maxStep)
                        a->maxStep = stepVal;
                    if (scaleVal > a->maxScale)
                        a->maxScale = scaleVal;
                    a->lastF430 = f430After;
                    a->lastSpd5a8 = ReadF32(rdram, obj + 0x5a8u);
                    if (validF430)
                    {
                        a->dF430Sum += df430;
                        ++a->validF430Ticks;
                    }
                    if (validSeq)
                    {
                        a->dSeqSum += dSeq;
                        ++a->validSeqTicks;
                    }
                    if (validSub)
                    {
                        a->dSubSum += dSub;
                        ++a->validSubTicks;
                    }
                    if (validBld)
                        ++a->bldTicks;

                    // Detect 60 FPS motion speed anomalies (real +0x430 advancing >1.2x or <0.75x expected 0.50*scale!)
                    if (g_modeEnabled.load(std::memory_order_relaxed) &&
                        ReadU8(rdram, kAddrFrameDivider) == 1u &&
                        validF430 && scaleVal > 0.05f)
                    {
                        const float expected60 = 0.5f * scaleVal;
                        const float ratio = df430 / expected60; // 1.00 = exact 30fps parity; 2.00 = double speed!
                        if (!isGene && ratio > 1.15f)
                            ++g_audit.enemyFastTicksWin;

                        if ((ratio > 1.20f || ratio < 0.70f) &&
                            g_audit.anomalyEventsWin < AuditState::kMaxAnomalyEventsPerSec)
                        {
                            const int bucket = static_cast<int>(std::lround(ratio * 10.0f));
                            if (a->lastAnomMot != motPtrBefore || a->lastAnomBucket != bucket)
                            {
                                a->lastAnomMot = motPtrBefore;
                                a->lastAnomBucket = bucket;
                                ++g_audit.anomalyEventsWin;
                                char abuf[512];
                                std::snprintf(
                                    abuf, sizeof(abuf),
                                    "[60fps-anomaly t=%.2fs] who=%s obj=0x%x id=0x%04x st=%u/%u/%u/%u mot=0x%x "
                                    "step_in=%.3f comp=%d sc=%.2f glob=%.2f df430=%.3f (mult=%.2fx) "
                                    "df41c=%.3f df3ac=%.3f spd5a8=%.3f setMotRa=0x%x setStpRa=0x%x movRa=0x%x",
                                    ElapsedBootSec(nowUs),
                                    isGene ? "GENE" : "ENEMY",
                                    obj,
                                    static_cast<unsigned>(a->objId),
                                    static_cast<unsigned>(ReadU8(rdram, obj + 0x2f4u)),
                                    static_cast<unsigned>(ReadU8(rdram, obj + 0x2f5u)),
                                    static_cast<unsigned>(ReadU8(rdram, obj + 0x2f6u)),
                                    static_cast<unsigned>(ReadU8(rdram, obj + 0x2f7u)),
                                    motPtrBefore,
                                    stepVal,
                                    compEnemy ? 1 : 0,
                                    scaleVal,
                                    ReadF32(rdram, kAddrGlobalSpeed),
                                    df430,
                                    ratio,
                                    validSeq ? dSeq : 0.0f,
                                    validSub ? dSub : 0.0f,
                                    a->lastSpd5a8,
                                    a->setMotRa,
                                    a->setStepRa,
                                    ra);
                                g_audit.WriteLine(abuf, false, false);
                            }
                        }
                    }

                    if (motPtrAfter != 0u && motPtrAfter != a->motPtr)
                    {
                        BeginActorMotion(*a, rdram, obj, isGene, motPtrAfter, ra, nowUs);
                    }
                }
            }
        }

        void HookMotionSeqCtr(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && obj == plPtr);
            const bool validObj = (rdram && ValidRdramRange(obj, 0x450u));
            const float stepVal = validObj ? ReadF32(rdram, obj + 0x444u) : 0.0f;

            ++g_audit.motionSeqCalls;
            const bool compEnemy = validObj && ShouldCompensateEnemyMotion(rdram, obj, isGene, stepVal);
            const uint32_t prevCompObj = g_audit.enemyCompObj;
            float compStep = stepVal;
            if (compEnemy)
            {
                compStep = stepVal * 2.0f;
                WriteF32(rdram, obj + 0x444u, compStep);
                g_audit.enemyCompObj = obj;
                ++g_audit.enemyMotCompCalls;
            }

            if (g_origMotionSeqCtr)
                g_origMotionSeqCtr(rdram, ctx, runtime);

            if (compEnemy)
            {
                g_audit.enemyCompObj = prevCompObj;
                if (ReadF32(rdram, obj + 0x444u) == compStep)
                    WriteF32(rdram, obj + 0x444u, stepVal);
            }
        }

        void HookMoveByNullSpeed(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && obj == plPtr);
            if (isGene)
                ++g_audit.geneNullCalls;
            else
                ++g_audit.enemyNullCalls;

            float x0 = 0.0f, y0 = 0.0f, z0 = 0.0f;
            const bool have0 = ReadObjPos(rdram, obj, x0, y0, z0);

            if (g_origMoveByNullSpeed)
                g_origMoveByNullSpeed(rdram, ctx, runtime);

            if (!have0)
                return;
            float x1 = 0.0f, y1 = 0.0f, z1 = 0.0f;
            if (!ReadObjPos(rdram, obj, x1, y1, z1))
                return;
            const float dx = x1 - x0;
            const float dz = z1 - z0;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < 30.0f)
            {
                if (isGene)
                    g_audit.geneNullDistSum += d;
                else
                    g_audit.enemyNullDistSum += d;
            }
        }

        void HookAddNullSpeed(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && obj == plPtr);
            if (isGene)
                ++g_audit.geneAddNullCalls;
            else
                ++g_audit.enemyAddNullCalls;

            if (g_origAddNullSpeed)
                g_origAddNullSpeed(rdram, ctx, runtime);
        }

        void HookEmManageMain(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t emMgr = ReadCtxA0(ctx);
            ++g_audit.emMainCalls;
            if (rdram && ValidRdramRange(emMgr, 0x550u))
            {
                g_audit.lastEmMgrPtr = emMgr;
                g_audit.RefreshActiveEnemies(rdram, emMgr);
            }
            if (g_origEmManageMain)
                g_origEmManageMain(rdram, ctx, runtime);
            if (rdram && ValidRdramRange(emMgr, 0x550u))
            {
                g_audit.lastEmMgrPtr = emMgr;
                g_audit.lastEnemySpd548 = ReadF32(rdram, emMgr + 0x548u);
                g_audit.RefreshActiveEnemies(rdram, emMgr);
            }
        }

        void HookSetHitStop(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t dmgMgr = ReadCtxA0(ctx);
            const uint32_t rawA1 = ReadCtxA1(ctx);
            const int32_t val = static_cast<int32_t>(rawA1);
            const uint32_t ra = ReadCtxRa(ctx);
            ++g_audit.setHitStopCalls;

            // Double positive hitstop frame counts in 60 FPS so impact freeze wall-time matches 30 FPS.
            int32_t effVal = val;
            const bool scaleHs = IsSixtyFpsActive(rdram) && val > 0 && val < 120;
            if (scaleHs)
            {
                effVal = val * 2;
                WriteCtxU32(ctx, 0x50u, static_cast<uint32_t>(effVal));
            }

            if (g_origSetHitStop)
                g_origSetHitStop(rdram, ctx, runtime);

            if (scaleHs)
                WriteCtxU32(ctx, 0x50u, rawA1);

            if (rdram && ValidRdramRange(dmgMgr, 0xace0u))
            {
                g_audit.lastDmgMgrPtr = dmgMgr;
                UpdateHitStopState(effVal, NowMonotonicUs(), ra);
            }
        }

        void HookCkHitStop(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t dmgMgr = ReadCtxA0(ctx);
            ++g_audit.ckHitStopCalls;
            if (g_origCkHitStop)
                g_origCkHitStop(rdram, ctx, runtime);
            if (rdram && ValidRdramRange(dmgMgr, 0xace0u))
            {
                g_audit.lastDmgMgrPtr = dmgMgr;
                const int32_t hs = ReadI32(rdram, dmgMgr + 0xacd0u);
                UpdateHitStopState(hs, NowMonotonicUs(), 0u);
            }
        }

        void RecordDmgCollActive(const uint8_t *rdram, uint32_t unit, uint32_t a1, uint32_t a2, uint32_t ra, bool byId)
        {
            ++g_audit.dmgCollActiveCalls;
            // For SetDamageCollActive(unit, active): active is a1; for ById(unit, id, active): active is a2.
            const uint32_t activeVal = byId ? a2 : a1;
            if (activeVal == 0u || g_audit.hitboxEventsWin >= AuditState::kMaxHitboxEventsPerSec)
                return;

            const int64_t nowUs = NowMonotonicUs();
            HitboxTrack *ht = g_audit.FindOrAllocHitbox(unit, nowUs);
            const double gapMs = (ht && ht->lastOnUs > 0) ? (static_cast<double>(nowUs - ht->lastOnUs) / 1000.0) : 0.0;
            if (ht)
            {
                ht->lastOnUs = nowUs;
                ht->lastRa = ra;
            }
            ++g_audit.hitboxEventsWin;

            const uint32_t ownerPtr = (rdram && ValidRdramRange(unit, 0x40u)) ? ReadU32(rdram, unit + 0x3cu) : 0u;
            const uint32_t plPtr = rdram ? ReadU32(rdram, kAddrPlayerPtr) : 0u;
            const bool isGene = (plPtr != 0u && ownerPtr == plPtr);
            const uint16_t ownerId = (rdram && ValidRdramRange(ownerPtr, 0x304u)) ? ReadU16(rdram, ownerPtr + 0x2feu) : 0u;

            char hbuf[320];
            std::snprintf(
                hbuf, sizeof(hbuf),
                "[60fps-hitbox t=%.2fs] mode=%s fn=%s unit=0x%x owner=0x%x(%s id=0x%04x) a1=%u a2=%u gap=%.1fms ra=0x%x",
                ElapsedBootSec(nowUs),
                g_modeEnabled.load(std::memory_order_relaxed) ? "60FPS" : "30FPS",
                byId ? "byId" : "all",
                unit,
                ownerPtr,
                isGene ? "GENE" : "OTHER",
                static_cast<unsigned>(ownerId),
                a1,
                a2,
                gapMs,
                ra);
            g_audit.WriteLine(hbuf, false, false);
        }

        void HookSetDmgCollActive(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t unit = ReadCtxA0(ctx);
            const uint32_t a1 = ReadCtxA1(ctx);
            const uint32_t a2 = ReadCtxA2(ctx);
            const uint32_t ra = ReadCtxRa(ctx);
            if (g_origSetDmgCollActive)
                g_origSetDmgCollActive(rdram, ctx, runtime);
            RecordDmgCollActive(rdram, unit, a1, a2, ra, false);
        }

        void HookSetDmgCollActiveById(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t unit = ReadCtxA0(ctx);
            const uint32_t a1 = ReadCtxA1(ctx);
            const uint32_t a2 = ReadCtxA2(ctx);
            const uint32_t ra = ReadCtxRa(ctx);
            if (g_origSetDmgCollActiveById)
                g_origSetDmgCollActiveById(rdram, ctx, runtime);
            RecordDmgCollActive(rdram, unit, a1, a2, ra, true);
        }

        void HookCameraUpdate(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t cam = ReadCtxA0(ctx);
            ++g_audit.camUpdateCalls;
            if (g_origCameraUpdate)
                g_origCameraUpdate(rdram, ctx, runtime);
            if (rdram && ValidRdramRange(cam, 0x280u))
            {
                g_audit.lastCamPtr = cam;
                g_audit.lastCamVibF = ReadF32(rdram, cam + 0x268u);
                g_audit.lastCamVibI = ReadI32(rdram, cam + 0x264u);
            }
        }

        void HookEventStep(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.eventStepCalls;
            if (g_origEventStep)
                g_origEventStep(rdram, ctx, runtime);
        }

        void HookGeneUpdate(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.geneUpdateCalls;
            if (g_origGeneUpdate)
                g_origGeneUpdate(rdram, ctx, runtime);
        }

        void HookGaugeDrain(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.gaugeDrainCalls;
            if (g_origGaugeDrain)
                g_origGaugeDrain(rdram, ctx, runtime);
        }

        void HookSpecialSpd(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.specialSpdCalls;
            if (g_origSpecialSpd)
                g_origSpecialSpd(rdram, ctx, runtime);
        }

        // ---- Effect & timer hooks -------------------------------------------

        void HookMoveEffect(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.moveEffectCalls;
            // All 20 effect/emitter/particle/power-aura/impact/ESP steppers (0x2f5bf8..0x304500)
            // check bit 0x20000 of rdram[0x00747a84] and scale cleanly via rdram[0x00741dc0] *
            // rdram[0x00747a14] when set (and MoveEffect resets 0x00741dc0 = 1.0f before returning).
            // Enabling this bit with 0.5x rate during MoveEffect fixes ALL 20 effect steppers
            // (including knockdown floor-destroy/impact delays & power auras) while preserving slow-mo!
            const bool scaleEff = IsSixtyFpsActive(rdram);
            uint32_t savedFlags = 0u;
            if (scaleEff)
            {
                savedFlags = ReadU32(rdram, kAddrEffectSlowFlags);
                const float curRate = ReadF32(rdram, kAddrEffectRate);
                const float scaledRate = (curRate > 0.001f && curRate < 10.0f) ? (curRate * 0.5f) : 0.5f;
                WriteU32(rdram, kAddrEffectSlowFlags, savedFlags | 0x00020000u);
                WriteF32(rdram, kAddrEffectRate, scaledRate);
            }

            if (g_origMoveEffect)
                g_origMoveEffect(rdram, ctx, runtime);

            if (scaleEff)
            {
                WriteU32(rdram, kAddrEffectSlowFlags, savedFlags);
            }
        }

        void HookMoveEmitter(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.moveEmitterCalls;
            if (g_origMoveEmitter)
                g_origMoveEmitter(rdram, ctx, runtime);
        }

        void HookMoveEsp(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.moveEspCalls;
            if (g_origMoveEsp)
                g_origMoveEsp(rdram, ctx, runtime);
        }

        void HookStepObjAdvFrame(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool ok = rdram && ValidRdramRange(obj, 0x240u);
            const float f0 = ok ? ReadF32(rdram, obj + 0x234u) : 0.0f;
            ++g_audit.effF1Calls;

            if (g_origStepObjAdvFrame)
                g_origStepObjAdvFrame(rdram, ctx, runtime);

            if (ok)
            {
                const float df = ReadF32(rdram, obj + 0x234u) - f0;
                if (df > 0.001f && df < 10.0f)
                {
                    g_audit.effF1DfSum += df;
                    ++g_audit.effF1Valid;
                }
            }
        }

        void HookEspAnimStep(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool ok = rdram && ValidRdramRange(obj, 0x258u);
            const float f0 = ok ? ReadF32(rdram, obj + 0x250u) : 0.0f;
            ++g_audit.effF2Calls;

            if (g_origEspAnimStep)
                g_origEspAnimStep(rdram, ctx, runtime);

            if (ok)
            {
                const float df = ReadF32(rdram, obj + 0x250u) - f0;
                if (df > 0.001f && df < 10.0f)
                {
                    g_audit.effF2DfSum += df;
                    ++g_audit.effF2Valid;
                }
            }
        }

        void HookEspAnim2Step(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool ok = rdram && ValidRdramRange(obj, 0x248u);
            const float f0 = ok ? ReadF32(rdram, obj + 0x240u) : 0.0f;
            ++g_audit.effF3Calls;

            if (g_origEspAnim2Step)
                g_origEspAnim2Step(rdram, ctx, runtime);

            if (ok)
            {
                const float df = ReadF32(rdram, obj + 0x240u) - f0;
                if (df > 0.001f && df < 10.0f)
                {
                    g_audit.effF3DfSum += df;
                    ++g_audit.effF3Valid;
                }
            }
        }

        void HookEsp2fc1a0(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.esp2fc1a0Calls;
            if (g_origEsp2fc1a0)
                g_origEsp2fc1a0(rdram, ctx, runtime);
        }

        void HookWaitObjCountdown(uint8_t *rdram, void *ctx, void *runtime)
        {
            ++g_audit.waitObjCalls;
            if (g_origWaitObjCountdown)
                g_origWaitObjCountdown(rdram, ctx, runtime);
        }

        // ---- Comprehensive 60 FPS timing-parity hooks (all reversible on 60 <-> 30 toggle) ----

        void HookEspWobble(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool scale = IsSixtyFpsActive(rdram) && ValidRdramRange(obj, 0x2e4u);
            float s2c8 = 0.0f, s2cc = 0.0f, s2dc = 0.0f;
            if (scale)
            {
                s2c8 = ReadF32(rdram, obj + 0x2c8u);
                s2cc = ReadF32(rdram, obj + 0x2ccu);
                s2dc = ReadF32(rdram, obj + 0x2dcu);
                WriteF32(rdram, obj + 0x2c8u, s2c8 * 0.5f);
                WriteF32(rdram, obj + 0x2ccu, s2cc * 0.5f);
                WriteF32(rdram, obj + 0x2dcu, s2dc * 0.5f);
            }
            if (g_origEspWobble)
                g_origEspWobble(rdram, ctx, runtime);
            if (scale)
            {
                WriteF32(rdram, obj + 0x2c8u, s2c8);
                WriteF32(rdram, obj + 0x2ccu, s2cc);
                WriteF32(rdram, obj + 0x2dcu, s2dc);
            }
        }

        void HookTimedButtonTick(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t unit = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(unit, 0x38u);
            const uint16_t prev32 = fixOdd ? ReadU16(rdram, unit + 0x32u) : 0u;
            if (g_origTimedButtonTick)
                g_origTimedButtonTick(rdram, ctx, runtime);
            if (fixOdd && prev32 > 0u &&
                ReadU16(rdram, unit + 0x32u) == static_cast<uint16_t>(prev32 - 1u))
            {
                WriteU16(rdram, unit + 0x32u, prev32);
            }
        }

        void HookActionButtonCheck(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t unit = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(unit, 0x38u);
            const uint16_t prev32 = fixOdd ? ReadU16(rdram, unit + 0x32u) : 0u;
            if (g_origActionButtonCheck)
                g_origActionButtonCheck(rdram, ctx, runtime);
            if (fixOdd && prev32 > 0u &&
                ReadU16(rdram, unit + 0x32u) == static_cast<uint16_t>(prev32 - 1u))
            {
                WriteU16(rdram, unit + 0x32u, prev32);
            }
        }

        void HookNowLoading(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Always run cNowLoading every frame so the "Now Loading" overlay never flickers at 30 Hz
            // during stage/cutscene transitions.
            if (g_origNowLoading)
                g_origNowLoading(rdram, ctx, runtime);
        }

        void HookClassFade(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Always run g_origClassFade so the fade quad renders every 60 Hz frame with zero flicker;
            // hold the integer step counter (+0x1a) on odd ticks for exact 1.00x fade duration.
            const uint32_t obj = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(obj, 0x20u);
            const uint16_t prev1a = fixOdd ? ReadU16(rdram, obj + 0x1au) : 0u;
            if (g_origClassFade)
                g_origClassFade(rdram, ctx, runtime);
            if (fixOdd && ReadU16(rdram, obj + 0x1au) == static_cast<uint16_t>(prev1a + 1u))
            {
                WriteU16(rdram, obj + 0x1au, prev1a);
            }
        }

        void HookFadeOverlay(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(obj, 0xee0u);
            const uint8_t prevEd4 = fixOdd ? ReadU8(rdram, obj + 0xed4u) : 0u;
            const uint32_t prevEd8 = fixOdd ? ReadU32(rdram, obj + 0xed8u) : 0u;
            if (g_origFadeOverlay)
                g_origFadeOverlay(rdram, ctx, runtime);
            if (fixOdd && ReadU8(rdram, obj + 0xed4u) == prevEd4 &&
                ReadU32(rdram, obj + 0xed8u) == prevEd8 + 1u)
            {
                WriteU32(rdram, obj + 0xed8u, prevEd8);
            }
        }

        void HookRouletteUpdate(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(obj, 0x4d4u);
            const uint16_t prev41e = fixOdd ? ReadU16(rdram, obj + 0x41eu) : 0u;
            const uint16_t prev420 = fixOdd ? ReadU16(rdram, obj + 0x420u) : 0u;
            const uint16_t prev4d0 = fixOdd ? ReadU16(rdram, obj + 0x4d0u) : 0u;
            const uint32_t prev364 = fixOdd ? ReadU32(rdram, obj + 0x364u) : 0u;
            const uint32_t prev368 = fixOdd ? ReadU32(rdram, obj + 0x368u) : 0u;
            const float prev2a4 = fixOdd ? ReadF32(rdram, obj + 0x2a4u) : 0.0f;
            const float prev338 = fixOdd ? ReadF32(rdram, obj + 0x338u) : 0.0f;
            if (g_origRouletteUpdate)
                g_origRouletteUpdate(rdram, ctx, runtime);
            if (fixOdd)
            {
                if (prev4d0 > 0u &&
                    ReadU16(rdram, obj + 0x4d0u) == static_cast<uint16_t>(prev4d0 - 1u))
                {
                    WriteU16(rdram, obj + 0x4d0u, prev4d0);
                }
                const float cur2a4 = ReadF32(rdram, obj + 0x2a4u);
                const float cur338 = ReadF32(rdram, obj + 0x338u);
                if (prev2a4 > 0.0f && cur2a4 > 0.0f && cur2a4 < prev2a4)
                    WriteF32(rdram, obj + 0x2a4u, prev2a4);
                if (prev338 > 0.0f && cur338 > 0.0f && cur338 < prev338)
                    WriteF32(rdram, obj + 0x338u, prev338);
                // State 3 (0x145fc8 confirm flash): hold alpha steps (+0xe0000000 / +0xf0000000) on odd ticks
                // when substate 0x420 did not transition, matching stock 30 FPS confirm flash duration.
                if (prev41e == 3u && ReadU16(rdram, obj + 0x41eu) == 3u &&
                    ReadU16(rdram, obj + 0x420u) == prev420)
                {
                    if (ReadU32(rdram, obj + 0x364u) == (prev364 + 0xe0000000u))
                        WriteU32(rdram, obj + 0x364u, prev364);
                    if (ReadU32(rdram, obj + 0x368u) == (prev368 + 0xf0000000u))
                        WriteU32(rdram, obj + 0x368u, prev368);
                }
            }
        }

        // Fixes cPl God Roulette state handler (func_00114608_0x114608, dispatched via state table 0x3bd24c):
        // On entry (cPl+0x2f6 == 0 -> 1), it initializes:
        //   - cPl+0x15b0 = 0x66 (102 frames = 3.40s at 30 FPS): master slow-mo selection countdown.
        //     When cPl+0x15b0 reaches 0 (0x114934..0x11494c), it calls 0x1267f8 -> 0x1f6ee0,
        //     setting roulette+0x90 |= 0x10000000 (FORCE CONFIRM) and ending the Roulette!
        //   - cPl+0x568  = 5 (5-frame cancel grace before R1 cancel is accepted at 0x1148cc).
        // Without odd-tick parity, cPl+0x15b0 counts down at 60 Hz (1.70s instead of 3.40s),
        // cutting the God Roulette off ~halfway (~2.5-3.0s total instead of 4.3-4.6s at 30 FPS).
        void HookPlayerRouletteState(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t pl = ReadCtxA0(ctx);
            const bool validPl = rdram && pl != 0u &&
                                 pl == ReadU32(rdram, kAddrPlayerPtr) &&
                                 ValidRdramRange(pl, 0x1680u);
            const bool active60 = validPl && IsSixtyFpsActive(rdram);
            const bool fixOdd = active60 && IsOddParityTick() && (ReadU8(rdram, pl + 0x2f6u) == 1u);

            struct PlayerRouletteParityGuard
            {
                uint8_t *rdram = nullptr;
                uint32_t pl = 0u;
                bool active = false;
                bool preInc15b0 = false;
                bool preInc568 = false;
                int32_t prev15b0 = 0;
                uint16_t prev568 = 0u;

                PlayerRouletteParityGuard(uint8_t *mem, uint32_t player, bool enabled)
                    : rdram(mem), pl(player), active(enabled)
                {
                    if (!active)
                        return;
                    prev15b0 = ReadI32(rdram, pl + 0x15b0u);
                    if (prev15b0 >= 1 && prev15b0 <= 1000)
                    {
                        WriteI32(rdram, pl + 0x15b0u, prev15b0 + 1);
                        preInc15b0 = true;
                    }
                    prev568 = ReadU16(rdram, pl + 0x568u);
                    if (prev568 >= 1u && prev568 <= 100u)
                    {
                        WriteU16(rdram, pl + 0x568u, static_cast<uint16_t>(prev568 + 1u));
                        preInc568 = true;
                    }
                }

                ~PlayerRouletteParityGuard()
                {
                    if (!active || !rdram || ReadU32(rdram, kAddrPlayerPtr) != pl)
                        return;
                    if (preInc15b0 && ReadI32(rdram, pl + 0x15b0u) == prev15b0 + 1)
                        WriteI32(rdram, pl + 0x15b0u, prev15b0);
                    if (preInc568 && ReadU16(rdram, pl + 0x568u) == static_cast<uint16_t>(prev568 + 1u))
                        WriteU16(rdram, pl + 0x568u, prev568);
                }
            };

            {
                PlayerRouletteParityGuard guard(rdram, pl, fixOdd);
                if (g_origPlayerRouletteState)
                    g_origPlayerRouletteState(rdram, ctx, runtime);
            }
        }

        void HookRouletteSpinCommon(uint8_t *rdram, void *ctx, void *runtime, PfnPs2GuestFunc origFn)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(obj, 0x340u);
            const float prev2a4 = fixOdd ? ReadF32(rdram, obj + 0x2a4u) : 0.0f;
            const float prev338 = fixOdd ? ReadF32(rdram, obj + 0x338u) : 0.0f;
            if (origFn)
                origFn(rdram, ctx, runtime);
            if (fixOdd)
            {
                const float cur2a4 = ReadF32(rdram, obj + 0x2a4u);
                const float cur338 = ReadF32(rdram, obj + 0x338u);
                if (prev2a4 > 0.0f && cur2a4 > 0.0f && cur2a4 < prev2a4)
                    WriteF32(rdram, obj + 0x2a4u, prev2a4);
                if (prev338 > 0.0f && cur338 > 0.0f && cur338 < prev338)
                    WriteF32(rdram, obj + 0x338u, prev338);
            }
        }

        void HookRouletteSpin1(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRouletteSpinCommon(rdram, ctx, runtime, g_origRouletteSpin1);
        }

        void HookRouletteSpin2(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRouletteSpinCommon(rdram, ctx, runtime, g_origRouletteSpin2);
        }

        void HookEnemyHitStun(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool active60 = IsSixtyFpsActive(rdram) && ValidRdramRange(obj, 0x614u);
            const uint8_t prev2f5 = active60 ? ReadU8(rdram, obj + 0x2f5u) : 0u;
            if (g_origEnemyHitStun)
                g_origEnemyHitStun(rdram, ctx, runtime);
            // Entry sets 0x60e = 3 then immediately decrements to 2; extend to 5 (total 6 ticks = 100ms).
            if (active60 && prev2f5 == 0u && ReadU8(rdram, obj + 0x2f5u) == 1u &&
                ReadU16(rdram, obj + 0x60eu) == 2u)
            {
                WriteU16(rdram, obj + 0x60eu, 5u);
            }
        }

        void HookSlotCooldown(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool fixOdd = IsSixtyFpsActive(rdram) && IsOddParityTick() && ValidRdramRange(obj, 0x1660u);
            const uint32_t prev1658 = fixOdd ? ReadU32(rdram, obj + 0x1658u) : 0u;
            if (g_origSlotCooldown)
                g_origSlotCooldown(rdram, ctx, runtime);
            if (fixOdd && prev1658 > 1u && ReadU32(rdram, obj + 0x1658u) == prev1658 - 1u)
            {
                WriteU32(rdram, obj + 0x1658u, prev1658);
            }
        }

        void HookStartStun(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool active60 = IsSixtyFpsActive(rdram) && ValidRdramRange(obj, 0x970u);
            const float prev964 = active60 ? ReadF32(rdram, obj + 0x964u) : 0.0f;
            if (g_origStartStun)
                g_origStartStun(rdram, ctx, runtime);
            if (active60)
            {
                if (ReadU16(rdram, obj + 0x644u) == 4u)
                    WriteU16(rdram, obj + 0x644u, 8u);
                const float cur964 = ReadF32(rdram, obj + 0x964u);
                if (cur964 > prev964 && (cur964 - prev964) < 0.2f)
                    WriteF32(rdram, obj + 0x964u, prev964 + (cur964 - prev964) * 0.5f);
            }
        }

        void HookCameraVib(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Skip alternate camera vibration decay/phase/counter tick in 60 FPS;
            // cCamera_update still applies the active vibration offset at full 60 Hz.
            if (IsSixtyFpsActive(rdram) && IsOddParityTick())
            {
                WriteCtxU32(ctx, 0x200u, ReadCtxRa(ctx));
                return;
            }
            if (g_origCameraVib)
                g_origCameraVib(rdram, ctx, runtime);
        }

        // Fixes cEm00 damage state st2f5=9 (func_002557F8_0x2557f8 — Enemy Backward Jump reaction):
        // Unlike st2f5=8/10/11, its airborne gravity loop @ 0x255ad0..0x255b08 updates
        //   pos->y += obj->0x5c4; obj->0x5c4 -= 0.026f;
        // WITHOUT multiplying by obj->0x5a8 (0.5f in 60 FPS), causing the backward-jump arc to
        // complete in half wall-time (~0.30s instead of 0.60s) and half horizontal distance, and
        // its landing recovery timer (obj->0x5f0 = 10 @ 0x255e74) decrements unscaled at 2x speed.
        // Passing vy*0.5f into g_orig and stepping vy -= 0.013f preserves silky 60 Hz motion with
        // exact 1.00x air time (36 ticks = 0.60s), height, backward distance (-2.88m), and sync.
        void HookEnemyBackJump(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool active60 = IsSixtyFpsActive(rdram) && ValidRdramRange(obj, 0x600u);
            const uint8_t st2f6Before = active60 ? ReadU8(rdram, obj + 0x2f6u) : 0u;
            const bool scaleAir = active60 && (st2f6Before == 1u);
            const bool holdRecov = active60 && (st2f6Before == 3u) && IsOddParityTick();

            float vyBefore = 0.0f;
            uint32_t t5f0Before = 0u;
            if (scaleAir)
            {
                vyBefore = ReadF32(rdram, obj + 0x5c4u);
                WriteF32(rdram, obj + 0x5c4u, vyBefore * 0.5f);
            }
            else if (holdRecov)
            {
                t5f0Before = ReadU32(rdram, obj + 0x5f0u);
            }

            if (g_origEnemyBackJump)
                g_origEnemyBackJump(rdram, ctx, runtime);

            if (scaleAir && ReadU8(rdram, obj + 0x2f6u) == 1u)
            {
                // Preserve ceiling-hit clamp (0x255c44 sets vy = 0.0f when hitting ceiling);
                // otherwise apply exact half-gravity step (-0.013f = -0.026f * 0.5f).
                const float vyAfter = ReadF32(rdram, obj + 0x5c4u);
                if (vyAfter != 0.0f)
                {
                    constexpr float kHalfGrav = 0.013f; // 0.5f * 0.026f (0x3cd4fdf4)
                    WriteF32(rdram, obj + 0x5c4u, vyBefore - kHalfGrav);
                }
            }
            else if (holdRecov && t5f0Before > 0u && t5f0Before < 60u &&
                     ReadU8(rdram, obj + 0x2f6u) == 3u &&
                     ReadU32(rdram, obj + 0x5f0u) == t5f0Before - 1u)
            {
                WriteU32(rdram, obj + 0x5f0u, t5f0Before);
            }
        }

        // Fixes cEm00 damage state st2f5=11 (func_00256898_0x256898): at 0x257234 it compares
        // 1.0f <= obj->0x5a8 before exiting st2f6=1. Because 60 FPS halves normal enemy speed
        // (cEmManage+0x548 = 0.5f), obj->0x5a8 is 0.5f and the check fails permanently.
        void HookEnemySt11(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxA0(ctx);
            const bool active60 = IsSixtyFpsActive(rdram) && ValidRdramRange(obj, 0x600u);
            const uint8_t st2f6Before = active60 ? ReadU8(rdram, obj + 0x2f6u) : 0u;

            if (g_origEnemySt11)
                g_origEnemySt11(rdram, ctx, runtime);

            if (active60 && st2f6Before == 1u &&
                ReadU8(rdram, obj + 0x2f4u) == 1u &&
                ReadU8(rdram, obj + 0x2f5u) == 11u &&
                ReadU8(rdram, obj + 0x2f6u) == 1u)
            {
                const float spd = ReadF32(rdram, obj + 0x5a8u);
                if (spd >= 0.45f && spd < 1.0f)
                {
                    if (ReadU8(rdram, obj + 0x2f7u) != 0u)
                    {
                        rdram[obj + 0x2f4u] = 1u;
                        rdram[obj + 0x2f5u] = 4u;
                        rdram[obj + 0x2f6u] = 0u;
                        rdram[obj + 0x2f7u] = 2u;
                    }
                    else
                    {
                        rdram[obj + 0x2f6u] = 2u;
                    }
                }
            }
        }

        // Fixes scenario coroutine timing desyncs at 60 FPS (e.g., Stage 3-1 Pirate Ship Cannon
        // minigame SoftEvent freeze). cMotCamera natively scales by 0.5f * rdram[0x747a09]
        // (exact 30 cam-frames/sec), whereas cTaskWork_step decrements task+0x0e (cTaskWork_sleep
        // remaining frames) by 1 every tick. Scoping parity to cScenario_move keeps cNowLoading
        // unaffected while giving all stage scenario coroutines exact 1.00x stock 30 FPS sleeps.
        void HookScenarioMove(uint8_t *rdram, void *ctx, void *runtime)
        {
            struct DepthGuard
            {
                int &d;
                explicit DepthGuard(int &ref) : d(ref) { ++d; }
                ~DepthGuard() { --d; }
            } guard(g_scenarioMoveDepth);
            if (g_origScenarioMove)
                g_origScenarioMove(rdram, ctx, runtime);
        }

        void HookTaskWorkStep(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_scenarioMoveDepth > 0 && IsSixtyFpsActive(rdram) && IsOddParityTick())
            {
                const uint32_t task = ReadCtxA0(ctx);
                // task+0x0c == 1: sleeping via cTaskWork_sleep; task+0x0e: u16 remaining frames.
                // Pre-increment on odd 60 FPS ticks so the native decrement returns rem unchanged
                // without hitting 0 or resuming early.
                if (ValidRdramRange(task, 0x10u) && ReadU16(rdram, task + 0x0cu) == 1u)
                {
                    const uint16_t rem = ReadU16(rdram, task + 0x0eu);
                    if (rem >= 1u && rem < 0xffffu)
                        WriteU16(rdram, task + 0x0eu, static_cast<uint16_t>(rem + 1u));
                }
            }
            if (g_origTaskWorkStep)
                g_origTaskWorkStep(rdram, ctx, runtime);
        }

        // Parity-edge safety guard for cScenario_isCamEnd_0x2c4040: if another camera (such as
        // Stage 3-1's cSubScrCamera 0x80) replaces cMotCamera (0x4) before cMotCamera reaches
        // its final frame and sets 0x00463964 = 1, cMotCamera::update will never run again and
        // cScenario_waitCam() would deadlock forever with SoftEvent KeyStop active.
        void HookScenarioIsCamEnd(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t scen = ReadCtxA0(ctx);
            if (g_origScenarioIsCamEnd)
                g_origScenarioIsCamEnd(rdram, ctx, runtime);

            if (IsSixtyFpsActive(rdram) && ValidRdramRange(scen, 0x112u) &&
                ReadCtxU32(ctx, 0x20u) == 0u &&
                ReadU8(rdram, scen + 0x111u) != 0u &&
                ReadU32(rdram, kAddrMotCamEndFlag) == 0u)
            {
                const uint32_t activeCamClass = ReadU32(rdram, kAddrActiveCamClass);
                if (activeCamClass != 0u && (activeCamClass & 0x4u) == 0u)
                {
                    rdram[scen + 0x111u] = 0u;
                    WriteCtxU64(ctx, 0x20u, 1u);
                    char evBuf[192];
                    std::snprintf(
                        evBuf, sizeof(evBuf),
                        "[60fps-event] CAM_WAIT_UNBLOCK t=%.2fs scen=0x%08x activeCam=0x%08x",
                        ElapsedBootSec(NowMonotonicUs()), scen, activeCamClass);
                    g_audit.WriteLine(evBuf, true, true);
                }
            }
        }

        // Fixes ALL 11 cPl dizzy-enemy rapid-mash grab handlers at 60 FPS:
        //   1) Mash cadence engine (all 11): cPl+0x15b0 (frames since press, compared against
        //      thresholds {9,8,7,6,5,4,3,2}) and cPl+0x15b8 (grace decay timer, init 10 / decay 5).
        //   2) Mash duration / periodic hit timers:
        //      - cPl+0x568 (u16, 90/100 duration or 10 periodic) in 9 handlers
        //      - cPl+0x56a (u16, 10 periodic) ONLY in 0x11fd10 (boolean flag in other handlers!)
        //      - cPl+0x15bc (i32, 90 duration) ONLY in 0x10f720
        //      - cPl+0x15c0 (f32, 30.0f -= unscaled cPl+0x5a8) ONLY in 0x1162c0
        // Hooking each cPl handler directly with an RAII pre-adjust guard avoids mid-frame
        // EeDispatcherTransfer unwinds in cGame_gameLoop, eliminates +1 off-by-one tap penalties
        // on odd ticks, prevents premature timer expiry/decay, and safely reverts if a non-mash
        // substate runs or the guest checkpoints out early.
        constexpr uint32_t kMashTimer568 = 1u << 0;
        constexpr uint32_t kMashTimer56a = 1u << 1;
        constexpr uint32_t kMashTimer15bc = 1u << 2;
        constexpr uint32_t kMashTimer15c0 = 1u << 3;
        constexpr float kMashPad15c0 = 4.0f;

        void FlushMashTelemetry(int64_t nowUs)
        {
            if (g_mash.fnAddr == 0u)
                return;
            if (g_mash.ticks >= 10u)
            {
                const double wallMs = static_cast<double>(g_mash.lastUs - g_mash.startUs) / 1000.0;
                char evBuf[256];
                std::snprintf(
                    evBuf, sizeof(evBuf),
                    "[60fps-event] MASH_END t=%.2fs fn=0x%08x mode=%s ticks=%u odd_fixed=%u wall_ms=%.1f presses=%u max_tier=%d max_spd=%.2f",
                    ElapsedBootSec(nowUs),
                    g_mash.fnAddr,
                    g_mash.mode60 ? "60FPS" : "30FPS",
                    g_mash.ticks,
                    g_mash.oddFixed,
                    wallMs,
                    g_mash.presses,
                    g_mash.maxTier,
                    g_mash.maxSpd);
                g_audit.WriteLine(evBuf, true, false);
            }
            g_mash = MashTelemetry{};
        }

        void FlushMashTelemetryIfEnded(int64_t nowUs)
        {
            if (g_mash.fnAddr != 0u && (nowUs - g_mash.lastUs) > 250000)
                FlushMashTelemetry(nowUs);
        }

        void HookRapidMashCommon(uint8_t *rdram, void *ctx, void *runtime,
                                 PfnPs2GuestFunc origFn, uint32_t fnAddr, uint32_t timerFlags)
        {
            const uint32_t pl = ReadCtxA0(ctx);
            const bool validPl = rdram && pl != 0u &&
                                 pl == ReadU32(rdram, kAddrPlayerPtr) &&
                                 ValidRdramRange(pl, 0x1600u);
            const bool active60 = validPl && IsSixtyFpsActive(rdram);
            const bool fixOdd = active60 && IsOddParityTick();
            const bool padPressed = validPl && ((ReadU32(rdram, kAddrPadEdge) & 0xf0u) != 0u);

            struct MashParityGuard
            {
                uint8_t *rdram = nullptr;
                uint32_t pl = 0u;
                uint32_t timerFlags = 0u;
                bool active = false;
                bool padPressed = false;
                bool preDec15b0 = false;
                bool preZero15b0 = false;
                bool preInc15b8 = false;
                bool preInc568 = false;
                bool preInc56a = false;
                bool preInc15bc = false;
                bool prePad15c0 = false;
                int32_t prev15b0 = 0;
                int32_t prev15b8 = 0;
                uint16_t prev568 = 0u;
                uint16_t prev56a = 0u;
                int32_t prev15bc = 0;
                float prev15c0 = 0.0f;

                MashParityGuard(uint8_t *mem, uint32_t player, uint32_t flags, bool enabled, bool pressed)
                    : rdram(mem), pl(player), timerFlags(flags), active(enabled), padPressed(pressed)
                {
                    if (!active)
                        return;

                    // cPl+0x15b0: frames since last press. Pre-decrement when >= 1 so origFn's
                    // +1 restores prev15b0 before threshold comparisons (zero +1 odd-tick penalty).
                    prev15b0 = ReadI32(rdram, pl + 0x15b0u);
                    if (prev15b0 >= 1 && prev15b0 < 1000)
                    {
                        WriteI32(rdram, pl + 0x15b0u, prev15b0 - 1);
                        preDec15b0 = true;
                    }
                    else if (prev15b0 == 0)
                    {
                        preZero15b0 = true;
                    }

                    // cPl+0x15b8: tier decay grace timer. Only pre-increment when !padPressed:
                    // on padPressed the mash engine unconditionally sets 15b8 = 10, and 0x116a88's
                    // grab-startup substate uses 15b8++ on button presses.
                    if (!padPressed)
                    {
                        prev15b8 = ReadI32(rdram, pl + 0x15b8u);
                        if (prev15b8 >= 1 && prev15b8 < 1000)
                        {
                            WriteI32(rdram, pl + 0x15b8u, prev15b8 + 1);
                            preInc15b8 = true;
                        }
                    }

                    // Duration / periodic hit timers: pre-increment on odd ticks so origFn's
                    // native decrement restores the prior value without hitting 0 early.
                    if ((timerFlags & kMashTimer568) != 0u)
                    {
                        prev568 = ReadU16(rdram, pl + 0x568u);
                        if (prev568 >= 1u && prev568 < 1000u)
                        {
                            WriteU16(rdram, pl + 0x568u, static_cast<uint16_t>(prev568 + 1u));
                            preInc568 = true;
                        }
                    }
                    if ((timerFlags & kMashTimer56a) != 0u)
                    {
                        prev56a = ReadU16(rdram, pl + 0x56au);
                        if (prev56a >= 1u && prev56a < 1000u)
                        {
                            WriteU16(rdram, pl + 0x56au, static_cast<uint16_t>(prev56a + 1u));
                            preInc56a = true;
                        }
                    }
                    if ((timerFlags & kMashTimer15bc) != 0u)
                    {
                        prev15bc = ReadI32(rdram, pl + 0x15bcu);
                        if (prev15bc >= 1 && prev15bc < 1000)
                        {
                            WriteI32(rdram, pl + 0x15bcu, prev15bc + 1);
                            preInc15bc = true;
                        }
                    }
                    if ((timerFlags & kMashTimer15c0) != 0u)
                    {
                        prev15c0 = ReadF32(rdram, pl + 0x15c0u);
                        if (prev15c0 > 0.0f && prev15c0 < 1000.0f)
                        {
                            WriteF32(rdram, pl + 0x15c0u, prev15c0 + kMashPad15c0);
                            prePad15c0 = true;
                        }
                    }
                }

                ~MashParityGuard()
                {
                    if (!active || !rdram || ReadU32(rdram, kAddrPlayerPtr) != pl)
                        return;

                    // Revert any pre-adjustment if origFn ran a non-mash substate or yielded early.
                    if (preDec15b0)
                    {
                        const int32_t cur15b0 = ReadI32(rdram, pl + 0x15b0u);
                        if (cur15b0 == prev15b0 - 1 && (prev15b0 >= 2 || !padPressed))
                            WriteI32(rdram, pl + 0x15b0u, prev15b0);
                    }
                    else if (preZero15b0 && !padPressed)
                    {
                        if (ReadI32(rdram, pl + 0x15b0u) == 1)
                            WriteI32(rdram, pl + 0x15b0u, 0);
                    }

                    if (preInc15b8 && ReadI32(rdram, pl + 0x15b8u) == prev15b8 + 1)
                        WriteI32(rdram, pl + 0x15b8u, prev15b8);

                    if (preInc568 && ReadU16(rdram, pl + 0x568u) == static_cast<uint16_t>(prev568 + 1u))
                        WriteU16(rdram, pl + 0x568u, prev568);

                    if (preInc56a && ReadU16(rdram, pl + 0x56au) == static_cast<uint16_t>(prev56a + 1u))
                        WriteU16(rdram, pl + 0x56au, prev56a);

                    if (preInc15bc && ReadI32(rdram, pl + 0x15bcu) == prev15bc + 1)
                        WriteI32(rdram, pl + 0x15bcu, prev15bc);

                    if (prePad15c0)
                    {
                        const float cur15c0 = ReadF32(rdram, pl + 0x15c0u);
                        const float cur5a8 = ReadF32(rdram, pl + 0x5a8u);
                        const float delta = (prev15c0 + kMashPad15c0) - cur15c0;
                        // Restore prev15c0 both when untouched (non-mash substate) and when
                        // decremented by cur5a8 (odd-tick hold). Leave fresh re-inits alone.
                        if (std::fabs(delta) < 0.01f ||
                            (cur5a8 > 0.0f && cur5a8 < 10.0f && std::fabs(delta - cur5a8) < 0.05f))
                        {
                            WriteF32(rdram, pl + 0x15c0u, prev15c0);
                        }
                    }
                }
            };

            {
                MashParityGuard guard(rdram, pl, timerFlags, fixOdd, padPressed);
                if (origFn)
                    origFn(rdram, ctx, runtime);
            }

            if (validPl)
            {
                const int64_t nowUs = NowMonotonicUs();
                if (g_mash.fnAddr != fnAddr || (nowUs - g_mash.lastUs) > 250000)
                {
                    FlushMashTelemetry(nowUs);
                    g_mash.fnAddr = fnAddr;
                    g_mash.startUs = nowUs;
                    g_mash.mode60 = active60;
                }
                g_mash.lastUs = nowUs;
                ++g_mash.ticks;
                if (fixOdd)
                    ++g_mash.oddFixed;
                if (padPressed)
                    ++g_mash.presses;
                const int32_t tier = ReadI32(rdram, pl + 0x15b4u);
                if (tier > g_mash.maxTier && tier <= 16)
                    g_mash.maxTier = tier;
                const float spd = ReadF32(rdram, pl + 0x5a8u);
                if (spd > g_mash.maxSpd && spd < 10.0f)
                    g_mash.maxSpd = spd;
            }
        }

        void HookMash10f720(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash10f720, 0x0010f720u, kMashTimer15bc);
        }
        void HookMash1162c0(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash1162c0, 0x001162c0u, kMashTimer568 | kMashTimer15c0);
        }
        void HookMash116a88(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash116a88, 0x00116a88u, kMashTimer568);
        }
        void HookMash1179c8(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash1179c8, 0x001179c8u, kMashTimer568);
        }
        void HookMash118158(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash118158, 0x00118158u, kMashTimer568);
        }
        void HookMash118690(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash118690, 0x00118690u, kMashTimer568);
        }
        void HookMash118b68(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash118b68, 0x00118b68u, kMashTimer568);
        }
        void HookMash1191a0(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash1191a0, 0x001191a0u, kMashTimer568);
        }
        void HookMash119750(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash119750, 0x00119750u, kMashTimer568);
        }
        void HookMash119bf0(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash119bf0, 0x00119bf0u, kMashTimer568);
        }
        void HookMash11fd10(uint8_t *rdram, void *ctx, void *runtime)
        {
            HookRapidMashCommon(rdram, ctx, runtime, g_origMash11fd10, 0x0011fd10u, kMashTimer56a);
        }

        bool PatchTableSlot(PfnPs2GuestFunc *table, uint32_t tableBase, uint32_t tableEnd, uint32_t tableCount,
                            uint32_t ps2Addr, PfnPs2GuestFunc &origOut, PfnPs2GuestFunc hookFn)
        {
            if (!table || (ps2Addr & 3u) != 0u || ps2Addr < tableBase || ps2Addr >= tableEnd)
                return false;
            const uint32_t idx = (ps2Addr - tableBase) >> 2u;
            if (idx >= tableCount)
                return false;
            PfnPs2GuestFunc cur = table[idx];
            if (!cur)
                return false;
            if (cur == hookFn)
                return true;

            const long pageSizeLong = sysconf(_SC_PAGESIZE);
            const uintptr_t pageSize = pageSizeLong > 0 ? static_cast<uintptr_t>(pageSizeLong) : 4096u;
            const uintptr_t slotAddr = reinterpret_cast<uintptr_t>(&table[idx]);
            const uintptr_t pageStart = slotAddr & ~(pageSize - 1u);
            if (mprotect(reinterpret_cast<void *>(pageStart), pageSize, PROT_READ | PROT_WRITE) != 0)
                return false;

            origOut = cur;
            __atomic_store_n(&table[idx], hookFn, __ATOMIC_RELEASE);
            return true;
        }
    } // namespace

    int SixtyFpsAuditInstallTableHooks(PfnPs2GuestFunc *table, uint32_t tableBase, uint32_t tableEnd, uint32_t tableCount)
    {
        struct HookSpec
        {
            uint32_t ps2Addr;
            PfnPs2GuestFunc *origSlot;
            PfnPs2GuestFunc hookFn;
        };
        static const HookSpec kSpecs[] = {
            {0x002a6690u, &g_origGameLoop, &HookGameLoop},                        // cGame_gameLoop
            {0x00290250u, &g_origEmManageMain, &HookEmManageMain},                // cEmManage_Main
            {0x00123460u, &g_origGeneUpdate, &HookGeneUpdate},                    // func_00123460 (Gene speed)
            {0x00157c18u, &g_origMoveMotion, &HookMoveMotion},                    // moveMotion
            {0x002c7fd0u, &g_origMotionSeqCtr, &HookMotionSeqCtr},                // Motion_seq_ctr
            {0x00157568u, &g_origSetMotionInfo, &HookSetMotionInfo},              // setMotionInfo
            {0x00158288u, &g_origSetMotionStep, &HookSetMotionStep},              // SetMotionStep
            {0x0014fa60u, &g_origMoveByNullSpeed, &HookMoveByNullSpeed},          // cObjBase_MoveByNullSpeed
            {0x0014f928u, &g_origAddNullSpeed, &HookAddNullSpeed},                // cObjBase_addNullSpeed
            {0x001fe348u, &g_origSetHitStop, &HookSetHitStop},                    // SetField_ACD0 (set hitstop)
            {0x001fe358u, &g_origCkHitStop, &HookCkHitStop},                      // cDamageManage_CkHitStop
            {0x001fd668u, &g_origSetDmgCollActive, &HookSetDmgCollActive},        // cDamageUnit_SetDamageCollActive
            {0x001fd610u, &g_origSetDmgCollActiveById, &HookSetDmgCollActiveById},// cDamageUnit_SetDamageCollActive (by id)
            {0x00138740u, &g_origCameraUpdate, &HookCameraUpdate},                // cCamera_update
            {0x00296dd8u, &g_origEventStep, &HookEventStep},                      // cEvent_movePlayStep
            {0x0010d3a8u, &g_origGaugeDrain, &HookGaugeDrain},                    // func_0010D3A8 (GH gauge drain)
            {0x003029c0u, &g_origSpecialSpd, &HookSpecialSpd},                    // func_003029C0
            {0x0030f228u, &g_origMoveEffect, &HookMoveEffect},                    // MoveEffect
            {0x00300628u, &g_origMoveEmitter, &HookMoveEmitter},                  // MoveEmitter
            {0x002fb0e8u, &g_origMoveEsp, &HookMoveEsp},                          // MoveEsp
            {0x002fc9a8u, &g_origStepObjAdvFrame, &HookStepObjAdvFrame},          // StepObj_advanceFrame (+0x234)
            {0x002fcac8u, &g_origEspAnimStep, &HookEspAnimStep},                  // EspAnim_step (+0x250)
            {0x002fcf88u, &g_origEspAnim2Step, &HookEspAnim2Step},                // EspAnim2_stepLoop (+0x240)
            {0x002fc1a0u, &g_origEsp2fc1a0, &HookEsp2fc1a0},                      // func_002FC1A0 (Esp 0x747a14 mover)
            {0x001b43c8u, &g_origWaitObjCountdown, &HookWaitObjCountdown},        // WaitObj_stepCountdown
            {0x002f01b8u, &g_origEspWobble, &HookEspWobble},                      // EspWobble_step
            {0x001f6f58u, &g_origTimedButtonTick, &HookTimedButtonTick},          // TimedButton_tick (unit+0x32)
            {0x001f70c8u, &g_origActionButtonCheck, &HookActionButtonCheck},      // ActionButton_check (unit+0x32)
            {0x0013ee58u, &g_origNowLoading, &HookNowLoading},                    // cNowLoading (+0.03f anim)
            {0x00307388u, &g_origClassFade, &HookClassFade},                      // classFADE (step +0x1a)
            {0x00160c48u, &g_origFadeOverlay, &HookFadeOverlay},                  // FadeOverlay_tick (+0xed8)
            {0x00145238u, &g_origRouletteUpdate, &HookRouletteUpdate},            // God Roulette countdown (+0x4d0)
            {0x00145810u, &g_origRouletteSpin1, &HookRouletteSpin1},              // God Roulette spin decay 1
            {0x00145fc8u, &g_origRouletteSpin2, &HookRouletteSpin2},              // God Roulette spin decay 2
            {0x00114608u, &g_origPlayerRouletteState, &HookPlayerRouletteState},  // cPl God Roulette master timer (0x15b0=102, 0x568=5)
            {0x001c2c40u, &g_origEnemyHitStun, &HookEnemyHitStun},                // cEm00_stepHitStun (+0x60e)
            {0x00126820u, &g_origSlotCooldown, &HookSlotCooldown},                // cEm00_updateSlotCooldown (+0x1658)
            {0x001b5430u, &g_origStartStun, &HookStartStun},                      // StunObj_startStun (+0x644/+0x964)
            {0x00138558u, &g_origCameraVib, &HookCameraVib},                      // cCamera_stepVib (shake decay/phase/cnt)
            {0x002557f8u, &g_origEnemyBackJump, &HookEnemyBackJump},              // cEm00 st2f5=9 backward-jump gravity & recovery
            {0x00256898u, &g_origEnemySt11, &HookEnemySt11},                      // cEm00 st2f5=11 slow-mo threshold exit guard
            {0x002c3678u, &g_origScenarioMove, &HookScenarioMove},                // cScenario_move (scopes scenario cTaskWork parity)
            {0x002d57c8u, &g_origTaskWorkStep, &HookTaskWorkStep},                // cTaskWork_step (scenario sleep parity at 60 FPS)
            {0x002c4040u, &g_origScenarioIsCamEnd, &HookScenarioIsCamEnd},        // cScenario_isCamEnd (replaced cMotCamera unblock guard)
            {0x0010f720u, &g_origMash10f720, &HookMash10f720},                    // cPl rapid-mash grab 1 (15b0/15b8/15bc)
            {0x001162c0u, &g_origMash1162c0, &HookMash1162c0},                    // cPl rapid-mash grab 2 (15b0/15b8/568/15c0)
            {0x00116a88u, &g_origMash116a88, &HookMash116a88},                    // cPl rapid-mash grab 3 — Pummel (15b0/15b8/568)
            {0x001179c8u, &g_origMash1179c8, &HookMash1179c8},                    // cPl rapid-mash grab 4 (15b0/15b8/568)
            {0x00118158u, &g_origMash118158, &HookMash118158},                    // cPl rapid-mash grab 5 (15b0/15b8/568)
            {0x00118690u, &g_origMash118690, &HookMash118690},                    // cPl rapid-mash grab 6 (15b0/15b8/568)
            {0x00118b68u, &g_origMash118b68, &HookMash118b68},                    // cPl rapid-mash grab 7 (15b0/15b8/568)
            {0x001191a0u, &g_origMash1191a0, &HookMash1191a0},                    // cPl rapid-mash grab 8 (15b0/15b8/568)
            {0x00119750u, &g_origMash119750, &HookMash119750},                    // cPl rapid-mash grab 9 (15b0/15b8/568)
            {0x00119bf0u, &g_origMash119bf0, &HookMash119bf0},                    // cPl rapid-mash grab 10 (15b0/15b8/568)
            {0x0011fd10u, &g_origMash11fd10, &HookMash11fd10},                    // cPl rapid-mash grab 11 (15b0/15b8/56a)
        };

        int installed = 0;
        for (const HookSpec &s : kSpecs)
        {
            if (PatchTableSlot(table, tableBase, tableEnd, tableCount, s.ps2Addr, *s.origSlot, s.hookFn))
                ++installed;
        }
        g_hookCount.store(installed, std::memory_order_release);
        return installed;
    }

    void SixtyFpsAuditOnPnachTick(const uint8_t *rdram)
    {
        const int64_t nowUs = NowMonotonicUs();
        if (g_audit.lastPnachUs != 0)
        {
            const double dtMs = static_cast<double>(nowUs - g_audit.lastPnachUs) / 1000.0;
            if (dtMs > 0.0 && dtMs < 1000.0)
            {
                g_audit.dtSumMs += dtMs;
                if (dtMs < g_audit.dtMinMs)
                    g_audit.dtMinMs = dtMs;
                if (dtMs > g_audit.dtMaxMs)
                    g_audit.dtMaxMs = dtMs;
            }
        }
        g_audit.lastPnachUs = nowUs;
        ++g_audit.pnachTicks;

        FlushMashTelemetryIfEnded(nowUs);
        SamplePlayerState(rdram, nowUs);
        FlushWindowIfDue(nowUs);
    }

    void SixtyFpsAuditNotifyModeChange(bool enabled, int speedPatchesApplied, bool pnachHooked)
    {
        const bool prev = g_modeEnabled.exchange(enabled, std::memory_order_release);
        g_speedPatches.store(speedPatchesApplied, std::memory_order_release);
        g_pnachHooked.store(pnachHooked, std::memory_order_release);

        // Reset anomaly dedupe and enemy compensation flags on 30 <-> 60 toggle
        for (uint32_t i = 0; i < AuditState::kMaxActors; ++i)
        {
            g_audit.actors[i].lastAnomMot = 0;
            g_audit.actors[i].lastAnomBucket = -999;
            g_audit.actors[i].stepWasHalvedByEmMgr = false;
            g_audit.actors[i].emMgrStepVal = 0.0f;
        }

        char buf[256];
        std::snprintf(
            buf, sizeof(buf),
            "[60fps-event] MODE_CHANGE %s -> %s (speed_patches=%d/%d pnach_hook=%s audit_hooks=%d)",
            prev ? "60FPS" : "30FPS",
            enabled ? "60FPS" : "30FPS",
            speedPatchesApplied,
            kExpectedSpeedPatches,
            pnachHooked ? "ok" : "no",
            g_hookCount.load(std::memory_order_relaxed));
        g_audit.WriteLine(buf, true, true);
        EmitComparisonIfReady();
    }

    void SixtyFpsAuditNotifyPresent()
    {
        g_presentCounter.fetch_add(1u, std::memory_order_relaxed);
    }

    int SixtyFpsAuditHookCount()
    {
        return g_hookCount.load(std::memory_order_relaxed);
    }
} // namespace pcsx2gs
